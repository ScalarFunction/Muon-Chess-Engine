#include "search.hpp"
#include "eval.hpp"
#include "movegen.hpp"
#include "thread.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>

namespace muon {

namespace {

inline constexpr int HISTORY_MAX      = 16'384;
inline constexpr int CORR_HIST_LIMIT  = 16'384;
inline constexpr int CORR_GRAIN       =    256;
inline constexpr int MAX_DOUBLE_EXT   =      6;
inline constexpr Value MATE_BOUNDARY  = VALUE_MATE_IN_MAX_PLY - 512;

// Fixed-point LMR table (1024 units = 1.00 ply) for continuous fractional reduction accumulation
std::array<std::array<int, 64>, 64> LMR_FP{};

// Reverse futility, futility, and late-move pruning tables (calibrated for deep selectivity)
inline constexpr std::array<int, 8> RFP_MARGIN      = {0,  75, 150, 225, 300, 375, 450, 525};
inline constexpr std::array<int, 5> FUTILITY_MARGIN = {0, 125, 240, 360, 485};
inline constexpr std::array<int, 5> LMP_IMP         = {0,   9,  15,  24,  36};
inline constexpr std::array<int, 5> LMP_NON_IMP     = {0,   6,  10,  16,  24};

inline std::size_t sqi(Square s) noexcept { return static_cast<std::size_t>(s); }

inline std::size_t pt_index(Piece pc) noexcept {
    assert(pc != NO_PIECE);
    return static_cast<std::size_t>(static_cast<int>(type_of(pc)) - 1);
}

inline Piece captured_piece_of(const Position& pos, Move m, Color us) noexcept {
    if (is_en_passant(m)) return make_piece(~us, PAWN);
    return pos.piece_on(move_to(m));
}

inline std::size_t victim_idx(Piece victim) noexcept {
    return (victim != NO_PIECE)
        ? static_cast<std::size_t>(type_of(victim))
        : static_cast<std::size_t>(PAWN);
}

// Least valuable attacker bit & piece type for SEE
Bitboard least_valuable_attacker(const Position& pos, Bitboard attackers,
                                 Color side, PieceType& outPt) noexcept {
    for (int pt = PAWN; pt <= KING; ++pt) {
        const Bitboard subset = attackers & pos.pieces(side, static_cast<PieceType>(pt));
        if (subset) {
            outPt = static_cast<PieceType>(pt);
            return subset & (~subset + 1ULL);
        }
    }
    outPt = NO_PIECE_TYPE;
    return 0ULL;
}

// Asymptotic gravity history updates
inline void update_history(int& entry, int bonus) noexcept {
    const int clamped = std::clamp(bonus, -HISTORY_MAX, HISTORY_MAX);
    const int absB = clamped < 0 ? -clamped : clamped;
    entry += clamped - (entry * absB) / HISTORY_MAX;
}

inline void update_history16(std::int16_t& entry, int bonus) noexcept {
    const int clamped = std::clamp(bonus, -HISTORY_MAX, HISTORY_MAX);
    const int absB = clamped < 0 ? -clamped : clamped;
    const int cur  = static_cast<int>(entry);
    const int next = cur + clamped - (cur * absB) / HISTORY_MAX;
    entry = static_cast<std::int16_t>(std::clamp(next, -HISTORY_MAX, HISTORY_MAX));
}

// Exponential moving average update for evaluation correction history cells
inline void update_corr_cell(std::int16_t& entry, int scaledDiff, int weight) noexcept {
    const int cur  = static_cast<int>(entry);
    const int next = (cur * (256 - weight) + scaledDiff * weight) / 256;
    entry = static_cast<std::int16_t>(std::clamp(next, -CORR_HIST_LIMIT, CORR_HIST_LIMIT));
}

// Fast MVV-LVA value (Queen = 14,400, Rook = 8,000, Minor = 5,280, Pawn = 1,600)
inline int mvv_lva(const Position& pos, Move m) noexcept {
    int score = 0;
    if (is_en_passant(m)) {
        score = eval::SEE_VALUE[PAWN] * 16 - eval::SEE_VALUE[PAWN];
    } else if (is_capture(m)) {
        const Piece victim   = pos.piece_on(move_to(m));
        const Piece attacker = pos.piece_on(move_from(m));
        const int v = victim   != NO_PIECE ? eval::SEE_VALUE[static_cast<std::size_t>(type_of(victim))]   : 0;
        const int a = attacker != NO_PIECE ? eval::SEE_VALUE[static_cast<std::size_t>(type_of(attacker))] : 0;
        score = v * 16 - a;
    }
    if (is_promotion(m)) {
        score += (eval::SEE_VALUE[static_cast<std::size_t>(promo_piece(m))] - eval::SEE_VALUE[PAWN]) * 16;
    }
    return score;
}

// Properly scaled capture score: MVV-LVA * 16 dominates piece-tier ordering (Q=230k, R=128k,
// B/N=84k, P=25k) while captureHistory ([-16k, +16k]) breaks ties without inverting victims!
inline int capture_score(const Position& pos, Move m, int capHist) noexcept {
    return mvv_lva(pos, m) * 16 + capHist;
}

// Incremental selection sort on parallel arrays
inline Move pick_best(MoveList& list, std::array<int, MAX_MOVES>& scores, int idx) noexcept {
    int bestIdx   = idx;
    int bestScore = scores[static_cast<std::size_t>(idx)];
    const int n   = list.size();
    for (int i = idx + 1; i < n; ++i) {
        const int s = scores[static_cast<std::size_t>(i)];
        if (s > bestScore) {
            bestScore = s;
            bestIdx   = i;
        }
    }
    if (bestIdx != idx) {
        std::swap(list[idx], list[bestIdx]);
        std::swap(scores[static_cast<std::size_t>(idx)],
                  scores[static_cast<std::size_t>(bestIdx)]);
    }
    return list[idx];
}

enum class MoveKind : std::uint8_t {
    TT,
    GOOD_NOISY,
    KILLER,
    COUNTER,
    QUIET,
    BAD_NOISY
};

} // namespace

// Static Exchange Evaluation (threshold formulation with X-ray discovery)
bool see_ge(const Position& pos, Move m, int threshold) noexcept {
    if (is_castle(m)) return threshold <= 0;

    const Square from = move_from(m);
    const Square to   = move_to(m);

    int nextVictimVal = 0;
    if (is_en_passant(m)) {
        nextVictimVal = eval::SEE_VALUE[PAWN];
    } else if (is_capture(m)) {
        const Piece cap = pos.piece_on(to);
        if (cap != NO_PIECE) {
            nextVictimVal = eval::SEE_VALUE[static_cast<std::size_t>(type_of(cap))];
        }
    }

    int swap = nextVictimVal - threshold;
    if (is_promotion(m)) {
        const PieceType promo = promo_piece(m);
        swap += eval::SEE_VALUE[static_cast<std::size_t>(promo)] - eval::SEE_VALUE[PAWN];
        nextVictimVal = eval::SEE_VALUE[static_cast<std::size_t>(promo)];
    } else {
        const Piece mover = pos.piece_on(from);
        nextVictimVal = eval::SEE_VALUE[static_cast<std::size_t>(type_of(mover))];
    }

    if (swap < 0) return false;

    swap = nextVictimVal - swap;
    if (swap <= 0) return true;

    Bitboard occ = pos.occupied() ^ bb::square_bb(from) ^ bb::square_bb(to);
    if (is_en_passant(m)) {
        const Square epCap = static_cast<Square>(
            static_cast<int>(to) - pawn_push(pos.side_to_move()));
        occ ^= bb::square_bb(epCap);
    }

    const Bitboard diagSliders = pos.pieces(BISHOP, QUEEN);
    const Bitboard orthSliders = pos.pieces(ROOK, QUEEN);
    Bitboard attackers = pos.attackers_to(to, occ) & occ;

    Color stm = ~pos.side_to_move();
    int res = 1;

    for (;;) {
        const Bitboard sideAtk = attackers & pos.pieces(stm);
        if (!sideAtk) break;

        PieceType pt = NO_PIECE_TYPE;
        const Bitboard lva = least_valuable_attacker(pos, sideAtk, stm, pt);
        if (!lva) break;

        res ^= 1;
        swap = eval::SEE_VALUE[static_cast<std::size_t>(pt)] - swap;

        if (pt == KING) {
            if (attackers & pos.pieces(~stm)) res ^= 1;
            break;
        }

        if (swap < res) break;

        occ ^= lva;
        if (pt == PAWN || pt == BISHOP || pt == QUEEN) {
            attackers |= bb::bishop_attacks(to, occ) & diagSliders;
        }
        if (pt == ROOK || pt == QUEEN) {
            attackers |= bb::rook_attacks(to, occ) & orthSliders;
        }
        attackers &= occ;
        stm = ~stm;
    }

    return res != 0;
}

TimeBudget compute_time_budget(const SearchLimits& limits, Color stm,
                               int moveOverheadMs, int fullmoveNumber) noexcept {
    TimeBudget tb{};
    const auto overhead = static_cast<std::int64_t>(std::max(0, moveOverheadMs));

    if (limits.infinite || limits.maxDepth > 0 || limits.maxNodes > 0) {
        if (limits.movetimeMs < 0 && limits.timeMs[stm] < 0) {
            return tb;
        }
    }

    if (limits.movetimeMs >= 0) {
        const std::int64_t guard = std::min<std::int64_t>(overhead, limits.movetimeMs / 5);
        const std::int64_t exact = std::max<std::int64_t>(1, limits.movetimeMs - guard);
        tb.softMs      = exact;
        tb.hardMs      = exact;
        tb.timeLimited = true;
        tb.strictFixed = true;
        return tb;
    }

    const std::int64_t rem = limits.timeMs[stm];
    if (rem >= 0) {
        const std::int64_t inc = std::max<std::int64_t>(0, limits.incMs[stm]);
        const std::int64_t safeOverhead = (rem > overhead + 10)
                                        ? overhead
                                        : std::max<std::int64_t>(0, rem - 5);
        const std::int64_t avail = std::max<std::int64_t>(1, rem - safeOverhead);

        std::int64_t mtg = 24;
        if (limits.movestogo > 0) {
            mtg = std::clamp<std::int64_t>(limits.movestogo + 1, 2, 50);
        } else {
            // Conserve slightly in early opening (moves 1-11) to fund complex middlegames & endgames
            const int openingExtra = std::max(0, 12 - std::max(1, fullmoveNumber)) / 2;
            mtg = 24 + static_cast<std::int64_t>(openingExtra);
            if (rem < 1200) {
                mtg = std::max<std::int64_t>(mtg, 42);
            } else if (rem < 4000) {
                mtg = std::max<std::int64_t>(mtg, 34);
            }
            if (inc == 0 && rem < 10000) {
                mtg += (rem < 4000) ? 5 : 3;
            }
        }

        // Prevent increment contribution from overwhelming a shallow remaining clock
        const std::int64_t incContrib = std::min((inc * 3) / 4, avail / 3);
        const std::int64_t base = avail / mtg + incContrib;

        int softCapPct = 30;
        int hardCapPct = 55;
        tb.maxScalePct = 245;
        if (rem < 1200) {
            softCapPct     = 15;
            hardCapPct     = 30;
            tb.maxScalePct = 150;
        } else if (rem < 4000) {
            softCapPct     = 22;
            hardCapPct     = 42;
            tb.maxScalePct = 195;
        }

        const std::int64_t softCap = std::max<std::int64_t>(1, (avail * softCapPct) / 100);
        const std::int64_t hardCap = std::max<std::int64_t>(1, (avail * hardCapPct) / 100);

        tb.softMs      = std::clamp<std::int64_t>((base * 84) / 100, 1, softCap);
        tb.hardMs      = std::clamp<std::int64_t>((base * 30) / 10, tb.softMs, hardCap);
        tb.timeLimited = true;
        tb.strictFixed = false;
    }
    return tb;
}

void SearchEngine::init() noexcept {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;

    eval::init();

    // Precompute continuous 1024-scaled LMR table
    for (int d = 1; d < 64; ++d) {
        for (int m = 1; m < 64; ++m) {
            const double r = 0.78 + (std::log(static_cast<double>(d))
                                   * std::log(static_cast<double>(m))) / 2.05;
            LMR_FP[static_cast<std::size_t>(d)][static_cast<std::size_t>(m)] =
                std::max(0, static_cast<int>(r * 1024.0));
        }
    }
}

void SearchEngine::WorkerState::reset_heuristics() noexcept {
    for (auto& k : killers) k = {MOVE_NONE, MOVE_NONE};
    for (auto& cm : counterMoves) cm.fill(MOVE_NONE);
    std::memset(history.data(), 0, sizeof(history));
    std::memset(captureHistory.data(), 0, sizeof(captureHistory));
    std::memset(pawnCorrHist.data(), 0, sizeof(pawnCorrHist));
    std::memset(nonPawnCorrHist.data(), 0, sizeof(nonPawnCorrHist));
    std::memset(minorCorrHist.data(), 0, sizeof(minorCorrHist));
    std::memset(contCorrHist.data(), 0, sizeof(contCorrHist));
    if (contHist1) std::memset(contHist1.get(), 0, sizeof(ContHistTable));
    if (contHist2) std::memset(contHist2.get(), 0, sizeof(ContHistTable));
    historyDirty = false;
    moveStack.fill(MOVE_NONE);
    pieceStack.fill(NO_PIECE);
    evalStack.fill(VALUE_NONE);
    doubleExts.fill(0);
    pvLen.fill(0);
    rootMoveNodes.fill(0ULL);
    minNmpPly = 0;
}

void SearchEngine::WorkerState::age_history() noexcept {
    if (historyDirty) {
        for (auto& c : history) {
            for (auto& f : c) {
                for (int& v : f) v /= 2;
            }
        }
        for (auto& side : captureHistory) {
            for (auto& vt : side) {
                for (auto& f : vt) {
                    for (std::int16_t& v : f) {
                        v = static_cast<std::int16_t>(v - v / 4);
                    }
                }
            }
        }
        auto decay_corr = [](auto& arr) noexcept {
            for (std::int16_t& v : arr) {
                v = static_cast<std::int16_t>((static_cast<int>(v) * 3) / 4);
            }
        };
        for (int c = 0; c < COLOR_NB; ++c) {
            decay_corr(pawnCorrHist[static_cast<std::size_t>(c)]);
            decay_corr(nonPawnCorrHist[static_cast<std::size_t>(c)][WHITE]);
            decay_corr(nonPawnCorrHist[static_cast<std::size_t>(c)][BLACK]);
            decay_corr(minorCorrHist[static_cast<std::size_t>(c)]);
        }
        for (auto& row : contCorrHist) decay_corr(row);

        auto decay_cont = [](ContHistTable& tbl) noexcept {
            for (auto& s : tbl) {
                for (auto& p1 : s) {
                    for (auto& sq1 : p1) {
                        for (auto& p2 : sq1) {
                            for (std::int16_t& v : p2) {
                                v = static_cast<std::int16_t>(v / 2);
                            }
                        }
                    }
                }
            }
        };
        if (contHist1) decay_cont(*contHist1);
        if (contHist2) decay_cont(*contHist2);
    }
    historyDirty = true;
    for (auto& k : killers) k = {MOVE_NONE, MOVE_NONE};
    moveStack.fill(MOVE_NONE);
    pieceStack.fill(NO_PIECE);
    evalStack.fill(VALUE_NONE);
    doubleExts.fill(0);
    rootMoveNodes.fill(0ULL);
    minNmpPly = 0;
}

void SearchEngine::WorkerState::update_pv(int ply, Move m) noexcept {
    const auto p = static_cast<std::size_t>(ply);
    pvTable[p][0] = m;
    if (ply + 1 < MAX_PLY) {
        const int childLen = std::min(pvLen[p + 1], MAX_PLY - ply - 1);
        for (int i = 0; i < childLen; ++i) {
            const auto ui = static_cast<std::size_t>(i);
            pvTable[p][ui + 1] = pvTable[p + 1][ui];
        }
        pvLen[p] = childLen + 1;
    } else {
        pvLen[p] = 1;
    }
}

Value SearchEngine::correct_eval(const Position& pos, const WorkerState& w,
                                 int ply, Value rawEval) noexcept {
    const auto sUs    = static_cast<std::size_t>(pos.side_to_move());
    const auto pIdx   = static_cast<std::size_t>(pos.pawn_key()            & (CORR_SIZE - 1ULL));
    const auto wNpIdx = static_cast<std::size_t>(pos.non_pawn_key(WHITE)   & (CORR_SIZE - 1ULL));
    const auto bNpIdx = static_cast<std::size_t>(pos.non_pawn_key(BLACK)   & (CORR_SIZE - 1ULL));
    const auto mIdx   = static_cast<std::size_t>(pos.minor_key()           & (CORR_SIZE - 1ULL));

    // Strictly damped weighted blend: max weight sum = 6+5+5+4+4 = 24 out of 32 (0.75 gain)
    // Guarantees monotonic convergence with zero positive-feedback oscillation!
    int corr = 0;
    corr += static_cast<int>(w.pawnCorrHist[sUs][pIdx])             * 6;
    corr += static_cast<int>(w.nonPawnCorrHist[sUs][WHITE][wNpIdx]) * 5;
    corr += static_cast<int>(w.nonPawnCorrHist[sUs][BLACK][bNpIdx]) * 5;
    corr += static_cast<int>(w.minorCorrHist[sUs][mIdx])            * 4;

    if (ply > 0) {
        const Move  pm = w.moveStack[static_cast<std::size_t>(ply - 1)];
        const Piece pp = w.pieceStack[static_cast<std::size_t>(ply - 1)];
        if (pm != MOVE_NONE && pp != NO_PIECE) {
            corr += static_cast<int>(w.contCorrHist[static_cast<std::size_t>(pp)][sqi(move_to(pm))]) * 4;
        }
    }

    const int delta = std::clamp(corr / (CORR_GRAIN * 32), -220, 220);
    return std::clamp(rawEval + delta, -VALUE_EVAL_MAX, VALUE_EVAL_MAX);
}

void SearchEngine::update_corr_hist(const Position& pos, WorkerState& w,
                                    int ply, int depth, Value diff) noexcept {
    const auto sUs    = static_cast<std::size_t>(pos.side_to_move());
    const auto pIdx   = static_cast<std::size_t>(pos.pawn_key()            & (CORR_SIZE - 1ULL));
    const auto wNpIdx = static_cast<std::size_t>(pos.non_pawn_key(WHITE)   & (CORR_SIZE - 1ULL));
    const auto bNpIdx = static_cast<std::size_t>(pos.non_pawn_key(BLACK)   & (CORR_SIZE - 1ULL));
    const auto mIdx   = static_cast<std::size_t>(pos.minor_key()           & (CORR_SIZE - 1ULL));

    const int scaledDiff = std::clamp(diff * CORR_GRAIN, -CORR_HIST_LIMIT, CORR_HIST_LIMIT);
    const int weight     = std::min(depth * depth + 2 * depth + 1, 96);

    update_corr_cell(w.pawnCorrHist[sUs][pIdx],             scaledDiff, weight);
    update_corr_cell(w.nonPawnCorrHist[sUs][WHITE][wNpIdx], scaledDiff, (weight * 3) / 4);
    update_corr_cell(w.nonPawnCorrHist[sUs][BLACK][bNpIdx], scaledDiff, (weight * 3) / 4);
    update_corr_cell(w.minorCorrHist[sUs][mIdx],            scaledDiff, weight / 2);

    if (ply > 0) {
        const Move  pm = w.moveStack[static_cast<std::size_t>(ply - 1)];
        const Piece pp = w.pieceStack[static_cast<std::size_t>(ply - 1)];
        if (pm != MOVE_NONE && pp != NO_PIECE) {
            update_corr_cell(w.contCorrHist[static_cast<std::size_t>(pp)][sqi(move_to(pm))],
                             scaledDiff, weight / 2);
        }
    }
}

SearchEngine::SearchEngine()
    : tt_(64), mainWorker_(std::make_unique<WorkerState>()) {
    init();
    mainWorker_->reset_heuristics();
}

void SearchEngine::new_game() noexcept {
    tt_.clear();
    eval::clear_pawn_cache();
    mainWorker_->reset_heuristics();
}

std::int64_t SearchEngine::elapsed_ms() const noexcept {
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime_).count();
}

std::uint64_t SearchEngine::total_nodes() const noexcept {
    std::uint64_t sum = mainWorker_->nodes.load(std::memory_order_relaxed);
    for (const auto& hw : activeWorkers_) {
        sum += hw->nodes.load(std::memory_order_relaxed);
    }
    return sum;
}

void SearchEngine::check_limits(WorkerState& w) noexcept {
    if ((w.localNodes & 1023ULL) != 0ULL) return;

    w.nodes.store(w.localNodes, std::memory_order_relaxed);

    if (stop_.load(std::memory_order_relaxed)) {
        w.aborted = true;
        return;
    }

    if (w.threadId == 0) {
        if (maxNodes_ > 0 && total_nodes() >= maxNodes_) {
            stop_.store(true, std::memory_order_relaxed);
            w.aborted = true;
            return;
        }
        if (budget_.timeLimited && elapsed_ms() >= budget_.hardMs) {
            stop_.store(true, std::memory_order_relaxed);
            w.aborted = true;
        }
    }
}

Value SearchEngine::qsearch(Position& pos, WorkerState& w, int ply,
                            Value alpha, Value beta) noexcept {
    ++w.localNodes;
    check_limits(w);
    if (w.aborted) return VALUE_ZERO;

    if (ply > w.seldepth) w.seldepth = ply;

    if (pos.is_draw(ply)) return VALUE_DRAW;
    if (ply >= MAX_PLY - 1) return eval::evaluate(pos);

    const Color us = pos.side_to_move();
    const auto sUs = static_cast<std::size_t>(us);
    const Key key  = pos.key();
    const bool isPv = (beta - alpha > 1);
    const TTProbe ttp = tt_.probe(key, ply);
    const Move ttMove = ttp.hit ? ttp.move : MOVE_NONE;
    const bool ttPv   = isPv || ttp.pv;

    if (ttp.hit && !isPv && ttp.score != VALUE_NONE) {
        if (ttp.bound == BOUND_EXACT ||
            (ttp.bound == BOUND_LOWER && ttp.score >= beta) ||
            (ttp.bound == BOUND_UPPER && ttp.score <= alpha)) {
            return ttp.score;
        }
    }

    const bool inCheck = pos.in_check();
    Value bestScore = -VALUE_INFINITE;
    Value rawEval   = VALUE_NONE;
    Value corrEval  = VALUE_NONE;

    if (!inCheck) {
        rawEval  = (ttp.hit && ttp.staticEval != VALUE_NONE) ? ttp.staticEval : eval::evaluate(pos);
        corrEval = correct_eval(pos, w, ply, rawEval);

        Value standPat = corrEval;
        if (ttp.hit && ttp.score != VALUE_NONE && !is_mate_score(ttp.score)) {
            if ((ttp.bound == BOUND_LOWER && ttp.score > standPat) ||
                (ttp.bound == BOUND_UPPER && ttp.score < standPat) ||
                ttp.bound == BOUND_EXACT) {
                standPat = ttp.score;
            }
        }
        if (standPat >= beta) return standPat;
        if (standPat > alpha) alpha = standPat;
        bestScore = standPat;
    }

    MoveList list;
    if (inCheck) {
        movegen::generate_all(pos, list);
    } else {
        movegen::generate_captures(pos, list);
    }

    // Score captures by MVV-LVA * 16 + captureHistory (lazy SEE inside loop!)
    std::array<int, MAX_MOVES> scores;
    for (int i = 0; i < list.size(); ++i) {
        const Move m = list[i];
        const auto ui = static_cast<std::size_t>(i);
        if (m == ttMove) {
            scores[ui] = 1'000'000'000;
        } else if (is_tactical(m)) {
            const Piece vic = captured_piece_of(pos, m, us);
            const int capH = static_cast<int>(
                w.captureHistory[sUs][victim_idx(vic)][sqi(move_from(m))][sqi(move_to(m))]);
            scores[ui] = 10'000'000 + capture_score(pos, m, capH);
        } else {
            scores[ui] = w.history[sUs][sqi(move_from(m))][sqi(move_to(m))];
        }
    }

    const Value origAlpha   = alpha;
    const bool  lateEndgame = pos.game_phase() <= 3;
    Move bestMove = MOVE_NONE;
    int  legalCount = 0;

    for (int i = 0; i < list.size(); ++i) {
        const Move m = pick_best(list, scores, i);

        if (!inCheck) {
            if (!is_promotion(m) && !lateEndgame) {
                const Piece vic = captured_piece_of(pos, m, us);
                const int gain = (vic != NO_PIECE)
                    ? eval::SEE_VALUE[static_cast<std::size_t>(type_of(vic))] : 0;
                if (corrEval + gain + 220 <= alpha) continue;
            }
            if (!see_ge(pos, m, 0)) continue;
        }

        const Piece movedPc = pos.piece_on(move_from(m));
        UndoInfo undo;
        if (!pos.make_move(m, undo)) continue;
        ++legalCount;
        tt_.prefetch(pos.key());
        eval::prefetch_pawns(pos.pawn_key());

        w.moveStack[static_cast<std::size_t>(ply)]  = m;
        w.pieceStack[static_cast<std::size_t>(ply)] = movedPc;

        const Value score = -qsearch(pos, w, ply + 1, -beta, -alpha);
        pos.unmake_move(m, undo);

        if (w.aborted) return VALUE_ZERO;

        if (score > bestScore) {
            bestScore = score;
            if (score > alpha) {
                alpha = score;
                bestMove = m;
                if (score >= beta) {
                    tt_.store(key, bestMove, bestScore, rawEval, 0, BOUND_LOWER, ply, ttPv);
                    return bestScore;
                }
            }
        }
    }

    if (inCheck && legalCount == 0) {
        return mated_in(ply);
    }

    const Bound bound = (bestScore > origAlpha) ? BOUND_EXACT : BOUND_UPPER;
    tt_.store(key, bestMove, bestScore, rawEval, 0, bound, ply, ttPv);
    return bestScore;
}

// Inlined inside SearchEngine::negamax to keep hot search state register-resident.

Value SearchEngine::negamax(Position& pos, WorkerState& w, int depth, int ply,
                            Value alpha, Value beta, bool isPv, bool cutNode, bool allowNull,
                            const std::vector<Move>* rootFilter, Move excluded) noexcept {
    const bool isRoot   = (ply == 0);
    const bool isNormal = (excluded == MOVE_NONE);
    const auto plyU     = static_cast<std::size_t>(ply);
    w.clear_pv(ply);

    if (depth <= 0) {
        return qsearch(pos, w, ply, alpha, beta);
    }

    ++w.localNodes;
    check_limits(w);
    if (w.aborted) return VALUE_ZERO;

    if (ply > w.seldepth) w.seldepth = ply;

    if (!isRoot) {
        if (pos.is_draw(ply)) return VALUE_DRAW;
        if (ply >= MAX_PLY - 1) return eval::evaluate(pos);

        // Mate-distance pruning
        alpha = std::max(alpha, mated_in(ply));
        beta  = std::min(beta,  mate_in(ply + 1));
        if (alpha >= beta) return alpha;
    }

    w.doubleExts[plyU] = isRoot ? 0 : w.doubleExts[plyU - 1];

    const bool inCheck = pos.in_check();
    if (inCheck && ply < MAX_PLY - 4) {
        ++depth;
    }

    const Color us = pos.side_to_move();
    const auto sUs = static_cast<std::size_t>(us);
    const Key key  = pos.key();

    // Probe 4-way TT bucket (skip cutoffs when inside a singular exclusion probe)
    const TTProbe ttp = isNormal ? tt_.probe(key, ply) : TTProbe{};
    const Move ttMove = ttp.hit ? ttp.move : MOVE_NONE;
    const bool ttPv   = isPv || ttp.pv;

    if (isNormal && !isPv && !isRoot && ttp.hit && ttp.depth >= depth
        && ttp.score != VALUE_NONE && pos.halfmove_clock() < 96) {
        if (ttp.bound == BOUND_EXACT ||
            (ttp.bound == BOUND_LOWER && ttp.score >= beta) ||
            (ttp.bound == BOUND_UPPER && ttp.score <= alpha)) {
            return ttp.score;
        }
    }

    // Multi-table corrected static evaluation
    Value rawEval    = VALUE_NONE;
    Value staticEval = VALUE_NONE;
    bool  improving  = false;

    if (!inCheck) {
        rawEval = (ttp.hit && ttp.staticEval != VALUE_NONE)
                ? ttp.staticEval
                : eval::evaluate(pos);
        staticEval = correct_eval(pos, w, ply, rawEval);

        if (isNormal && ttp.hit && ttp.score != VALUE_NONE && !is_mate_score(ttp.score)) {
            if ((ttp.bound == BOUND_LOWER && ttp.score > staticEval) ||
                (ttp.bound == BOUND_UPPER && ttp.score < staticEval) ||
                ttp.bound == BOUND_EXACT) {
                staticEval = ttp.score;
            }
        }

        if (isNormal) {
            w.evalStack[plyU] = staticEval;
        }
        if (ply >= 2 && w.evalStack[plyU - 2] != VALUE_NONE) {
            improving = staticEval > w.evalStack[plyU - 2];
        } else if (ply >= 4 && w.evalStack[plyU - 4] != VALUE_NONE) {
            improving = staticEval > w.evalStack[plyU - 4];
        }
    } else if (isNormal) {
        w.evalStack[plyU] = VALUE_NONE;
    }

    // Pre-move forward pruning (strictly non-PV, non-root, not in check, not excluded)
    if (isNormal && !isPv && !isRoot && !inCheck) {
        const bool ttSaysBelowBeta = ttp.hit && ttp.bound == BOUND_UPPER
                                  && ttp.depth >= depth - 3 && ttp.score < beta;

        // 1. Razoring (shallow fail-low verification)
        if (depth <= 2 && !is_mate_score(alpha)
            && staticEval + 280 + 140 * depth <= alpha) {
            const Value rz = qsearch(pos, w, ply, alpha, alpha + 1);
            if (w.aborted) return VALUE_ZERO;
            if (rz <= alpha) return rz;
        }

        // 2. Reverse Futility Pruning (Static Null Move)
        if (depth <= 7 && !is_mate_score(beta) && !ttSaysBelowBeta) {
            const int margin = RFP_MARGIN[static_cast<std::size_t>(depth)]
                             - (improving ? 55 : 0);
            if (staticEval - margin >= beta) {
                return (staticEval + beta) / 2;
            }
        }

        // 3. Null Move Pruning (NMP) with zugzwang protection & high-depth verification
        const int ownNpPhase = pos.non_pawn_phase(us);
        const bool safeMaterialForNmp = (ownNpPhase >= 2)
            || (ownNpPhase == 1 && depth <= 7 && bb::popcount(pos.pieces(us, PAWN)) >= 3);

        if (allowNull && ply >= w.minNmpPly && depth >= 3 && staticEval >= beta
            && !is_mate_score(beta) && !ttSaysBelowBeta && safeMaterialForNmp) {
            const int R = 3 + depth / 4 + std::min((staticEval - beta) / 180, 3);
            const int nullDepth = std::max(0, depth - R);

            UndoInfo nullUndo;
            pos.make_null_move(nullUndo);
            tt_.prefetch(pos.key());
            w.moveStack[plyU]  = MOVE_NONE;
            w.pieceStack[plyU] = NO_PIECE;

            const Value nullScore = -negamax(pos, w, nullDepth, ply + 1,
                                             -beta, -beta + 1, false, !cutNode, false);
            pos.unmake_null_move(nullUndo);

            if (w.aborted) return VALUE_ZERO;
            if (nullScore >= beta) {
                const Value verified = is_mate_score(nullScore) ? beta : nullScore;
                if (depth < 12 || w.minNmpPly > 0) {
                    return verified;
                }
                const int savedMinNmp = w.minNmpPly;
                w.minNmpPly = ply + (nullDepth * 3) / 4;
                const Value v = negamax(pos, w, nullDepth, ply,
                                        beta - 1, beta, false, cutNode, false);
                w.minNmpPly = savedMinNmp;
                if (w.aborted) return VALUE_ZERO;
                if (v >= beta) return verified;
            }
        }

        // 4. ProbCut: prove high-margin tactical beta cutoffs cheaply in non-pawn endgames
        if (depth >= 5 && allowNull && !is_mate_score(beta) && beta < MATE_BOUNDARY
            && pos.game_phase() >= 4) {
            const Value pbBeta = beta + 190 - (improving ? 40 : 0);
            const bool ttBlocks = ttp.hit && ttp.depth >= depth - 4
                               && ttp.bound == BOUND_UPPER && ttp.score < pbBeta;
            if (!ttBlocks && staticEval + 220 >= pbBeta) {
                MoveList caps;
                movegen::generate_captures(pos, caps);
                std::array<int, MAX_MOVES> capScores;
                for (int i = 0; i < caps.size(); ++i) {
                    capScores[static_cast<std::size_t>(i)] = mvv_lva(pos, caps[i]);
                }
                for (int i = 0; i < caps.size(); ++i) {
                    const Move cm = pick_best(caps, capScores, i);
                    if (!see_ge(pos, cm, pbBeta - staticEval)) continue;

                    const Piece cpc = pos.piece_on(move_from(cm));
                    UndoInfo cu;
                    if (!pos.make_move(cm, cu)) continue;
                    w.moveStack[plyU]  = cm;
                    w.pieceStack[plyU] = cpc;

                    Value s = -qsearch(pos, w, ply + 1, -pbBeta, -pbBeta + 1);
                    if (s >= pbBeta && !w.aborted) {
                        s = -negamax(pos, w, depth - 4, ply + 1,
                                     -pbBeta, -pbBeta + 1, false, !cutNode, false);
                    }
                    pos.unmake_move(cm, cu);

                    if (w.aborted) return VALUE_ZERO;
                    if (s >= pbBeta) {
                        tt_.store(key, cm, s, rawEval, depth - 3, BOUND_LOWER, ply, ttPv);
                        return s;
                    }
                }
            }
        }
    }

    // Internal Iterative Reduction on deep nodes lacking a TT move
    if (isNormal && depth >= 4 && ttMove == MOVE_NONE && (isPv || depth >= 6)) {
        --depth;
    }

    // Continuation-history slices (1-ply & 2-ply) + Countermove
    const Move  prev1   = (ply >= 1) ? w.moveStack[plyU - 1]  : MOVE_NONE;
    const Piece prevPc1 = (ply >= 1) ? w.pieceStack[plyU - 1] : NO_PIECE;
    const bool  hasPrev1 = (prev1 != MOVE_NONE && prevPc1 != NO_PIECE);
    const Move  prev2   = (ply >= 2) ? w.moveStack[plyU - 2]  : MOVE_NONE;
    const Piece prevPc2 = (ply >= 2) ? w.pieceStack[plyU - 2] : NO_PIECE;
    const bool  hasPrev2 = (prev2 != MOVE_NONE && prevPc2 != NO_PIECE);

    ContSlice* const sub1 = hasPrev1
        ? &(*w.contHist1)[sUs][pt_index(prevPc1)][sqi(move_to(prev1))] : nullptr;
    ContSlice* const sub2 = hasPrev2
        ? &(*w.contHist2)[sUs][pt_index(prevPc2)][sqi(move_to(prev2))] : nullptr;
    const Move counterMove = hasPrev1
        ? w.counterMoves[static_cast<std::size_t>(prevPc1)][sqi(move_to(prev1))] : MOVE_NONE;

    const Move killer0 = w.killers[plyU][0];
    const Move killer1 = w.killers[plyU][1];

    const Bitboard enemyPawnAtk = (us == WHITE)
        ? bb::pawn_attacks_bb<BLACK>(pos.pieces(BLACK, PAWN))
        : bb::pawn_attacks_bb<WHITE>(pos.pieces(WHITE, PAWN));

    const bool rootRestricted = (isRoot && rootFilter != nullptr && !rootFilter->empty());
    auto passes_root_filter = [&](Move m) noexcept -> bool {
        if (!rootRestricted) return true;
        return std::find(rootFilter->begin(), rootFilter->end(), m) != rootFilter->end();
    };

    auto quiet_hist = [&](Move m, Piece pc) noexcept -> int {
        int h = w.history[sUs][sqi(move_from(m))][sqi(move_to(m))];
        if (pc != NO_PIECE) {
            const auto pti = pt_index(pc);
            const auto ti  = sqi(move_to(m));
            if (sub1 != nullptr) h += static_cast<int>((*sub1)[pti][ti]);
            if (sub2 != nullptr) h += static_cast<int>((*sub2)[pti][ti]);
        }
        return h;
    };

    auto cap_hist = [&](Move m, Piece vic) noexcept -> int {
        return static_cast<int>(
            w.captureHistory[sUs][victim_idx(vic)][sqi(move_from(m))][sqi(move_to(m))]);
    };

    // Per-move search state (register-resident across the inlined search_move lambda)
    const Value origAlpha = alpha;
    Value bestScore = -VALUE_INFINITE;
    Move  bestMove  = MOVE_NONE;
    int   legalMoves = 0;

    std::array<Move, MAX_MOVES>         quietsTried;
    std::array<std::uint8_t, MAX_MOVES> quietPieces;
    int quietCount = 0;
    std::array<Move, MAX_MOVES>         capsTried;
    std::array<std::uint8_t, MAX_MOVES> capVictims;
    int capCount = 0;

    const bool canFutility = !isPv && !isRoot && !inCheck && depth <= 4
                          && !is_mate_score(alpha)
                          && (staticEval + FUTILITY_MARGIN[static_cast<std::size_t>(depth)] <= alpha);

    const int lmpLimit = (depth <= 4)
        ? (improving ? LMP_IMP[static_cast<std::size_t>(depth)]
                     : LMP_NON_IMP[static_cast<std::size_t>(depth)])
        : MAX_MOVES;

    const Bitboard enemyPawns = pos.pieces(~us, PAWN);

    bool  multiCutHit   = false;
    Value multiCutScore = VALUE_ZERO;

    auto search_move = [&](Move m, MoveKind kind) noexcept -> bool {
        if (m == excluded || !passes_root_filter(m)) return false;

        const Square from     = move_from(m);
        const Square to       = move_to(m);
        const Piece  movedPc  = pos.piece_on(from);
        const bool   tactical = is_tactical(m);
        const Piece  vic      = tactical ? captured_piece_of(pos, m, us) : NO_PIECE;
        const bool   isKiller  = (kind == MoveKind::KILLER);
        const bool   isCounter = (kind == MoveKind::COUNTER);
        const bool   isBadCap  = (kind == MoveKind::BAD_NOISY);

        const bool escapesPawnThreat = !tactical && movedPc != NO_PIECE
                                    && type_of(movedPc) != PAWN
                                    && ((bb::square_bb(from) & enemyPawnAtk) != 0ULL);
        const int  toRelRank = (!tactical && movedPc != NO_PIECE && type_of(movedPc) == PAWN)
                             ? relative_rank(us, to) : 0;
        const bool passedAdvancedPush = (toRelRank >= 6)
                                     && (bb::passed_mask(us, to) & enemyPawns) == 0ULL
                                     && see_ge(pos, m, 0);

        const int qHist = (!tactical && movedPc != NO_PIECE) ? quiet_hist(m, movedPc) : 0;

        // Pre-make forward pruning (lazy gives_check: only called when a rule actually triggers!)
        if (kind != MoveKind::TT && !isRoot && !isPv && !inCheck && legalMoves >= 1
            && bestScore > VALUE_MATED_IN_MAX_PLY
            && !isKiller && !isCounter && !escapesPawnThreat && !passedAdvancedPush) {
            bool prune = false;
            if (!tactical) {
                if (depth <= 4 && quietCount >= lmpLimit && qHist < 4096) {
                    prune = true;
                } else if (canFutility) {
                    prune = true;
                } else if (depth <= 4 && qHist < -2400 * depth) {
                    prune = true;
                } else if (depth <= 4 && quietCount >= 2 && qHist < 2048
                           && !see_ge(pos, m, -65 * depth)) {
                    prune = true;
                }
            } else if (!is_promotion(m) && isBadCap && depth <= 4
                       && !see_ge(pos, m, -90 * depth)) {
                prune = true;
            }
            if (prune && !pos.gives_check(m)) {
                return false;
            }
        }

        // Singular / Double / Negative Extension + Multi-Cut (strictly for the TT move!)
        int extension = 0;
        if (kind == MoveKind::TT && isNormal && !isRoot && !inCheck
            && depth >= 8 && ttp.hit && ttp.depth >= depth - 3
            && (ttp.bound & BOUND_LOWER) != 0 && ttp.score != VALUE_NONE
            && !is_mate_score(ttp.score) && ttp.score < MATE_BOUNDARY) {
            const Value singularBeta = std::max(ttp.score - 2 * depth, -MATE_BOUNDARY);
            const int   seDepth      = (depth - 1) / 2;

            const Value seScore = negamax(pos, w, seDepth, ply,
                                          singularBeta - 1, singularBeta,
                                          false, cutNode, false, nullptr, m);
            if (w.aborted) return true;

            if (seScore < singularBeta) {
                extension = 1;
                if (!isPv && seScore < singularBeta - 25 && w.doubleExts[plyU] < MAX_DOUBLE_EXT) {
                    extension = 2;
                    w.doubleExts[plyU] = w.doubleExts[plyU - 1] + 1;
                }
            } else if (!isPv && seScore >= beta && !is_mate_score(seScore)) {
                multiCutHit   = true;
                multiCutScore = seScore;
                return true;
            } else if (ttp.score >= beta) {
                extension = -1;
            }
        }

        if (extension == 0 && !isRoot && (isPv || ttPv) && passedAdvancedPush
            && toRelRank == 6 && pos.game_phase() <= 8 && depth >= 2 && depth <= 10) {
            extension = 1;
        }

        UndoInfo undo;
        if (!pos.make_move(m, undo)) return false;
        ++legalMoves;

        const bool givesCheck = pos.in_check();
        tt_.prefetch(pos.key());
        eval::prefetch_pawns(pos.pawn_key());

        w.moveStack[plyU]  = m;
        w.pieceStack[plyU] = movedPc;

        const std::uint64_t nodesBefore = w.localNodes;
        const int newDepth = std::max(0, depth - 1 + extension);
        Value score = VALUE_ZERO;

        if (legalMoves == 1) {
            score = -negamax(pos, w, newDepth, ply + 1, -beta, -alpha,
                             isPv, isPv ? false : !cutNode, true);
        } else {
            int reduction = 0;
            if (depth >= 3 && legalMoves >= (isPv ? 3 : 2) && !inCheck && !givesCheck) {
                if (!tactical) {
                    int r = LMR_FP[static_cast<std::size_t>(std::min(depth, 63))]
                                  [static_cast<std::size_t>(std::min(legalMoves, 63))];
                    if (isPv)                      r -= 1024;
                    else if (ttPv)                 r -=  512;
                    if (cutNode)                   r += 1024;
                    if (!improving)                r +=  768;
                    if (isKiller || isCounter)     r -=  768;
                    if (escapesPawnThreat)         r -=  768;
                    if (passedAdvancedPush)        r -= 1024;
                    r -= std::clamp((qHist * 1024) / 8192, -2048, 2048);

                    reduction = std::clamp(r >> 10, 0, std::max(0, newDepth - 1));
                } else if (!isPv && !is_promotion(m) && isBadCap && legalMoves >= 3) {
                    reduction = std::min(1 + (cutNode ? 1 : 0), std::max(0, newDepth - 1));
                }
            }

            score = -negamax(pos, w, newDepth - reduction, ply + 1,
                             -alpha - 1, -alpha, false, true, true);

            if (score > alpha && reduction > 0 && !w.aborted) {
                const bool doDeeper    = (newDepth >= 2 && score > alpha + 60 + 2 * newDepth);
                const bool doShallower = (score < bestScore + newDepth);
                const int  maxReDepth  = std::max(1, MAX_PLY - ply - 2);
                const int  reDepth     = std::clamp(newDepth + (doDeeper ? 1 : 0) - (doShallower ? 1 : 0),
                                                    1, maxReDepth);
                score = -negamax(pos, w, reDepth, ply + 1,
                                 -alpha - 1, -alpha, false, !cutNode, true);
            }

            if (score > alpha && score < beta && isPv && !w.aborted) {
                score = -negamax(pos, w, newDepth, ply + 1,
                                 -beta, -alpha, true, false, true);
            }
        }

        pos.unmake_move(m, undo);

        if (isRoot && w.threadId == 0) {
            w.rootMoveNodes[static_cast<std::size_t>(m & 0x0FFFu)] += (w.localNodes - nodesBefore);
        }

        if (w.aborted) return true;

        if (score > bestScore) {
            bestScore = score;
            if (score > alpha) {
                alpha = score;
                bestMove = m;
                if (isPv) w.update_pv(ply, m);

                if (score >= beta) {
                    const int bonus = std::min(depth * depth * 16, 1600);
                    if (!tactical) {
                        if (m != w.killers[plyU][0]) {
                            w.killers[plyU][1] = w.killers[plyU][0];
                            w.killers[plyU][0] = m;
                        }
                        if (hasPrev1) {
                            w.counterMoves[static_cast<std::size_t>(prevPc1)][sqi(move_to(prev1))] = m;
                        }

                        update_history(w.history[sUs][sqi(from)][sqi(to)], bonus);
                        if (movedPc != NO_PIECE) {
                            const auto pti = pt_index(movedPc);
                            if (sub1 != nullptr) update_history16((*sub1)[pti][sqi(to)], bonus);
                            if (sub2 != nullptr) update_history16((*sub2)[pti][sqi(to)], bonus);
                        }

                        for (int q = 0; q < quietCount; ++q) {
                            const Move  fm  = quietsTried[static_cast<std::size_t>(q)];
                            const Piece fpc = static_cast<Piece>(quietPieces[static_cast<std::size_t>(q)]);
                            update_history(w.history[sUs][sqi(move_from(fm))][sqi(move_to(fm))], -bonus);
                            if (fpc != NO_PIECE) {
                                const auto fpti = pt_index(fpc);
                                const auto fti  = sqi(move_to(fm));
                                if (sub1 != nullptr) update_history16((*sub1)[fpti][fti], -bonus);
                                if (sub2 != nullptr) update_history16((*sub2)[fpti][fti], -bonus);
                            }
                        }
                    } else if (is_capture(m)) {
                        update_history16(
                            w.captureHistory[sUs][victim_idx(vic)][sqi(from)][sqi(to)], bonus);
                        for (int q = 0; q < capCount; ++q) {
                            const Move  fm  = capsTried[static_cast<std::size_t>(q)];
                            const Piece fvc = static_cast<Piece>(capVictims[static_cast<std::size_t>(q)]);
                            update_history16(
                                w.captureHistory[sUs][victim_idx(fvc)][sqi(move_from(fm))][sqi(move_to(fm))],
                                -bonus);
                        }
                    }
                    return true;
                }
            }
        }

        if (tactical && is_capture(m) && capCount < MAX_MOVES) {
            const auto ci = static_cast<std::size_t>(capCount++);
            capsTried[ci]  = m;
            capVictims[ci] = static_cast<std::uint8_t>(vic);
        } else if (!tactical && quietCount < MAX_MOVES) {
            const auto qi = static_cast<std::size_t>(quietCount++);
            quietsTried[qi] = m;
            quietPieces[qi] = static_cast<std::uint8_t>(movedPc);
        }

        return false;
    };

    // =========================================================================
    // 5-Stage Zero-Allocation Lazy MovePicker (skipped entirely on TT cutoffs!)
    // =========================================================================
    bool cutoff = false;

    // Stage 0: TT move fast path
    const bool validTtMove = (ttMove != MOVE_NONE && ttMove != excluded && pos.is_pseudo_legal(ttMove));
    if (validTtMove) {
        cutoff = search_move(ttMove, MoveKind::TT);
    }

    if (!cutoff && !w.aborted) {
        MoveList badNoisy;

        // Stage 1: Noisy moves (captures & promotions) with lazy SEE deferral of losing captures
        {
            MoveList noisy;
            movegen::generate_noisy(pos, noisy);
            std::array<int, MAX_MOVES> nScores;
            for (int i = 0; i < noisy.size(); ++i) {
                const Move m = noisy[i];
                const Piece vic = captured_piece_of(pos, m, us);
                nScores[static_cast<std::size_t>(i)] = capture_score(pos, m, cap_hist(m, vic));
            }

            for (int i = 0; i < noisy.size() && !cutoff && !w.aborted; ++i) {
                const Move m = pick_best(noisy, nScores, i);
                if (m == ttMove || m == excluded) continue;

                if (!see_ge(pos, m, 0)) {
                    badNoisy.push(m);
                    continue;
                }
                cutoff = search_move(m, MoveKind::GOOD_NOISY);
            }
        }

        // Stage 2: Killers & Countermove fast path
        Move triedK0 = MOVE_NONE;
        Move triedK1 = MOVE_NONE;
        Move triedCm = MOVE_NONE;
        if (!cutoff && !w.aborted) {
            if (killer0 != MOVE_NONE && killer0 != ttMove && killer0 != excluded
                && !is_tactical(killer0) && pos.is_pseudo_legal(killer0)) {
                triedK0 = killer0;
                cutoff = search_move(killer0, MoveKind::KILLER);
            }
            if (!cutoff && !w.aborted && killer1 != MOVE_NONE && killer1 != ttMove && killer1 != excluded
                && killer1 != triedK0 && !is_tactical(killer1) && pos.is_pseudo_legal(killer1)) {
                triedK1 = killer1;
                cutoff = search_move(killer1, MoveKind::KILLER);
            }
            if (!cutoff && !w.aborted && counterMove != MOVE_NONE && counterMove != ttMove
                && counterMove != excluded && counterMove != triedK0 && counterMove != triedK1
                && !is_tactical(counterMove) && pos.is_pseudo_legal(counterMove)) {
                triedCm = counterMove;
                cutoff = search_move(counterMove, MoveKind::COUNTER);
            }
        }

        // Stage 3: Remaining Quiet moves
        if (!cutoff && !w.aborted) {
            MoveList quiets;
            movegen::generate_quiets(pos, quiets);
            std::array<int, MAX_MOVES> qScores;
            for (int i = 0; i < quiets.size(); ++i) {
                const Move  m  = quiets[i];
                const Piece pc = pos.piece_on(move_from(m));
                int sc = quiet_hist(m, pc);
                if (pc != NO_PIECE && type_of(pc) != PAWN
                    && (bb::square_bb(move_from(m)) & enemyPawnAtk)) {
                    sc += 6'000;
                }
                qScores[static_cast<std::size_t>(i)] = sc;
            }

            for (int i = 0; i < quiets.size() && !cutoff && !w.aborted; ++i) {
                const Move m = pick_best(quiets, qScores, i);
                if (m == ttMove || m == excluded || m == triedK0 || m == triedK1 || m == triedCm) {
                    continue;
                }
                cutoff = search_move(m, MoveKind::QUIET);
            }
        }

        // Stage 4: Deferred Bad Noisy (SEE < 0) captures
        if (!cutoff && !w.aborted) {
            for (int i = 0; i < badNoisy.size() && !cutoff && !w.aborted; ++i) {
                const Move m = badNoisy[i];
                cutoff = search_move(m, MoveKind::BAD_NOISY);
            }
        }
    }

    if (w.aborted) return VALUE_ZERO;
    if (multiCutHit) return multiCutScore;

    if (legalMoves == 0) {
        return isNormal ? (inCheck ? mated_in(ply) : VALUE_DRAW) : alpha;
    }

    const Bound bound = (bestScore >= beta)     ? BOUND_LOWER
                      : (bestScore > origAlpha) ? BOUND_EXACT
                                                : BOUND_UPPER;

    if (isNormal) {
        if (!inCheck && !is_mate_score(bestScore)
            && (bestMove == MOVE_NONE || !is_tactical(bestMove))
            && (bound == BOUND_EXACT
                || (bound == BOUND_LOWER && bestScore > staticEval)
                || (bound == BOUND_UPPER && bestScore < staticEval))) {
            update_corr_hist(pos, w, ply, depth, bestScore - rawEval);
        }
        tt_.store(key, bestMove, bestScore, rawEval, depth, bound, ply, ttPv);
    }

    return bestScore;
}

void SearchEngine::emit_info(const WorkerState& w, int depth, Value score,
                             Bound bound, Move fallbackMove, int multiPvIdx,
                             const Move* customPv, int customPvLen) const {
    const std::int64_t ms = elapsed_ms();
    const std::uint64_t nodes = total_nodes();
    const std::uint64_t nps = (ms > 0)
        ? (nodes * 1000ULL) / static_cast<std::uint64_t>(ms)
        : nodes * 1000ULL;

    std::cout << "info depth " << depth
              << " seldepth " << std::max(depth, w.seldepth);
    if (multiPvIdx > 0) {
        std::cout << " multipv " << multiPvIdx;
    }

    if (is_mate_score(score)) {
        const int plies = (score > 0)
            ? std::max(1, VALUE_MATE - score)
            : std::min(-1, -(VALUE_MATE + score));
        const int moves = (plies > 0) ? (plies + 1) / 2 : (plies - 1) / 2;
        std::cout << " score mate " << moves;
    } else {
        std::cout << " score cp " << score;
    }

    if (bound == BOUND_LOWER)      std::cout << " lowerbound";
    else if (bound == BOUND_UPPER) std::cout << " upperbound";

    std::cout << " nodes " << nodes
              << " nps " << nps
              << " hashfull " << tt_.hashfull()
              << " time " << ms
              << " pv";

    const Move* pvPtr = customPv ? customPv : w.pvTable[0].data();
    const int   pvLen = customPv ? customPvLen : w.pvLen[0];
    if (pvLen > 0) {
        for (int i = 0; i < pvLen; ++i) {
            const Move pm = pvPtr[i];
            if (pm == MOVE_NONE) break;
            std::cout << ' ' << move_to_uci(pm);
        }
    } else if (fallbackMove != MOVE_NONE) {
        std::cout << ' ' << move_to_uci(fallbackMove);
    }

    std::cout << std::endl;
}

SearchResult SearchEngine::search(const Position& rootPos, const SearchLimits& limits,
                                  bool emitUciInfo) {
    startTime_ = std::chrono::steady_clock::now();
    stop_.store(false, std::memory_order_relaxed);
    maxNodes_  = limits.maxNodes;
    budget_    = compute_time_budget(limits, rootPos.side_to_move(),
                                     moveOverheadMs_, rootPos.fullmove_number());
    tt_.new_search();

    Position pos = rootPos;
    MoveList legalRoot;
    movegen::generate_legal(pos, legalRoot);

    if (!limits.searchMoves.empty()) {
        MoveList filtered;
        for (Move m : legalRoot) {
            if (std::find(limits.searchMoves.begin(), limits.searchMoves.end(), m)
                != limits.searchMoves.end()) {
                filtered.push(m);
            }
        }
        legalRoot = filtered;
    }

    SearchResult result{};
    if (legalRoot.empty()) {
        return result;
    }

    result.bestMove = legalRoot[0];
    const bool onlyOneMove = (legalRoot.size() == 1);
    const int  pvCount     = std::clamp(multiPv_, 1, legalRoot.size());

    const int maxDepth = (limits.maxDepth > 0)
        ? std::min(limits.maxDepth, MAX_PLY - 4)
        : (MAX_PLY - 4);

    WorkerState& main = *mainWorker_;
    main.age_history();
    main.localNodes = 0;
    main.nodes.store(0, std::memory_order_relaxed);
    main.seldepth = 0;
    main.threadId = 0;
    main.aborted  = false;

    activeWorkers_.clear();
    std::vector<ManagedThread> helperThreads;
    const int helperCount = std::max(0, threads_ - 1);
    activeWorkers_.reserve(static_cast<std::size_t>(helperCount));
    helperThreads.reserve(static_cast<std::size_t>(helperCount));

    const std::vector<Move>* filterPtr =
        limits.searchMoves.empty() ? nullptr : &limits.searchMoves;

    for (int t = 1; t <= helperCount; ++t) {
        auto hw = std::make_unique<WorkerState>();
        hw->reset_heuristics();
        hw->threadId = t;
        WorkerState* raw = hw.get();
        activeWorkers_.push_back(std::move(hw));

        helperThreads.push_back(ManagedThread::spawn([this, rootPos, raw, maxDepth, filterPtr, t]() {
            Position hpos = rootPos;
            Value prev = VALUE_ZERO;
            for (int d = 1; d <= maxDepth && !stop_.load(std::memory_order_relaxed); ++d) {
                if (d > 2 && ((d + t) % 2 == 0) && d < maxDepth) continue;
                raw->seldepth = 0;
                raw->aborted  = false;

                Value alpha = -VALUE_INFINITE;
                Value beta  =  VALUE_INFINITE;
                int delta   = 18 + (t % 3) * 6;
                if (d >= 5 && !is_mate_score(prev)) {
                    alpha = std::max(-VALUE_INFINITE, prev - delta);
                    beta  = std::min( VALUE_INFINITE, prev + delta);
                }

                Value s = prev;
                for (;;) {
                    s = negamax(hpos, *raw, d, 0, alpha, beta, true, false, false, filterPtr);
                    if (raw->aborted) break;
                    if (s <= alpha) {
                        beta  = (alpha + beta) / 2;
                        alpha = std::max(-VALUE_INFINITE, s - delta);
                    } else if (s >= beta) {
                        beta = std::min(VALUE_INFINITE, s + delta);
                    } else {
                        break;
                    }
                    delta += delta / 2 + 4;
                    if (delta > 500) {
                        alpha = -VALUE_INFINITE;
                        beta  =  VALUE_INFINITE;
                    }
                }
                raw->nodes.store(raw->localNodes, std::memory_order_relaxed);
                if (raw->aborted) break;
                prev = s;
            }
        }));
    }

    struct RootPvLine {
        Move  move  = MOVE_NONE;
        Value score = -VALUE_INFINITE;
        int   pvLen = 0;
        std::array<Move, MAX_PLY> pv{};
    };

    Value prevScore   = VALUE_ZERO;
    Move  prevBest    = MOVE_NONE;
    int   stableCount = 0;
    int   failLowBump = 0;

    // Lazy MultiPV buffers: zero heap allocations when MultiPV == 1
    std::vector<Value> prevLineScores;
    std::vector<RootPvLine> iterLines;
    std::vector<Move> remainingMoves;
    if (pvCount > 1) {
        prevLineScores.assign(static_cast<std::size_t>(pvCount), VALUE_ZERO);
        iterLines.resize(static_cast<std::size_t>(pvCount));
        remainingMoves.reserve(static_cast<std::size_t>(legalRoot.size()));
    }

    for (int depth = 1; depth <= maxDepth; ++depth) {
        main.seldepth = 0;
        main.aborted  = false;
        main.rootMoveNodes.fill(0ULL);
        const std::uint64_t iterStartNodes = main.localNodes;

        bool  iterCompleted = true;
        Value iterTopScore  = prevScore;
        Move  iterBest      = result.bestMove;
        Move  iterPonder    = MOVE_NONE;

        if (pvCount == 1) {
            Value alpha = -VALUE_INFINITE;
            Value beta  =  VALUE_INFINITE;
            int   delta = 14;

            if (depth >= 5 && !is_mate_score(prevScore)) {
                alpha = std::max(-VALUE_INFINITE, prevScore - delta);
                beta  = std::min( VALUE_INFINITE, prevScore + delta);
            }

            Value score = prevScore;
            bool completed = false;

            for (;;) {
                score = negamax(pos, main, depth, 0, alpha, beta, true, false, false, filterPtr);
                main.nodes.store(main.localNodes, std::memory_order_relaxed);

                if (main.aborted) break;

                if (score <= alpha) {
                    beta  = (alpha + beta) / 2;
                    alpha = std::max(-VALUE_INFINITE, score - delta);
                    failLowBump = std::min(75, failLowBump + 24);
                } else if (score >= beta) {
                    beta = std::min(VALUE_INFINITE, score + delta);
                } else {
                    completed = true;
                    break;
                }

                delta += delta / 2 + 4;
                if (delta > 500) {
                    alpha = -VALUE_INFINITE;
                    beta  =  VALUE_INFINITE;
                }
            }

            if (!completed) {
                iterCompleted = false;
            } else {
                iterTopScore = score;
                iterBest = (main.pvLen[0] > 0 && main.pvTable[0][0] != MOVE_NONE)
                         ? main.pvTable[0][0]
                         : result.bestMove;
                iterPonder = (main.pvLen[0] > 1) ? main.pvTable[0][1] : MOVE_NONE;
            }
        } else {
            remainingMoves.clear();
            for (Move m : legalRoot) {
                remainingMoves.push_back(m);
            }

            int maxLineSeldepth = 0;
            for (int pvIdx = 0; pvIdx < pvCount; ++pvIdx) {
                const auto pvu = static_cast<std::size_t>(pvIdx);
                main.seldepth = 0;
                main.aborted  = false;

                Value alpha = -VALUE_INFINITE;
                Value beta  =  VALUE_INFINITE;
                int   delta = 18;
                const Value linePrev = prevLineScores[pvu];
                if (depth >= 5 && !is_mate_score(linePrev)) {
                    alpha = std::max(-VALUE_INFINITE, linePrev - delta);
                    beta  = std::min( VALUE_INFINITE, linePrev + delta);
                }

                Value score = linePrev;
                bool lineCompleted = false;
                for (;;) {
                    score = negamax(pos, main, depth, 0, alpha, beta, true, false, false, &remainingMoves);
                    main.nodes.store(main.localNodes, std::memory_order_relaxed);

                    if (main.aborted) break;

                    if (score <= alpha) {
                        beta  = (alpha + beta) / 2;
                        alpha = std::max(-VALUE_INFINITE, score - delta);
                        if (pvIdx == 0) failLowBump = std::min(75, failLowBump + 24);
                    } else if (score >= beta) {
                        beta = std::min(VALUE_INFINITE, score + delta);
                    } else {
                        lineCompleted = true;
                        break;
                    }

                    delta += delta / 2 + 4;
                    if (delta > 500) {
                        alpha = -VALUE_INFINITE;
                        beta  =  VALUE_INFINITE;
                    }
                }

                if (!lineCompleted) {
                    iterCompleted = false;
                    break;
                }

                maxLineSeldepth = std::max(maxLineSeldepth, main.seldepth);
                const Move lineMove = (main.pvLen[0] > 0 && main.pvTable[0][0] != MOVE_NONE)
                                    ? main.pvTable[0][0]
                                    : remainingMoves[0];

                iterLines[pvu].move  = lineMove;
                iterLines[pvu].score = score;
                iterLines[pvu].pvLen = main.pvLen[0];
                iterLines[pvu].pv    = main.pvTable[0];

                std::erase(remainingMoves, lineMove);
            }

            if (iterCompleted) {
                main.seldepth = maxLineSeldepth;
                std::stable_sort(iterLines.begin(), iterLines.end(),
                                 [](const RootPvLine& a, const RootPvLine& b) {
                                     return a.score > b.score;
                                 });
                for (int pvIdx = 0; pvIdx < pvCount; ++pvIdx) {
                    prevLineScores[static_cast<std::size_t>(pvIdx)] =
                        iterLines[static_cast<std::size_t>(pvIdx)].score;
                }
                iterTopScore = iterLines[0].score;
                iterBest     = iterLines[0].move;
                iterPonder   = (iterLines[0].pvLen > 1) ? iterLines[0].pv[1] : MOVE_NONE;
            }
        }

        if (!iterCompleted) break;

        int scoreDropBump = 0;
        if (depth >= 4) {
            if (iterBest == prevBest) {
                ++stableCount;
                failLowBump = std::max(0, failLowBump - 8);
            } else {
                stableCount = 0;
                failLowBump = std::min(70, failLowBump + 24);
            }
            const int drop = prevScore - iterTopScore;
            if (drop >= 50)      scoreDropBump = 45;
            else if (drop >= 20) scoreDropBump = 22;
        }

        result.bestMove   = iterBest;
        result.ponderMove = iterPonder;
        result.score      = iterTopScore;
        result.depth      = depth;
        prevBest          = iterBest;
        prevScore         = iterTopScore;

        if (emitUciInfo) {
            if (pvCount == 1) {
                emit_info(main, depth, iterTopScore, BOUND_EXACT, result.bestMove);
            } else {
                for (int pvIdx = 0; pvIdx < pvCount; ++pvIdx) {
                    const RootPvLine& line = iterLines[static_cast<std::size_t>(pvIdx)];
                    emit_info(main, depth, line.score, BOUND_EXACT, line.move,
                              pvIdx + 1, line.pv.data(), line.pvLen);
                }
            }
        }

        const std::int64_t spent = elapsed_ms();
        const std::uint64_t iterNodes = main.localNodes - iterStartNodes;

        if (budget_.timeLimited && !limits.infinite) {
            if (onlyOneMove && !budget_.strictFixed
                && (depth >= 6 || (depth >= 4 && spent >= std::min<std::int64_t>(budget_.softMs / 3, 40)))) {
                break;
            }
            if (budget_.strictFixed) {
                if (spent >= budget_.hardMs) break;
            } else if (depth >= 5) {
                // Proportional best-move node share & PV stability scaling:
                // Save clock on clear/stable moves and extend deeply on contested/unstable roots.
                const std::uint64_t bestNodes =
                    main.rootMoveNodes[static_cast<std::size_t>(result.bestMove & 0x0FFFu)];
                const double bestShare = (iterNodes > 0)
                    ? std::clamp(static_cast<double>(bestNodes) / static_cast<double>(iterNodes), 0.0, 1.0)
                    : 0.5;

                const int nodeScale = static_cast<int>(150.0 - 95.0 * bestShare);
                const int stabScale = (stableCount >= 4) ? -16 : (stableCount >= 2 ? -8 : 12);
                const int pct = std::clamp(nodeScale + stabScale + failLowBump + scoreDropBump,
                                           50, budget_.maxScalePct);

                const std::int64_t dynSoft = std::min(
                    budget_.hardMs,
                    std::max<std::int64_t>(1, (budget_.softMs * pct) / 100));
                if (spent >= dynSoft) break;
            } else if (spent >= budget_.softMs) {
                break;
            }
        }

        if (budget_.timeLimited && !limits.infinite && is_mate_score(iterTopScore) && depth >= 8) {
            const int matePlies = VALUE_MATE - std::abs(iterTopScore);
            if (depth >= matePlies + 2) break;
        }
    }

    stop_.store(true, std::memory_order_relaxed);
    for (auto& th : helperThreads) {
        if (th.joinable()) th.join();
    }

    main.nodes.store(main.localNodes, std::memory_order_relaxed);
    result.nodes     = total_nodes();
    result.elapsedMs = elapsed_ms();
    activeWorkers_.clear();

    if (result.bestMove == MOVE_NONE && !legalRoot.empty()) {
        result.bestMove = legalRoot[0];
    }

    return result;
}

void SearchEngine::run_bench(int depth) {
    static constexpr std::array<const char*, 12> BENCH_FENS = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "r2q1rk1/ppp2ppp/2n1bn2/2bpp3/4P3/2PP1N2/PPB2PPP/RNBQR1K1 w - - 2 9",
        "2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - 0 1",
        "r1bqk2r/pp2bppp/2n1pn2/3p4/2PP4/2N2NP1/PP2PPBP/R1BQK2R w KQkq - 1 7",
        "4k3/pp3p2/2p1p3/3pP3/3P4/2P2P2/PP4PP/4K3 w - - 0 1",
        "8/k7/3p4/p2P1p2/P2P1P2/8/8/K7 w - - 0 1",
        "r1b2rk1/2q1bppp/p2p1n2/np2p3/3PP3/2P2N1P/PPB2PP1/RNBQR1K1 w - - 1 12"
    };

    const int d = std::clamp(depth, 1, 20);
    const std::size_t savedHash = hash_mb();
    const int savedThreads = threads_;
    const int savedMultiPv = multiPv_;

    set_hash_mb(16);
    set_threads(1);
    set_multipv(1);

    std::uint64_t totalNodes = 0;
    const auto t0 = std::chrono::steady_clock::now();

    Position pos;
    SearchLimits lim{};
    lim.maxDepth = d;

    for (std::size_t i = 0; i < BENCH_FENS.size(); ++i) {
        new_game();
        pos.set_fen(BENCH_FENS[i]);
        const SearchResult res = search(pos, lim, false);
        totalNodes += res.nodes;
        std::cout << "Bench [" << std::setw(2) << (i + 1) << "/" << BENCH_FENS.size() << "] "
                  << "best=" << std::left << std::setw(6) << move_to_uci(res.bestMove)
                  << "score=" << std::right << std::setw(6) << res.score
                  << "  nodes=" << std::setw(10) << res.nodes
                  << "  time=" << std::setw(5) << res.elapsedMs << "ms\n";
    }

    const double secs = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - t0).count();
    const auto nps = (secs > 1e-6)
        ? static_cast<std::uint64_t>(static_cast<double>(totalNodes) / secs)
        : totalNodes;

    std::cout << "===========================\n"
              << "Total time (ms) : " << static_cast<std::int64_t>(secs * 1000.0) << "\n"
              << "Nodes searched  : " << totalNodes << "\n"
              << "Nodes/second    : " << nps << std::endl;

    set_multipv(savedMultiPv);
    set_threads(savedThreads);
    set_hash_mb(savedHash);
}

} // namespace muon

#include "search.hpp"
#include "eval.hpp"
#include "movegen.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <thread>

namespace muon {

namespace {

// Move ordering priority tiers (high to low)
inline constexpr int SCORE_TT_MOVE       =  1'000'000;
inline constexpr int SCORE_GOOD_CAPTURE  =    500'000;
inline constexpr int SCORE_KILLER_1      =    300'000;
inline constexpr int SCORE_KILLER_2      =    250'000;
inline constexpr int SCORE_COUNTERMOVE   =    220'000;
inline constexpr int SCORE_BAD_CAPTURE   =   -500'000;
inline constexpr int HISTORY_MAX         =     16'384;

// Precomputed LMR table: LMR_TABLE[depth][moveNumber]
std::array<std::array<int, 64>, 64> LMR_TABLE{};

// Reverse futility, futility, and late-move pruning tables
inline constexpr std::array<int, 7> RFP_MARGIN      = {0,  85, 165, 245, 330, 415, 500};
inline constexpr std::array<int, 4> FUTILITY_MARGIN = {0, 150, 290, 440};
inline constexpr std::array<int, 4> LMP_IMP         = {0,  10,  16,  25};
inline constexpr std::array<int, 4> LMP_NON_IMP     = {0,   7,  11,  17};

// Extract the least valuable attacker bit & piece type for a given side
Bitboard least_valuable_attacker(const Position& pos, Bitboard attackers,
                                 Color side, PieceType& outPt) noexcept {
    for (int pt = PAWN; pt <= KING; ++pt) {
        const Bitboard subset = attackers & pos.pieces(side, static_cast<PieceType>(pt));
        if (subset) {
            outPt = static_cast<PieceType>(pt);
            // Isolate lowest set bit safely for unsigned 64-bit integer
            return subset & (~subset + 1ULL);
        }
    }
    outPt = NO_PIECE_TYPE;
    return 0ULL;
}

// Update single history cell with bounded gravity (smooth asymptotic clamping)
inline void update_history(int& entry, int bonus) noexcept {
    const int clamped = std::clamp(bonus, -HISTORY_MAX, HISTORY_MAX);
    const int absB = clamped < 0 ? -clamped : clamped;
    entry += clamped - (entry * absB) / HISTORY_MAX;
}

inline void update_cont_history(std::int16_t& entry, int bonus) noexcept {
    const int clamped = std::clamp(bonus, -HISTORY_MAX, HISTORY_MAX);
    const int absB = clamped < 0 ? -clamped : clamped;
    const int cur  = static_cast<int>(entry);
    const int next = cur + clamped - (cur * absB) / HISTORY_MAX;
    entry = static_cast<std::int16_t>(std::clamp(next, -HISTORY_MAX, HISTORY_MAX));
}

// Incremental selection sort: pulls highest-scoring move into index `idx`
inline Move pick_move(MoveList& list, std::array<int, MAX_MOVES>& scores, int idx) noexcept {
    int bestIdx = idx;
    int bestScore = scores[static_cast<std::size_t>(idx)];
    const int n = list.size();
    for (int i = idx + 1; i < n; ++i) {
        const int s = scores[static_cast<std::size_t>(i)];
        if (s > bestScore) {
            bestScore = s;
            bestIdx = i;
        }
    }
    if (bestIdx != idx) {
        std::swap(list[idx], list[bestIdx]);
        std::swap(scores[static_cast<std::size_t>(idx)],
                  scores[static_cast<std::size_t>(bestIdx)]);
    }
    return list[idx];
}

// Fast MVV-LVA victim/attacker ordering value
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

} // namespace

// Static Exchange Evaluation (Stockfish-style threshold formulation with X-ray support)
bool see_ge(const Position& pos, Move m, int threshold) noexcept {
    if (is_castle(m)) return threshold <= 0;

    const Square from = move_from(m);
    const Square to   = move_to(m);

    // Value of piece captured immediately on target square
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

    // Even if opponent gets a free recapture, we didn't gain enough
    if (swap < 0) return false;

    // Even if our moved piece is lost for free, we still clear the threshold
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
    int res = 1; // 1 means initial moving side currently clears threshold

    for (;;) {
        const Bitboard sideAtk = attackers & pos.pieces(stm);
        if (!sideAtk) break;

        PieceType pt = NO_PIECE_TYPE;
        const Bitboard lva = least_valuable_attacker(pos, sideAtk, stm, pt);
        if (!lva) break;

        res ^= 1;
        swap = eval::SEE_VALUE[static_cast<std::size_t>(pt)] - swap;

        // If capturing piece is king and opponent still has attackers, opponent wins square
        if (pt == KING) {
            if (attackers & pos.pieces(~stm)) res ^= 1;
            break;
        }

        if (swap < res) break;

        // Clear popped attacker and reveal any hidden X-ray sliding attackers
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
                               int moveOverheadMs) noexcept {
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

        std::int64_t mtg = 30;
        if (limits.movestogo > 0) {
            mtg = std::clamp<std::int64_t>(limits.movestogo + 1, 2, 50);
        } else if (rem < 4000) {
            mtg = 34; // Extra reserve in scramble / low-clock endgames
        }

        const std::int64_t base = avail / mtg + (inc * 3) / 4;

        // Soft budget preserves clock on routine moves while hard cap allows deep defensive saves
        const std::int64_t softCap = std::max<std::int64_t>(1, (avail * 30) / 100);
        const std::int64_t hardCap = std::max<std::int64_t>(1, (avail * 65) / 100);

        tb.softMs      = std::clamp<std::int64_t>((base * 72) / 100, 1, softCap);
        tb.hardMs      = std::clamp<std::int64_t>((base * 26) / 10, tb.softMs, hardCap);
        tb.timeLimited = true;
        tb.strictFixed = false;
    }
    return tb;
}

void SearchEngine::init() noexcept {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;

    for (int d = 1; d < 64; ++d) {
        for (int m = 1; m < 64; ++m) {
            const double r = 0.72 + (std::log(static_cast<double>(d))
                                   * std::log(static_cast<double>(m))) / 2.30;
            LMR_TABLE[static_cast<std::size_t>(d)][static_cast<std::size_t>(m)] =
                std::max(0, static_cast<int>(r));
        }
    }
}

void SearchEngine::WorkerState::reset_heuristics() noexcept {
    for (auto& k : killers) k = {MOVE_NONE, MOVE_NONE};
    for (auto& cm : counterMoves) cm.fill(MOVE_NONE);
    std::memset(history.data(), 0, sizeof(history));
    std::memset(pawnCorrHist.data(), 0, sizeof(pawnCorrHist));
    if (contHistory) {
        std::memset(contHistory.get(), 0, sizeof(ContHistTable));
    }
    historyDirty = false;
    moveStack.fill(MOVE_NONE);
    pieceStack.fill(NO_PIECE);
    evalStack.fill(VALUE_NONE);
    pvLen.fill(0);
    rootMoveNodes.fill(0ULL);
    minNmpPly = 0;
}

void SearchEngine::WorkerState::age_history() noexcept {
    if (historyDirty) {
        for (auto& c : history) {
            for (auto& f : c) {
                for (int& v : f) {
                    v /= 2;
                }
            }
        }
        for (auto& c : pawnCorrHist) {
            for (std::int16_t& v : c) {
                v = static_cast<std::int16_t>((static_cast<int>(v) * 3) / 4);
            }
        }
        if (contHistory) {
            for (auto& sideTbl : *contHistory) {
                for (auto& p1 : sideTbl) {
                    for (auto& s1 : p1) {
                        for (auto& p2 : s1) {
                            for (std::int16_t& v : p2) {
                                v = static_cast<std::int16_t>(v / 2);
                            }
                        }
                    }
                }
            }
        }
    }
    historyDirty = true;
    for (auto& k : killers) k = {MOVE_NONE, MOVE_NONE};
    moveStack.fill(MOVE_NONE);
    pieceStack.fill(NO_PIECE);
    evalStack.fill(VALUE_NONE);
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
    // Poll every 1024 nodes (< 0.5 ms latency at 2 MNPS) for rock-solid stop & bullet clocks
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

    // Terminal draw checks
    if (pos.is_draw(ply)) return VALUE_DRAW;
    if (ply >= MAX_PLY - 1) return eval::evaluate(pos);

    // Quick TT probe (stores depth 0)
    const Key key = pos.key();
    const bool isPv = (beta - alpha > 1);
    const TTProbe ttp = tt_.probe(key, ply);
    Move ttMove = MOVE_NONE;
    if (ttp.hit) {
        ttMove = ttp.move;
        if (!isPv && ttp.score != VALUE_NONE) {
            if (ttp.bound == BOUND_EXACT ||
                (ttp.bound == BOUND_LOWER && ttp.score >= beta) ||
                (ttp.bound == BOUND_UPPER && ttp.score <= alpha)) {
                return ttp.score;
            }
        }
    }

    const bool inCheck = pos.in_check();
    Value bestScore = -VALUE_INFINITE;
    Value rawEval   = VALUE_NONE;

    if (!inCheck) {
        rawEval = (ttp.hit && ttp.staticEval != VALUE_NONE)
                ? ttp.staticEval
                : eval::evaluate(pos);

        // Stand-pat cutoff (refine standPat via TT where admissible, but preserve rawEval for delta pruning!)
        Value standPat = rawEval;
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

    // Generate evasions when in check, captures & key promotions otherwise
    MoveList list;
    if (inCheck) {
        movegen::generate_all(pos, list);
    } else {
        movegen::generate_captures(pos, list);
    }

    // Score tactical moves & check evasions
    const Color us = pos.side_to_move();
    std::array<int, MAX_MOVES> scores{};
    for (int i = 0; i < list.size(); ++i) {
        const Move m = list[i];
        const auto ui = static_cast<std::size_t>(i);
        if (m == ttMove) {
            scores[ui] = SCORE_TT_MOVE;
        } else if (is_tactical(m)) {
            const int ml = mvv_lva(pos, m);
            scores[ui] = (!inCheck || see_ge(pos, m, 0))
                       ? (SCORE_GOOD_CAPTURE + ml)
                       : (SCORE_BAD_CAPTURE  + ml);
        } else {
            scores[ui] = w.history[static_cast<std::size_t>(us)]
                                  [static_cast<std::size_t>(move_from(m))]
                                  [static_cast<std::size_t>(move_to(m))];
        }
    }

    const Value origAlpha   = alpha;
    const bool  lateEndgame = pos.non_pawn_phase() <= 3;
    Move bestMove = MOVE_NONE;
    int  legalCount = 0;

    for (int i = 0; i < list.size(); ++i) {
        const Move m = pick_move(list, scores, i);

        if (!inCheck) {
            // Delta pruning MUST compare against rawEval (never a TT-lowered standPat!)
            if (!is_promotion(m) && !lateEndgame) {
                const int gain = is_en_passant(m)
                    ? eval::SEE_VALUE[PAWN]
                    : eval::SEE_VALUE[static_cast<std::size_t>(type_of(pos.piece_on(move_to(m))))];
                if (rawEval + gain + 220 <= alpha) continue;
            }

            // SEE pruning: discard strictly losing captures & underpromotions
            if (!see_ge(pos, m, 0)) continue;
        }

        const Piece movedPc = pos.piece_on(move_from(m));
        UndoInfo undo;
        if (!pos.make_move(m, undo)) continue;
        ++legalCount;
        tt_.prefetch(pos.key());

        if (ply < MAX_PLY) {
            w.moveStack[static_cast<std::size_t>(ply)]  = m;
            w.pieceStack[static_cast<std::size_t>(ply)] = movedPc;
        }

        const Value score = -qsearch(pos, w, ply + 1, -beta, -alpha);
        pos.unmake_move(m, undo);

        if (w.aborted) return VALUE_ZERO;

        if (score > bestScore) {
            bestScore = score;
            if (score > alpha) {
                alpha = score;
                bestMove = m;
                if (score >= beta) {
                    tt_.store(key, bestMove, bestScore, rawEval, 0, BOUND_LOWER, ply);
                    return bestScore;
                }
            }
        }
    }

    if (inCheck && legalCount == 0) {
        return mated_in(ply);
    }

    const Bound bound = (bestScore > origAlpha) ? BOUND_EXACT : BOUND_UPPER;
    tt_.store(key, bestMove, bestScore, rawEval, 0, bound, ply);
    return bestScore;
}

Value SearchEngine::negamax(Position& pos, WorkerState& w, int depth, int ply,
                            Value alpha, Value beta, bool isPv, bool allowNull,
                            const std::vector<Move>* rootFilter) noexcept {
    const bool isRoot = (ply == 0);
    w.clear_pv(ply);

    if (depth <= 0) {
        return qsearch(pos, w, ply, alpha, beta);
    }

    ++w.localNodes;
    check_limits(w);
    if (w.aborted) return VALUE_ZERO;

    if (ply > w.seldepth) w.seldepth = ply;

    if (!isRoot) {
        // Immediate draw recognition (repetition incl. root cycle, 50-move rule, insufficient material)
        if (pos.is_draw(ply)) return VALUE_DRAW;

        // Hard recursion cap
        if (ply >= MAX_PLY - 1) return eval::evaluate(pos);

        // Mate-distance pruning
        alpha = std::max(alpha, mated_in(ply));
        beta  = std::min(beta,  mate_in(ply + 1));
        if (alpha >= beta) return alpha;
    }

    const bool inCheck = pos.in_check();

    // Check extension (guarded cleanly against exceeding max ply)
    if (inCheck && ply < MAX_PLY - 4) {
        ++depth;
    }

    // Probe transposition table
    const Key key = pos.key();
    const TTProbe ttp = tt_.probe(key, ply);
    const Move ttMove = ttp.hit ? ttp.move : MOVE_NONE;

    if (!isPv && !isRoot && ttp.hit && ttp.depth >= depth && ttp.score != VALUE_NONE) {
        if (ttp.bound == BOUND_EXACT ||
            (ttp.bound == BOUND_LOWER && ttp.score >= beta) ||
            (ttp.bound == BOUND_UPPER && ttp.score <= alpha)) {
            return ttp.score;
        }
    }

    // Compute static evaluation for pruning decisions (unused while in check)
    const Color us = pos.side_to_move();
    Value rawEval    = VALUE_NONE;
    Value staticEval = VALUE_NONE;
    bool  improving  = false;

    const std::size_t corrIdx = static_cast<std::size_t>(pos.pawn_key() & 16383ULL);

    if (!inCheck) {
        rawEval = (ttp.hit && ttp.staticEval != VALUE_NONE)
                ? ttp.staticEval
                : eval::evaluate(pos);
        const int corr = static_cast<int>(w.pawnCorrHist[static_cast<std::size_t>(us)][corrIdx]) / 64;
        staticEval = std::clamp(rawEval + corr,
                                VALUE_MATED_IN_MAX_PLY + 1,
                                VALUE_MATE_IN_MAX_PLY  - 1);

        // Refine staticEval using cached TT bound where admissible
        if (ttp.hit && ttp.score != VALUE_NONE && !is_mate_score(ttp.score)) {
            if ((ttp.bound == BOUND_LOWER && ttp.score > staticEval) ||
                (ttp.bound == BOUND_UPPER && ttp.score < staticEval) ||
                ttp.bound == BOUND_EXACT) {
                staticEval = ttp.score;
            }
        }

        w.evalStack[static_cast<std::size_t>(ply)] = staticEval;
        if (ply >= 2 && w.evalStack[static_cast<std::size_t>(ply - 2)] != VALUE_NONE) {
            improving = staticEval > w.evalStack[static_cast<std::size_t>(ply - 2)];
        } else if (ply >= 4 && w.evalStack[static_cast<std::size_t>(ply - 4)] != VALUE_NONE) {
            improving = staticEval > w.evalStack[static_cast<std::size_t>(ply - 4)];
        }
    } else {
        w.evalStack[static_cast<std::size_t>(ply)] = VALUE_NONE;
    }

    // Pre-move forward pruning (strictly non-PV, non-root, not in check)
    if (!isPv && !isRoot && !inCheck) {
        const bool ttSaysBelowBeta = ttp.hit && ttp.bound == BOUND_UPPER
                                  && ttp.depth >= depth - 3 && ttp.score < beta;

        // 1. Reverse Futility Pruning (Static Null Move Pruning)
        if (depth <= 6 && !is_mate_score(beta) && !ttSaysBelowBeta) {
            const int margin = RFP_MARGIN[static_cast<std::size_t>(depth)] - (improving ? 45 : 0);
            if (staticEval - margin >= beta) {
                return (staticEval + beta) / 2;
            }
        }

        // 2. Null Move Pruning (NMP) with endgame zugzwang & TT fail-low guards
        const int ownNpPhase = pos.non_pawn_phase(us);
        const bool safeMaterialForNmp = (ownNpPhase >= 2)
            || (ownNpPhase == 1 && depth <= 7 && bb::popcount(pos.pieces(us, PAWN)) >= 3);

        if (allowNull && ply >= w.minNmpPly && depth >= 3 && staticEval >= beta &&
            !is_mate_score(beta) && !ttSaysBelowBeta && safeMaterialForNmp) {
            const int R = 3 + depth / 5 + std::min((staticEval - beta) / 200, 3);
            const int nullDepth = std::max(0, depth - R);

            UndoInfo nullUndo;
            pos.make_null_move(nullUndo);
            tt_.prefetch(pos.key());
            w.moveStack[static_cast<std::size_t>(ply)]  = MOVE_NONE;
            w.pieceStack[static_cast<std::size_t>(ply)] = NO_PIECE;

            const Value nullScore = -negamax(pos, w, nullDepth, ply + 1,
                                             -beta, -beta + 1, false, false);
            pos.unmake_null_move(nullUndo);

            if (w.aborted) return VALUE_ZERO;
            if (nullScore >= beta) {
                const Value verified = is_mate_score(nullScore) ? beta : nullScore;
                if (depth < 12 || w.minNmpPly > 0) {
                    return verified;
                }
                // High-depth verification search prevents deep endgame zugzwang blunders
                const int savedMinNmp = w.minNmpPly;
                w.minNmpPly = ply + (nullDepth * 3) / 4;
                const Value v = negamax(pos, w, nullDepth, ply, beta - 1, beta, false, false);
                w.minNmpPly = savedMinNmp;
                if (w.aborted) return VALUE_ZERO;
                if (v >= beta) return verified;
            }
        }
    }

    // Internal Iterative Reduction (when deep node lacks a TT move)
    if (depth >= 4 && ttMove == MOVE_NONE && (isPv || depth >= 6)) {
        --depth;
    }

    // Generate all pseudo-legal moves
    MoveList list;
    movegen::generate_all(pos, list);

    // Filter moves if UCI `searchmoves` was specified at root
    if (isRoot && rootFilter && !rootFilter->empty()) {
        MoveList filtered;
        for (Move m : list) {
            if (std::find(rootFilter->begin(), rootFilter->end(), m) != rootFilter->end()) {
                filtered.push(m);
            }
        }
        list = filtered;
    }

    // Previous ply context for Countermove & L1-hoisted 1-ply Continuation History slice
    const Move  prevMove  = (ply > 0) ? w.moveStack[static_cast<std::size_t>(ply - 1)]  : MOVE_NONE;
    const Piece prevPiece = (ply > 0) ? w.pieceStack[static_cast<std::size_t>(ply - 1)] : NO_PIECE;
    const bool  hasPrev   = (prevMove != MOVE_NONE && prevPiece != NO_PIECE);
    const auto  prevPtIdx = hasPrev ? static_cast<std::size_t>(type_of(prevPiece) - 1) : 0u;
    const auto  prevTo    = hasPrev ? static_cast<std::size_t>(move_to(prevMove)) : 0u;
    const Move  counterMove = hasPrev
        ? w.counterMoves[static_cast<std::size_t>(prevPiece)][prevTo]
        : MOVE_NONE;
    auto* const contSub = hasPrev
        ? &(*w.contHistory)[static_cast<std::size_t>(us)][prevPtIdx][prevTo]
        : nullptr;

    const Bitboard enemyPawnAtk = (us == WHITE)
        ? bb::pawn_attacks_bb<BLACK>(pos.pieces(BLACK, PAWN))
        : bb::pawn_attacks_bb<WHITE>(pos.pieces(WHITE, PAWN));

    const Move killer0 = w.killers[static_cast<std::size_t>(ply)][0];
    const Move killer1 = w.killers[static_cast<std::size_t>(ply)][1];
    std::array<int, MAX_MOVES> scores{};

    for (int i = 0; i < list.size(); ++i) {
        const Move m = list[i];
        const auto ui = static_cast<std::size_t>(i);
        if (m == ttMove) {
            scores[ui] = SCORE_TT_MOVE;
        } else if (is_tactical(m)) {
            const int ml = mvv_lva(pos, m);
            scores[ui] = see_ge(pos, m, 0)
                       ? (SCORE_GOOD_CAPTURE + ml)
                       : (SCORE_BAD_CAPTURE  + ml);
        } else if (m == killer0) {
            scores[ui] = SCORE_KILLER_1;
        } else if (m == killer1) {
            scores[ui] = SCORE_KILLER_2;
        } else if (m == counterMove && counterMove != MOVE_NONE) {
            scores[ui] = SCORE_COUNTERMOVE;
        } else {
            const Square from = move_from(m);
            const Square to   = move_to(m);
            const Piece  pc   = pos.piece_on(from);
            int sc = w.history[static_cast<std::size_t>(us)]
                              [static_cast<std::size_t>(from)]
                              [static_cast<std::size_t>(to)];
            if (contSub != nullptr && pc != NO_PIECE) {
                sc += static_cast<int>(
                    (*contSub)[static_cast<std::size_t>(type_of(pc) - 1)]
                              [static_cast<std::size_t>(to)]);
            }
            // Prioritize evacuating pieces directly attacked by enemy pawns
            if (type_of(pc) != PAWN && (bb::square_bb(from) & enemyPawnAtk)) {
                sc += 6'000;
            }
            scores[ui] = sc;
        }
    }

    const Value origAlpha = alpha;
    Value bestScore = -VALUE_INFINITE;
    Move  bestMove  = MOVE_NONE;
    int   legalMoves = 0;

    std::array<Move, MAX_MOVES>  quietsTried{};
    std::array<Piece, MAX_MOVES> quietPieces{};
    int quietCount = 0;

    const bool canFutility = !isPv && !isRoot && !inCheck && depth <= 3
                          && !is_mate_score(alpha)
                          && (staticEval + FUTILITY_MARGIN[static_cast<std::size_t>(depth)] <= alpha);

    const int lmpLimit = (depth <= 3)
        ? (improving ? LMP_IMP[static_cast<std::size_t>(depth)]
                     : LMP_NON_IMP[static_cast<std::size_t>(depth)])
        : MAX_MOVES;

    for (int i = 0; i < list.size(); ++i) {
        const Move  m          = pick_move(list, scores, i);
        const int   moveScore  = scores[static_cast<std::size_t>(i)];
        const bool  tactical   = is_tactical(m);
        const bool  isKiller   = (m == killer0 || m == killer1);
        const bool  isCounter  = (m == counterMove && counterMove != MOVE_NONE);
        const Square from      = move_from(m);
        const Square to        = move_to(m);
        const Piece  movedPc   = pos.piece_on(from);

        const bool escapesPawnThreat = !tactical && movedPc != NO_PIECE
                                    && type_of(movedPc) != PAWN
                                    && ((bb::square_bb(from) & enemyPawnAtk) != 0ULL);

        int quietHist = 0;
        if (!tactical && movedPc != NO_PIECE) {
            quietHist = w.history[static_cast<std::size_t>(us)]
                                 [static_cast<std::size_t>(from)]
                                 [static_cast<std::size_t>(to)];
            if (contSub != nullptr) {
                quietHist += static_cast<int>(
                    (*contSub)[static_cast<std::size_t>(type_of(movedPc) - 1)]
                              [static_cast<std::size_t>(to)]);
            }
        }

        const bool givesCheck = pos.gives_check(m);

        // Pre-make forward pruning (never prunes checks, killers, countermoves, or pawn-threat escapes!)
        if (!isRoot && !isPv && !inCheck && !givesCheck && legalMoves >= 1
            && bestScore > VALUE_MATED_IN_MAX_PLY
            && !isKiller && !isCounter && !escapesPawnThreat) {
            if (!tactical && depth <= 3 && quietCount >= lmpLimit && quietHist < 4096) {
                continue;
            }
            if (canFutility && !tactical) {
                continue;
            }
            if (!is_promotion(m) && depth <= 3) {
                if (tactical && moveScore < 0 && !see_ge(pos, m, -95 * depth)) {
                    continue;
                }
                if (!tactical && quietCount >= 3 && quietHist < 2048 && !see_ge(pos, m, -70 * depth)) {
                    continue;
                }
            }
        }

        UndoInfo undo;
        if (!pos.make_move(m, undo)) continue;

#ifdef MUON_DEBUG
        assert(givesCheck == pos.in_check());
#endif
        ++legalMoves;

        tt_.prefetch(pos.key());

        w.moveStack[static_cast<std::size_t>(ply)]  = m;
        w.pieceStack[static_cast<std::size_t>(ply)] = movedPc;

        const std::uint64_t nodesBefore = w.localNodes;
        const int newDepth = depth - 1;
        Value score = VALUE_ZERO;

        if (legalMoves == 1) {
            score = -negamax(pos, w, newDepth, ply + 1, -beta, -alpha, isPv, true);
        } else {
            // Defensive-aware Late Move Reductions (LMR)
            int reduction = 0;
            if (depth >= 3 && legalMoves > (isPv ? 3 : 2) && !inCheck && !givesCheck) {
                if (!tactical) {
                    const int dIdx = std::min(depth, 63);
                    const int mIdx = std::min(legalMoves, 63);
                    reduction = LMR_TABLE[static_cast<std::size_t>(dIdx)]
                                         [static_cast<std::size_t>(mIdx)];
                    if (isPv)              --reduction;
                    if (isKiller || isCounter) --reduction;
                    if (escapesPawnThreat) --reduction;
                    if (!isPv && !improving && quietHist <= 0) ++reduction;

                    reduction -= std::clamp(quietHist / 8192, -2, 2);
                    reduction = std::clamp(reduction, 0, newDepth - 1);
                } else if (!isPv && !is_promotion(m) && moveScore < 0 && legalMoves >= 4) {
                    // Mild reduction on SEE < 0 desperate captures
                    reduction = std::min(1, newDepth - 1);
                }
            }

            // Reduced zero-window PVS probe
            score = -negamax(pos, w, newDepth - reduction, ply + 1,
                             -alpha - 1, -alpha, false, true);

            // Re-search at full depth zero-window if reduced move beat alpha
            if (score > alpha && reduction > 0 && !w.aborted) {
                score = -negamax(pos, w, newDepth, ply + 1,
                                 -alpha - 1, -alpha, false, true);
            }

            // Full-window PVS re-search on PV node if null-window probe beat alpha
            if (score > alpha && score < beta && isPv && !w.aborted) {
                score = -negamax(pos, w, newDepth, ply + 1, -beta, -alpha, true, true);
            }
        }

        pos.unmake_move(m, undo);

        if (isRoot && w.threadId == 0) {
            w.rootMoveNodes[static_cast<std::size_t>(m & 0x0FFFu)] += (w.localNodes - nodesBefore);
        }

        if (w.aborted) return VALUE_ZERO;

        if (score > bestScore) {
            bestScore = score;
            if (score > alpha) {
                alpha = score;
                bestMove = m;
                if (isPv) w.update_pv(ply, m);

                if (score >= beta) {
                    if (!tactical) {
                        // Update killers & countermove
                        if (m != w.killers[static_cast<std::size_t>(ply)][0]) {
                            w.killers[static_cast<std::size_t>(ply)][1] =
                                w.killers[static_cast<std::size_t>(ply)][0];
                            w.killers[static_cast<std::size_t>(ply)][0] = m;
                        }
                        if (hasPrev) {
                            w.counterMoves[static_cast<std::size_t>(prevPiece)][prevTo] = m;
                        }

                        // Update main & continuation history (+ bonus / - malus on tried quiets)
                        const int bonus = std::min(depth * depth * 16, 1600);
                        update_history(
                            w.history[static_cast<std::size_t>(us)]
                                     [static_cast<std::size_t>(from)]
                                     [static_cast<std::size_t>(to)],
                            bonus);
                        if (contSub != nullptr && movedPc != NO_PIECE) {
                            update_cont_history(
                                (*contSub)[static_cast<std::size_t>(type_of(movedPc) - 1)]
                                          [static_cast<std::size_t>(to)],
                                bonus);
                        }

                        for (int q = 0; q < quietCount; ++q) {
                            const Move  fm  = quietsTried[static_cast<std::size_t>(q)];
                            const Piece fpc = quietPieces[static_cast<std::size_t>(q)];
                            update_history(
                                w.history[static_cast<std::size_t>(us)]
                                         [static_cast<std::size_t>(move_from(fm))]
                                         [static_cast<std::size_t>(move_to(fm))],
                                -bonus);
                            if (contSub != nullptr && fpc != NO_PIECE) {
                                update_cont_history(
                                    (*contSub)[static_cast<std::size_t>(type_of(fpc) - 1)]
                                              [static_cast<std::size_t>(move_to(fm))],
                                    -bonus);
                            }
                        }
                    }
                    break;
                }
            }
        }

        if (!tactical && quietCount < MAX_MOVES) {
            const auto qi = static_cast<std::size_t>(quietCount++);
            quietsTried[qi] = m;
            quietPieces[qi] = movedPc;
        }
    }

    // Terminal: no legal moves -> checkmate or stalemate
    if (legalMoves == 0) {
        return inCheck ? mated_in(ply) : VALUE_DRAW;
    }

    const Bound bound = (bestScore >= beta)     ? BOUND_LOWER
                      : (bestScore > origAlpha) ? BOUND_EXACT
                                                : BOUND_UPPER;

    // Update Pawn Correction History when non-tactical search refines static eval
    if (!inCheck && !is_mate_score(bestScore) &&
        (bestMove == MOVE_NONE || !is_tactical(bestMove)) &&
        (bound == BOUND_EXACT ||
         (bound == BOUND_LOWER && bestScore > staticEval) ||
         (bound == BOUND_UPPER && bestScore < staticEval))) {
        const int errWeight = std::min(depth, 10);
        const int scaledErr = std::clamp((bestScore - rawEval) * errWeight * 2, -2048, 2048);
        std::int16_t& cell = w.pawnCorrHist[static_cast<std::size_t>(us)][corrIdx];
        const int cur  = static_cast<int>(cell);
        const int next = cur + scaledErr - (cur * std::abs(scaledErr)) / 8192;
        cell = static_cast<std::int16_t>(std::clamp(next, -8192, 8192));
    }

    tt_.store(key, bestMove, bestScore, rawEval, depth, bound, ply);
    return bestScore;
}

void SearchEngine::emit_info(const WorkerState& w, int depth, Value score,
                             Bound bound, Move fallbackMove) const {
    const std::int64_t ms = elapsed_ms();
    const std::uint64_t nodes = total_nodes();
    const std::uint64_t nps = (ms > 0)
        ? (nodes * 1000ULL) / static_cast<std::uint64_t>(ms)
        : nodes * 1000ULL;

    std::cout << "info depth " << depth
              << " seldepth " << std::max(depth, w.seldepth);

    if (is_mate_score(score)) {
        const int plies = (score > 0) ? (VALUE_MATE - score) : -(VALUE_MATE + score);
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

    if (w.pvLen[0] > 0) {
        for (int i = 0; i < w.pvLen[0]; ++i) {
            const Move pm = w.pvTable[0][static_cast<std::size_t>(i)];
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
    budget_    = compute_time_budget(limits, rootPos.side_to_move(), moveOverheadMs_);
    tt_.new_search();

    // Pre-enumerate legal root moves so we guarantee a legal move even on 0ms timeout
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

    const int maxDepth = (limits.maxDepth > 0)
        ? std::min(limits.maxDepth, MAX_PLY - 4)
        : (MAX_PLY - 4);

    // Prepare main worker (keep aged history from previous turns)
    WorkerState& main = *mainWorker_;
    main.age_history();
    main.localNodes = 0;
    main.nodes.store(0, std::memory_order_relaxed);
    main.seldepth = 0;
    main.threadId = 0;
    main.aborted  = false;

    // Launch Lazy SMP helper threads when Threads > 1
    activeWorkers_.clear();
    std::vector<std::thread> helperThreads;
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

        helperThreads.emplace_back([this, rootPos, raw, maxDepth, filterPtr, t]() {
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
                    s = negamax(hpos, *raw, d, 0, alpha, beta, true, false, filterPtr);
                    if (raw->aborted) break;
                    if (s <= alpha) {
                        beta  = (alpha + beta) / 2;
                        alpha = std::max(-VALUE_INFINITE, s - delta);
                    } else if (s >= beta) {
                        beta  = std::min(VALUE_INFINITE, s + delta);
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
        });
    }

    // Iterative Deepening + Aspiration Windows + Node-Effort Time Scaling on main thread
    Value prevScore   = VALUE_ZERO;
    Move  prevBest    = MOVE_NONE;
    int   stableCount = 0;
    int   failLowBump = 0;

    for (int depth = 1; depth <= maxDepth; ++depth) {
        main.seldepth = 0;
        main.aborted  = false;

        Value alpha = -VALUE_INFINITE;
        Value beta  =  VALUE_INFINITE;
        int   delta = 16;

        if (depth >= 5 && !is_mate_score(prevScore)) {
            alpha = std::max(-VALUE_INFINITE, prevScore - delta);
            beta  = std::min( VALUE_INFINITE, prevScore + delta);
        }

        Value score = prevScore;
        bool completed = false;

        for (;;) {
            score = negamax(pos, main, depth, 0, alpha, beta, true, false, filterPtr);
            main.nodes.store(main.localNodes, std::memory_order_relaxed);

            if (main.aborted) break;

            if (score <= alpha) {
                beta  = (alpha + beta) / 2;
                alpha = std::max(-VALUE_INFINITE, score - delta);
                failLowBump = std::min(60, failLowBump + 18);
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

        if (!completed) break;

        const Move iterBest = (main.pvLen[0] > 0 && main.pvTable[0][0] != MOVE_NONE)
                            ? main.pvTable[0][0]
                            : result.bestMove;
        const Move iterPonder = (main.pvLen[0] > 1) ? main.pvTable[0][1] : MOVE_NONE;

        int scoreDropBump = 0;
        if (depth >= 4) {
            if (iterBest == prevBest) {
                ++stableCount;
                failLowBump = std::max(0, failLowBump - 6);
            } else {
                stableCount = 0;
                failLowBump = std::min(60, failLowBump + 20);
            }
            const int drop = prevScore - score;
            if (drop >= 60)      scoreDropBump = 45;
            else if (drop >= 25) scoreDropBump = 25;
        }

        result.bestMove   = iterBest;
        result.ponderMove = iterPonder;
        result.score      = score;
        result.depth      = depth;
        prevBest          = iterBest;
        prevScore         = score;

        if (emitUciInfo) {
            emit_info(main, depth, score, BOUND_EXACT, result.bestMove);
        }

        // Dynamic soft time decision combining root node-effort share, stability & score drop
        const std::int64_t spent = elapsed_ms();
        if (budget_.timeLimited && !limits.infinite) {
            if (onlyOneMove && !budget_.strictFixed && depth >= 6) {
                break; // Forced single legal move: bank clock for hard defensive turns
            }
            if (budget_.strictFixed) {
                if (spent >= budget_.hardMs) break;
            } else if (depth >= 5) {
                const std::uint64_t bestNodes =
                    main.rootMoveNodes[static_cast<std::size_t>(result.bestMove & 0x0FFFu)];
                const double bestShare = (main.localNodes > 0)
                    ? (static_cast<double>(bestNodes) / static_cast<double>(main.localNodes))
                    : 0.5;
                // Ranges from ~55% when 95% of nodes confirm bestMove to ~135% when contested
                const int nodeScale = static_cast<int>(145.0 - 95.0 * bestShare);
                const int stabScale = (stableCount >= 4) ? -16 : (stableCount >= 2 ? -8 : 8);
                const int pct = std::clamp(nodeScale + stabScale + failLowBump + scoreDropBump,
                                           55, 210);

                const std::int64_t dynSoft = std::min(
                    budget_.hardMs,
                    std::max<std::int64_t>(1, (budget_.softMs * pct) / 100));
                if (spent >= dynSoft) break;
            } else if (spent >= budget_.softMs) {
                break;
            }
        }

        if (budget_.timeLimited && !limits.infinite && is_mate_score(score) && depth >= 8) {
            const int matePlies = VALUE_MATE - std::abs(score);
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

    set_hash_mb(16);
    set_threads(1);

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

    set_threads(savedThreads);
    set_hash_mb(savedHash);
}

} // namespace muon

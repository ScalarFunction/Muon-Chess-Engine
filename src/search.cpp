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
inline constexpr int SCORE_BAD_CAPTURE   =   -500'000;
inline constexpr int HISTORY_MAX         =     16'384;

// Precomputed LMR table: LMR_TABLE[depth][moveNumber]
std::array<std::array<int, 64>, 64> LMR_TABLE{};

// Reverse futility & futility pruning margins by remaining depth
inline constexpr std::array<int, 7> RFP_MARGIN      = {0, 80, 155, 230, 310, 395, 480};
inline constexpr std::array<int, 4> FUTILITY_MARGIN = {0, 130, 250, 390};

// Extract the least valuable attacker bit & piece type for a given side
Bitboard least_valuable_attacker(const Position& pos, Bitboard attackers,
                                 Color side, PieceType& outPt) noexcept {
    for (int pt = PAWN; pt <= KING; ++pt) {
        const Bitboard subset = attackers & pos.pieces(side, static_cast<PieceType>(pt));
        if (subset) {
            outPt = static_cast<PieceType>(pt);
            // Isolate lowest set bit: x & -x written safely for unsigned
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
        // Only time-limit if explicit clock/movetime also accompanied these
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
        // Protect aggressively against flag losses in bullet/blitz (e.g. 10+0.1s, 60+0.6s)
        const std::int64_t safeOverhead = (rem > overhead + 10) ? overhead : std::max<std::int64_t>(0, rem - 5);
        const std::int64_t avail = std::max<std::int64_t>(1, rem - safeOverhead);

        std::int64_t mtg = 28;
        if (limits.movestogo > 0) {
            mtg = std::clamp<std::int64_t>(limits.movestogo + 1, 2, 50);
        } else if (rem < 5000) {
            mtg = 32; // Slightly extra safety reserve in sudden-death/hyper-bullet
        }

        const std::int64_t base = avail / mtg + (inc * 3) / 4;

        // Caps ensure we never burn a fatal fraction of remaining clock on one move
        const std::int64_t softCap = std::max<std::int64_t>(1, (avail * 35) / 100);
        const std::int64_t hardCap = std::max<std::int64_t>(1, (avail * 68) / 100);

        tb.softMs      = std::clamp<std::int64_t>((base * 82) / 100, 1, softCap);
        tb.hardMs      = std::clamp<std::int64_t>((base * 24) / 10, tb.softMs, hardCap);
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
            const double r = 0.75 + (std::log(static_cast<double>(d))
                                   * std::log(static_cast<double>(m))) / 2.25;
            LMR_TABLE[static_cast<std::size_t>(d)][static_cast<std::size_t>(m)] =
                std::max(0, static_cast<int>(r));
        }
    }
}

void SearchEngine::WorkerState::reset_heuristics() noexcept {
    for (auto& k : killers) k = {MOVE_NONE, MOVE_NONE};
    std::memset(history.data(), 0, sizeof(history));
    evalStack.fill(VALUE_NONE);
    pvLen.fill(0);
}

void SearchEngine::WorkerState::age_history() noexcept {
    for (auto& c : history) {
        for (auto& f : c) {
            for (int& v : f) {
                v /= 2;
            }
        }
    }
    for (auto& k : killers) k = {MOVE_NONE, MOVE_NONE};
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
    // Check atomics/clock only every 2048 nodes to keep NPS impact near zero
    if ((w.localNodes & 2047ULL) != 0ULL) return;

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

        // Stand-pat cutoff
        Value standPat = rawEval;
        if (ttp.hit && ttp.score != VALUE_NONE) {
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

    // Score tactical moves by TT + MVV-LVA
    std::array<int, MAX_MOVES> scores{};
    for (int i = 0; i < list.size(); ++i) {
        const Move m = list[i];
        const auto ui = static_cast<std::size_t>(i);
        if (m == ttMove) {
            scores[ui] = SCORE_TT_MOVE;
        } else if (is_tactical(m)) {
            scores[ui] = SCORE_GOOD_CAPTURE + mvv_lva(pos, m);
        } else {
            scores[ui] = w.history[static_cast<std::size_t>(pos.side_to_move())]
                                  [static_cast<std::size_t>(move_from(m))]
                                  [static_cast<std::size_t>(move_to(m))];
        }
    }

    const Value origAlpha = alpha;
    const bool lateEndgame = pos.non_pawn_phase() <= 3;
    Move bestMove = MOVE_NONE;
    int legalCount = 0;

    for (int i = 0; i < list.size(); ++i) {
        const Move m = pick_move(list, scores, i);

        if (!inCheck) {
            // Delta pruning: skip hopelessly small captures (guard endgames/promotions)
            if (!is_promotion(m) && !lateEndgame) {
                const int gain = is_en_passant(m)
                    ? eval::SEE_VALUE[PAWN]
                    : eval::SEE_VALUE[static_cast<std::size_t>(type_of(pos.piece_on(move_to(m))))];
                if (bestScore + gain + 200 <= alpha) continue;
            }

            // SEE pruning: discard strictly losing captures & underpromotions
            if (!see_ge(pos, m, 0)) continue;
        }

        UndoInfo undo;
        if (!pos.make_move(m, undo)) continue;
        ++legalCount;
        tt_.prefetch(pos.key());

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
        // Immediate draw recognition (repetition, 50-move rule, insufficient material)
        if (pos.is_draw(ply)) return VALUE_DRAW;

        // Hard recursion cap
        if (ply >= MAX_PLY - 1) return eval::evaluate(pos);

        // Mate-distance pruning: tighten bounds if a shorter mate already exists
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
    Move ttMove = ttp.hit ? ttp.move : MOVE_NONE;

    if (!isPv && !isRoot && ttp.hit && ttp.depth >= depth && ttp.score != VALUE_NONE) {
        if (ttp.bound == BOUND_EXACT ||
            (ttp.bound == BOUND_LOWER && ttp.score >= beta) ||
            (ttp.bound == BOUND_UPPER && ttp.score <= alpha)) {
            return ttp.score;
        }
    }

    // Compute static evaluation for pruning decisions (unused while in check)
    Value rawEval    = VALUE_NONE;
    Value staticEval = VALUE_NONE;
    bool  improving  = false;

    if (!inCheck) {
        rawEval = (ttp.hit && ttp.staticEval != VALUE_NONE)
                ? ttp.staticEval
                : eval::evaluate(pos);
        staticEval = rawEval;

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
        }
    } else {
        w.evalStack[static_cast<std::size_t>(ply)] = VALUE_NONE;
    }

    // Pre-move forward pruning (strictly non-PV, non-root, not in check)
    if (!isPv && !isRoot && !inCheck) {
        // 1. Reverse Futility Pruning (Static Null Move Pruning)
        if (depth <= 6 && !is_mate_score(beta)) {
            const int margin = RFP_MARGIN[static_cast<std::size_t>(depth)] - (improving ? 55 : 0);
            if (staticEval - margin >= beta) {
                return staticEval;
            }
        }

        // 2. Null Move Pruning (NMP) with zugzwang protection
        if (allowNull && depth >= 3 && staticEval >= beta &&
            !is_mate_score(beta) && pos.has_non_pawn_material(pos.side_to_move())) {
            const int R = 3 + depth / 6 + std::min((staticEval - beta) / 200, 3);
            const int nullDepth = std::max(0, depth - R);

            UndoInfo nullUndo;
            pos.make_null_move(nullUndo);
            tt_.prefetch(pos.key());
            const Value nullScore = -negamax(pos, w, nullDepth, ply + 1,
                                             -beta, -beta + 1, false, false);
            pos.unmake_null_move(nullUndo);

            if (w.aborted) return VALUE_ZERO;
            if (nullScore >= beta) {
                // Clamp false mate scores synthesized through null move
                return is_mate_score(nullScore) ? beta : nullScore;
            }
        }
    }

    // Internal Iterative Reduction (when deep PV node lacks a TT move)
    if (isPv && depth >= 4 && ttMove == MOVE_NONE) {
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

    // Score moves: TT -> good captures (MVV-LVA / SEE>=0) -> killers -> history quiets -> losing captures
    const Color us = pos.side_to_move();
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
                       : (SCORE_BAD_CAPTURE + ml);
        } else if (m == killer0) {
            scores[ui] = SCORE_KILLER_1;
        } else if (m == killer1) {
            scores[ui] = SCORE_KILLER_2;
        } else {
            scores[ui] = w.history[static_cast<std::size_t>(us)]
                                  [static_cast<std::size_t>(move_from(m))]
                                  [static_cast<std::size_t>(move_to(m))];
        }
    }

    const Value origAlpha = alpha;
    Value bestScore = -VALUE_INFINITE;
    Move  bestMove  = MOVE_NONE;
    int   legalMoves = 0;

    // Remember quiet moves tried before a beta cutoff so we can apply history malus
    std::array<Move, MAX_MOVES> quietsTried{};
    int quietCount = 0;

    const bool canFutility = !isPv && !isRoot && !inCheck && depth <= 3
                          && !is_mate_score(alpha)
                          && (staticEval + FUTILITY_MARGIN[static_cast<std::size_t>(depth)] <= alpha);

    for (int i = 0; i < list.size(); ++i) {
        const Move m = pick_move(list, scores, i);
        const bool tactical = is_tactical(m);
        const bool isKiller = (m == killer0 || m == killer1);

        // Late Move Pruning (light) & Futility Pruning for late quiet moves
        if (!isRoot && !isPv && !inCheck && !tactical && !isKiller &&
            legalMoves >= 1 && bestScore > VALUE_MATED_IN_MAX_PLY) {
            if (depth <= 3 && quietCount >= (5 + depth * depth) / (improving ? 1 : 2) + 2) {
                continue;
            }
        }

        UndoInfo undo;
        if (!pos.make_move(m, undo)) continue;

        const bool givesCheck = pos.in_check();
        ++legalMoves;

        // Futility pruning on quiet non-checking moves (skip after first legal move)
        if (canFutility && !tactical && !givesCheck && legalMoves > 1 &&
            bestScore > VALUE_MATED_IN_MAX_PLY) {
            pos.unmake_move(m, undo);
            continue;
        }

        tt_.prefetch(pos.key());

        const int newDepth = depth - 1;
        Value score = VALUE_ZERO;

        if (legalMoves == 1) {
            // Principal variation (first move searched with full window)
            score = -negamax(pos, w, newDepth, ply + 1, -beta, -alpha, isPv, true);
        } else {
            // Late Move Reductions (LMR) on late quiet non-checking moves
            int reduction = 0;
            if (depth >= 3 && legalMoves >= 3 && !tactical && !inCheck && !givesCheck) {
                const int dIdx = std::min(depth, 63);
                const int mIdx = std::min(legalMoves, 63);
                reduction = LMR_TABLE[static_cast<std::size_t>(dIdx)]
                                     [static_cast<std::size_t>(mIdx)];
                if (isPv)      --reduction;
                if (isKiller)  --reduction;
                if (!improving) ++reduction;

                const int histVal = w.history[static_cast<std::size_t>(us)]
                                             [static_cast<std::size_t>(move_from(m))]
                                             [static_cast<std::size_t>(move_to(m))];
                reduction -= histVal / 6144;
                reduction = std::clamp(reduction, 0, newDepth - 1);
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

        if (w.aborted) return VALUE_ZERO;

        if (score > bestScore) {
            bestScore = score;
            if (score > alpha) {
                alpha = score;
                bestMove = m;
                if (isPv) w.update_pv(ply, m);

                if (score >= beta) {
                    // Record killer & update history heuristic (+ malus on previously failed quiets)
                    if (!tactical) {
                        if (m != w.killers[static_cast<std::size_t>(ply)][0]) {
                            w.killers[static_cast<std::size_t>(ply)][1] =
                                w.killers[static_cast<std::size_t>(ply)][0];
                            w.killers[static_cast<std::size_t>(ply)][0] = m;
                        }
                        const int bonus = std::min(depth * depth * 16, 1600);
                        update_history(
                            w.history[static_cast<std::size_t>(us)]
                                     [static_cast<std::size_t>(move_from(m))]
                                     [static_cast<std::size_t>(move_to(m))],
                            bonus);
                        for (int q = 0; q < quietCount; ++q) {
                            const Move fm = quietsTried[static_cast<std::size_t>(q)];
                            update_history(
                                w.history[static_cast<std::size_t>(us)]
                                         [static_cast<std::size_t>(move_from(fm))]
                                         [static_cast<std::size_t>(move_to(fm))],
                                -bonus);
                        }
                    }
                    break;
                }
            }
        }

        if (!tactical && quietCount < MAX_MOVES) {
            quietsTried[static_cast<std::size_t>(quietCount++)] = m;
        }
    }

    // Terminal: no legal moves -> checkmate or stalemate
    if (legalMoves == 0) {
        return inCheck ? mated_in(ply) : VALUE_DRAW;
    }

    // Save result into transposition table (never skip root storage)
    const Bound bound = (bestScore >= beta)      ? BOUND_LOWER
                      : (bestScore > origAlpha)  ? BOUND_EXACT
                                                 : BOUND_UPPER;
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

    // Immediate safe fallback (first legal move)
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
                // Depth diversification spreads helpers smoothly across parallel subtrees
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

    // Iterative Deepening + Aspiration Windows on main thread
    Value prevScore   = VALUE_ZERO;
    Move  prevBest    = MOVE_NONE;
    int   stableCount = 0;
    int   failSoftMod = 100; // Dynamic soft time percentage multiplier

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

            // Depth 1 never leaves without a valid score unless hard-stopped manually
            if (main.aborted) break;

            if (score <= alpha) {
                // Aspiration fail-low: widen downward and give time manager a mild boost
                beta  = (alpha + beta) / 2;
                alpha = std::max(-VALUE_INFINITE, score - delta);
                failSoftMod = std::min(155, failSoftMod + 18);
            } else if (score >= beta) {
                // Aspiration fail-high: widen upward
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

        // Commit completed iteration result
        const Move iterBest = (main.pvLen[0] > 0 && main.pvTable[0][0] != MOVE_NONE)
                            ? main.pvTable[0][0]
                            : result.bestMove;
        const Move iterPonder = (main.pvLen[0] > 1) ? main.pvTable[0][1] : MOVE_NONE;

        if (depth >= 4) {
            if (iterBest == prevBest) {
                ++stableCount;
            } else {
                stableCount = 0;
                failSoftMod = std::min(145, std::max(failSoftMod, 125));
            }
            if (prevScore - score >= 35) {
                failSoftMod = std::min(160, failSoftMod + 20);
            }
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

        // Dynamic soft time decision before starting next (more expensive) depth
        const std::int64_t spent = elapsed_ms();
        if (budget_.timeLimited && !limits.infinite) {
            if (onlyOneMove && !budget_.strictFixed && depth >= 6) {
                break; // Forced single legal move: preserve clock for blitz/bullet
            }
            if (budget_.strictFixed) {
                if (spent >= budget_.hardMs) break;
            } else {
                int factor = failSoftMod;
                if (stableCount >= 4) factor = std::min(factor, 72);
                else if (stableCount >= 2) factor = std::min(factor, 88);

                const std::int64_t dynSoft = std::min(
                    budget_.hardMs,
                    std::max<std::int64_t>(1, (budget_.softMs * factor) / 100));
                if (spent >= dynSoft) break;
            }
        }

        // In normal timed mode, exit early once a clean forced mate is proven deep enough
        if (budget_.timeLimited && !limits.infinite && is_mate_score(score) && depth >= 8) {
            const int matePlies = VALUE_MATE - std::abs(score);
            if (depth >= matePlies + 2) break;
        }
    }

    // Stop and clean up any Lazy SMP helper threads safely before returning
    stop_.store(true, std::memory_order_relaxed);
    for (auto& th : helperThreads) {
        if (th.joinable()) th.join();
    }

    main.nodes.store(main.localNodes, std::memory_order_relaxed);
    result.nodes     = total_nodes();
    result.elapsedMs = elapsed_ms();
    activeWorkers_.clear();

    // Safety guarantee: never output illegal/empty bestmove if one exists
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

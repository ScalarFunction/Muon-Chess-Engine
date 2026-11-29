#include "eval.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>

namespace muon::eval {

namespace {

// Optional NNUE hook state (empty by default -> classical tapered eval active)
std::unique_ptr<NnueAdapter> g_nnue;
std::string                  g_evalFile;

// Tapered material values (PeSTO / Texel-tuned scale: MG / EG in centipawns)
constexpr std::array<int, PIECE_TYPE_NB> MG_VALUE = {0,  82, 337, 365, 477, 1025, 0};
constexpr std::array<int, PIECE_TYPE_NB> EG_VALUE = {0,  94, 281, 297, 512,  936, 0};

// Game phase increments per piece (sum at startpos = 4*1 + 4*1 + 4*2 + 2*4 = 24)
constexpr std::array<int, PIECE_TYPE_NB> PHASE_INC = {0, 0, 1, 1, 2, 4, 0};

// Classic PeSTO piece-square tables indexed from White's top-down board view:
//   index  0.. 7 = rank 8 (a8..h8)
//   index 56..63 = rank 1 (a1..h1)
using Pst = std::array<int, 64>;

constexpr Pst MG_PAWN = {
      0,   0,   0,   0,   0,   0,  0,   0,
     98, 134,  61,  95,  68, 126, 34, -11,
     -6,   7,  26,  31,  65,  56, 25, -20,
    -14,  13,   6,  21,  23,  12, 17, -23,
    -27,  -2,  -5,  12,  17,   6, 10, -25,
    -26,  -4,  -4, -10,   3,   3, 33, -12,
    -35,  -1, -20, -23, -15,  24, 38, -22,
      0,   0,   0,   0,   0,   0,  0,   0
};

constexpr Pst EG_PAWN = {
      0,   0,   0,   0,   0,   0,   0,   0,
    178, 173, 158, 134, 147, 132, 165, 187,
     94, 100,  85,  67,  56,  53,  82,  84,
     32,  24,  13,   5,  -2,   4,  17,  17,
     13,   9,  -3,  -7,  -7,  -8,   3,  -1,
      4,   7,  -6,   1,   0,  -5,  -1,  -8,
     13,   8,   8,  10,  13,   0,   2,  -7,
      0,   0,   0,   0,   0,   0,   0,   0
};

constexpr Pst MG_KNIGHT = {
    -167, -89, -34, -49,  61, -97, -15, -107,
     -73, -41,  72,  36,  23,  62,   7,  -17,
     -47,  60,  37,  65,  84, 129,  73,   44,
      -9,  17,  19,  53,  37,  69,  18,   22,
     -13,   4,  16,  13,  28,  19,  21,   -8,
     -23,  -9,  12,  10,  19,  17,  25,  -16,
     -29, -53, -12,  -3,  -1,  18, -14,  -19,
    -105, -21, -58, -33, -17, -28, -19,  -23
};

constexpr Pst EG_KNIGHT = {
    -58, -38, -13, -28, -31, -27, -63, -99,
    -25,  -8, -25,  -2,  -9, -25, -24, -52,
    -24, -20,  10,   9,  -1,  -9, -19, -41,
    -17,   3,  22,  22,  22,  11,   8, -18,
    -18,  -6,  16,  25,  16,  17,   4, -18,
    -23,  -3,  -1,  15,  10,  -3, -20, -22,
    -42, -20, -10,  -5,  -2, -20, -23, -44,
    -29, -51, -23, -15, -22, -18, -50, -64
};

constexpr Pst MG_BISHOP = {
    -29,   4, -82, -37, -25, -42,   7,  -8,
    -26,  16, -18, -13,  30,  59,  18, -47,
    -16,  37,  43,  40,  35,  50,  37,  -2,
     -4,   5,  19,  50,  37,  37,   7,  -2,
     -6,  13,  13,  26,  34,  12,  10,   4,
      0,  15,  15,  15,  14,  27,  18,  10,
      4,  15,  16,   0,   7,  21,  33,   1,
    -33,  -3, -14, -21, -13, -12, -39, -21
};

constexpr Pst EG_BISHOP = {
    -14, -21, -11,  -8, -7,  -9, -17, -24,
     -8,  -4,   7, -12, -3, -13,  -4, -14,
      2,  -8,   0,  -1, -2,   6,   0,   4,
     -3,   9,  12,   9, 14,  10,   3,   2,
     -6,   3,  13,  19,  7,  10,  -3,  -9,
    -12,  -3,   8,  10, 13,   3,  -7, -15,
    -14, -18,  -7,  -1,  4,  -9, -15, -27,
    -23,  -9, -23,  -5, -9, -16,  -5, -17
};

constexpr Pst MG_ROOK = {
     32,  42,  32,  51, 63,  9,  31,  43,
     27,  32,  58,  62, 80, 67,  26,  44,
     -5,  19,  26,  36, 17, 45,  61,  16,
    -24, -11,   7,  26, 24, 35,  -8, -20,
    -36, -26, -12,  -1,  9, -7,   6, -23,
    -45, -25, -16, -17,  3,  0,  -5, -33,
    -44, -16, -20,  -9, -1, 11,  -6, -71,
    -19, -13,   1,  17, 16,  7, -37, -26
};

constexpr Pst EG_ROOK = {
    13, 10, 18, 15, 12,  12,   8,   5,
    11, 13, 13, 11, -3,   3,   8,   3,
     7,  7,  7,  5,  4,  -3,  -5,  -3,
     4,  3, 13,  1,  2,   1,  -1,   2,
     3,  5,  8,  4, -5,  -6,  -8, -11,
    -4,  0, -5, -1, -7, -12,  -8, -16,
    -6, -6,  0,  2, -9,  -9, -11,  -3,
    -9,  2,  3, -1, -5, -13,   4, -20
};

constexpr Pst MG_QUEEN = {
    -28,   0,  29,  12,  59,  44,  43,  45,
    -24, -39,  -5,   1, -16,  57,  28,  54,
    -13, -17,   7,   8,  29,  56,  47,  57,
    -27, -27, -16, -16,  -1,  17,  -2,   1,
     -9, -26,  -9, -10,  -2,  -4,   3,  -3,
    -14,   2, -11,  -2,  -5,   2,  14,   5,
    -35,  -8,  11,   2,   8,  15,  -3,   1,
     -1, -18,  -9,  10, -15, -25, -31, -50
};

constexpr Pst EG_QUEEN = {
     -9,  22,  22,  27,  27,  19,  10,  20,
    -17,  20,  32,  41,  58,  25,  30,   0,
    -20,   6,   9,  49,  47,  35,  19,   9,
      3,  22,  24,  45,  57,  40,  57,  36,
    -18,  28,  19,  47,  31,  34,  39,  23,
    -16, -27,  15,   6,   9,  17,  10,   5,
    -22, -23, -30, -16, -16, -23, -36, -32,
    -33, -28, -22, -43,  -5, -32, -20, -41
};

constexpr Pst MG_KING = {
    -65,  23,  16, -15, -56, -34,   2,  13,
     29,  -1, -20,  -7,  -8,  -4, -38, -29,
     -9,  24,   2, -16, -20,   6,  22, -22,
    -17, -20, -12, -27, -30, -25, -14, -36,
    -49,  -1, -27, -39, -46, -44, -33, -51,
    -14, -14, -22, -46, -44, -30, -15, -27,
      1,   7,  -8, -64, -43, -16,   9,   8,
    -15,  36,  12, -54,   8, -28,  24,  14
};

constexpr Pst EG_KING = {
    -74, -35, -18, -18, -11,  15,   4, -17,
    -12,  17,  14,  17,  17,  38,  23,  11,
     10,  17,  23,  15,  20,  45,  44,  13,
     -8,  22,  24,  27,  26,  33,  26,   3,
    -18,  -4,  21,  24,  27,  23,   9, -11,
    -19,  -3,  11,  21,  23,  16,   7,  -9,
    -27, -11,   4,  13,  14,   4,  -5, -17,
    -53, -34, -21, -11, -28, -14, -24, -43
};

constexpr std::array<const Pst*, PIECE_TYPE_NB> MG_PST = {
    nullptr, &MG_PAWN, &MG_KNIGHT, &MG_BISHOP, &MG_ROOK, &MG_QUEEN, &MG_KING
};

constexpr std::array<const Pst*, PIECE_TYPE_NB> EG_PST = {
    nullptr, &EG_PAWN, &EG_KNIGHT, &EG_BISHOP, &EG_ROOK, &EG_QUEEN, &EG_KING
};

// Positional feature parameters (calibrated cleanly on top of PeSTO PSTs)
constexpr Score BISHOP_PAIR_BONUS  { 30,  48};
constexpr Score ISOLATED_PAWN      {-12, -16};
constexpr Score ISOLATED_OPEN      { -8,  -4};
constexpr Score DOUBLED_PAWN       {-10, -20};
constexpr Score CONNECTED_PAWN     {  6,   8};
constexpr Score ROOK_OPEN_FILE     { 22,  10};
constexpr Score ROOK_SEMI_OPEN     { 11,   5};
constexpr Score ROOK_ON_SEVENTH    { 18,  22};
constexpr Score TEMPO_BONUS        { 14,   8};

// Passed pawn bonuses by relative rank (0..7)
constexpr std::array<Score, 8> PASSED_PAWN = {{
    {0, 0}, {5, 10}, {10, 18}, {18, 34}, {34, 62}, {62, 106}, {104, 166}, {0, 0}
}};
constexpr Score PASSED_PROTECTED   {10, 18};
constexpr Score PASSED_FREE_PATH   { 4, 14};

// Centered mobility weights: bonus = (safeCount - center) * weight
constexpr std::array<int, PIECE_TYPE_NB> MOB_CENTER = {0, 0, 4, 6, 7, 13, 0};
constexpr std::array<Score, PIECE_TYPE_NB> MOB_WEIGHT = {{
    {0, 0}, {0, 0},
    {4, 4},   // Knight
    {4, 4},   // Bishop
    {2, 4},   // Rook
    {1, 2},   // Queen
    {0, 0}
}};

// King safety attacker units into opponent king ring (by piece type)
constexpr std::array<int, PIECE_TYPE_NB> KING_ATK_WEIGHT = {0, 0, 2, 2, 3, 5, 0};
constexpr int SHIELD_RANK2_BONUS  = 11; // Unmoved pawn directly in front of castled king
constexpr int SHIELD_RANK3_BONUS  =  6; // Pawn pushed one square in front
constexpr int SHIELD_OPEN_PENALTY = 16; // Completely open file next to/on king
constexpr int SHIELD_SEMI_PENALTY =  8; // Enemy-pawn-only semi-open file near king

// Compute white/black pawn structure (passed, isolated, doubled, connected)
template<Color Us>
Score eval_pawns(const Position& pos) noexcept {
    constexpr Color Them = ~Us;
    const Bitboard ownPawns   = pos.pieces(Us, PAWN);
    const Bitboard enemyPawns = pos.pieces(Them, PAWN);
    const Bitboard occ        = pos.occupied();
    const Bitboard defended   = bb::pawn_attacks_bb<Us>(ownPawns);
    const Bitboard phalanx    = bb::shift_east(ownPawns) | bb::shift_west(ownPawns);

    Score s{};
    Bitboard bb = ownPawns;
    while (bb) {
        const Square sq = bb::pop_lsb(bb);
        const Bitboard bit = bb::square_bb(sq);
        const int rRank = relative_rank(Us, sq);
        const Bitboard fileMask = bb::file_bb(sq);
        const Bitboard adjMask  = bb::adjacent_files_bb(sq);

        // Doubled pawn (another friendly pawn directly ahead on same file)
        if (bb::forward_file(Us, sq) & ownPawns) {
            s += DOUBLED_PAWN;
        }

        // Isolated pawn (no friendly pawns on adjacent files)
        const bool isolated = (ownPawns & adjMask) == 0ULL;
        if (isolated) {
            s += ISOLATED_PAWN;
            if ((enemyPawns & fileMask) == 0ULL) {
                s += ISOLATED_OPEN;
            }
        } else if (bit & (defended | phalanx)) {
            // Defended or side-by-side connected pawn
            s += CONNECTED_PAWN;
        }

        // Passed pawn (no enemy pawn on same or adjacent file strictly ahead, and leading pawn)
        if ((bb::passed_mask(Us, sq) & enemyPawns) == 0ULL &&
            (bb::forward_file(Us, sq) & ownPawns) == 0ULL) {
            s += PASSED_PAWN[static_cast<std::size_t>(rRank)];
            if (bit & defended) s += PASSED_PROTECTED;
            const Square stopSq = static_cast<Square>(static_cast<int>(sq) + pawn_push(Us));
            if (is_ok(stopSq) && !(occ & bb::square_bb(stopSq))) {
                s += PASSED_FREE_PATH;
            }
        }
    }
    return s;
}

// Compute king pawn shield penalty/bonus (middlegame only)
template<Color Us>
int eval_king_shield(const Position& pos) noexcept {
    constexpr Color Them = ~Us;
    const Square ksq = pos.king_square(Us);
    const int kf = std::clamp(file_of(ksq), 1, 6);
    const int kr = relative_rank(Us, ksq);

    // Only apply castle-style pawn shield when king sits on first two ranks
    if (kr > 1) return 0;

    const Bitboard ownPawns   = pos.pieces(Us, PAWN);
    const Bitboard enemyPawns = pos.pieces(Them, PAWN);
    const Bitboard r2 = bb::RANK_BB[static_cast<std::size_t>(Us == WHITE ? 1 : 6)];
    const Bitboard r3 = bb::RANK_BB[static_cast<std::size_t>(Us == WHITE ? 2 : 5)];

    int shield = 0;
    for (int f = kf - 1; f <= kf + 1; ++f) {
        const Bitboard fm = bb::FILE_BB[static_cast<std::size_t>(f)];
        const Bitboard ownOnFile = ownPawns & fm;
        if (ownOnFile & r2) {
            shield += SHIELD_RANK2_BONUS;
        } else if (ownOnFile & r3) {
            shield += SHIELD_RANK3_BONUS;
        } else if (ownOnFile == 0ULL) {
            shield -= (enemyPawns & fm) ? SHIELD_SEMI_PENALTY : SHIELD_OPEN_PENALTY;
        }
    }
    return shield;
}

// Shared template evaluator allowing zero overhead for evaluate() and rich detail for trace()
template<bool DoTrace>
EvalTrace eval_core(const Position& pos) noexcept {
    EvalTrace tr{};

    const Bitboard occ = pos.occupied();
    const Bitboard wPawnAtk = bb::pawn_attacks_bb<WHITE>(pos.pieces(WHITE, PAWN));
    const Bitboard bPawnAtk = bb::pawn_attacks_bb<BLACK>(pos.pieces(BLACK, PAWN));
    const Bitboard wKingZone = bb::king_ring(pos.king_square(WHITE));
    const Bitboard bKingZone = bb::king_ring(pos.king_square(BLACK));

    int phase = 0;
    int wAtkCount = 0, wAtkWeight = 0; // White pieces attacking Black king
    int bAtkCount = 0, bAtkWeight = 0; // Black pieces attacking White king

    auto score_side = [&](Color c) noexcept {
        const int sign = (c == WHITE) ? 1 : -1;
        const Bitboard ownPieces   = pos.pieces(c);
        const Bitboard enemyPawns  = pos.pieces(~c, PAWN);
        const Bitboard ownPawns    = pos.pieces(c, PAWN);
        const Bitboard enemyPawnA  = (c == WHITE) ? bPawnAtk : wPawnAtk;
        const Bitboard enemyKZone  = (c == WHITE) ? bKingZone : wKingZone;
        const Bitboard mobilityOk  = ~(ownPieces | enemyPawnA);
        const Bitboard seventhRank = (c == WHITE) ? bb::RANK_7 : bb::RANK_2;
        int& atkCount  = (c == WHITE) ? wAtkCount  : bAtkCount;
        int& atkWeight = (c == WHITE) ? wAtkWeight : bAtkWeight;

        Score mat{}, pst{}, mob{}, rookBonus{};

        for (int ptIdx = PAWN; ptIdx <= KING; ++ptIdx) {
            const auto pt = static_cast<PieceType>(ptIdx);
            const auto pu = static_cast<std::size_t>(ptIdx);
            Bitboard b = pos.pieces(c, pt);
            if (!b) continue;

            const int cnt = bb::popcount(b);
            phase += cnt * PHASE_INC[pu];
            mat.mg += cnt * MG_VALUE[pu];
            mat.eg += cnt * EG_VALUE[pu];

            // Bishop pair bonus
            if (pt == BISHOP && cnt >= 2) {
                tr.bishopPair += BISHOP_PAIR_BONUS * sign;
            }

            const Pst& mgTbl = *MG_PST[pu];
            const Pst& egTbl = *EG_PST[pu];

            while (b) {
                const Square sq = bb::pop_lsb(b);
                // Convert square to top-down PST index for this color (a8=0, h1=63 for White)
                const auto pstIdx = static_cast<std::size_t>(
                    c == WHITE ? flip_rank(sq) : sq);
                pst.mg += mgTbl[pstIdx];
                pst.eg += egTbl[pstIdx];

                if (pt >= KNIGHT && pt <= QUEEN) {
                    const Bitboard atk = bb::attacks_bb(pt, sq, occ);
                    const int safe = bb::popcount(atk & mobilityOk);
                    mob += MOB_WEIGHT[pu] * (safe - MOB_CENTER[pu]);

                    const Bitboard kzHits = atk & enemyKZone;
                    if (kzHits) {
                        ++atkCount;
                        atkWeight += KING_ATK_WEIGHT[pu] * bb::popcount(kzHits);
                    }

                    if (pt == ROOK) {
                        const Bitboard fm = bb::file_bb(sq);
                        if ((ownPawns & fm) == 0ULL) {
                            rookBonus += ((enemyPawns & fm) == 0ULL)
                                       ? ROOK_OPEN_FILE
                                       : ROOK_SEMI_OPEN;
                        }
                        if (bb::square_bb(sq) & seventhRank) {
                            rookBonus += ROOK_ON_SEVENTH;
                        }
                    }
                }
            }
        }

        tr.material += mat * sign;
        tr.pst      += pst * sign;
        tr.mobility += mob * sign;
        tr.rooks    += rookBonus * sign;
    };

    score_side(WHITE);
    score_side(BLACK);

    // Pawn structure
    tr.pawns = eval_pawns<WHITE>(pos) - eval_pawns<BLACK>(pos);

    // King safety (MG-only: scales out smoothly into endgame)
    int wSafety = 0;
    int bSafety = 0;
    if (pos.pieces(BLACK, QUEEN) || bb::popcount(pos.pieces(BLACK, ROOK, BISHOP)) >= 2) {
        wSafety += eval_king_shield<WHITE>(pos);
        if (bAtkCount >= 2 || (bAtkCount >= 1 && pos.pieces(BLACK, QUEEN))) {
            const int danger = std::min(bAtkWeight * (bAtkCount + 1), 60);
            wSafety -= (danger * danger) / 28;
        }
    }
    if (pos.pieces(WHITE, QUEEN) || bb::popcount(pos.pieces(WHITE, ROOK, BISHOP)) >= 2) {
        bSafety += eval_king_shield<BLACK>(pos);
        if (wAtkCount >= 2 || (wAtkCount >= 1 && pos.pieces(WHITE, QUEEN))) {
            const int danger = std::min(wAtkWeight * (wAtkCount + 1), 60);
            bSafety -= (danger * danger) / 28;
        }
    }
    tr.kingSafety = Score{wSafety - bSafety, 0};

    // Tempo bonus for side to move
    tr.tempo = (pos.side_to_move() == WHITE) ? TEMPO_BONUS : -TEMPO_BONUS;

    // Combine and taper cleanly between MG and EG
    const Score total = tr.material + tr.pst + tr.pawns + tr.bishopPair
                      + tr.mobility + tr.rooks + tr.kingSafety + tr.tempo;

    const int mgPhase = std::min(phase, MAX_PHASE);
    const int egPhase = MAX_PHASE - mgPhase;
    const Value blended = (total.mg * mgPhase + total.eg * egPhase) / MAX_PHASE;

    tr.phase      = mgPhase;
    tr.totalWhite = blended;
    tr.totalStm   = (pos.side_to_move() == WHITE) ? blended : -blended;

    (void)DoTrace;
    return tr;
}

} // namespace

bool load_eval_file(std::string_view path, std::string& statusOut) {
    if (path.empty() || path == "<empty>") {
        unload_eval_file();
        statusOut = "info string EvalFile cleared; using built-in classical tapered eval";
        return true;
    }

    // Verify file exists and is readable; Phase-2 NNUE header/weights plug in here
    std::string owned(path);
    std::ifstream ifs(owned, std::ios::binary);
    if (!ifs.is_open()) {
        statusOut = "info string EvalFile '" + owned + "' not found; falling back to built-in classical eval";
        return false;
    }

    if (g_nnue && g_nnue->load(owned)) {
        g_evalFile = owned;
        statusOut = "info string Loaded NNUE EvalFile: " + owned;
        return true;
    }

    statusOut = "info string NNUE backend hook reserved for Phase 2; continuing with built-in classical eval";
    return false;
}

void unload_eval_file() noexcept {
    g_nnue.reset();
    g_evalFile.clear();
}

bool using_nnue() noexcept {
    return g_nnue != nullptr;
}

const std::string& eval_file_path() noexcept {
    return g_evalFile;
}

Value evaluate(const Position& pos) noexcept {
    if (g_nnue) {
        return g_nnue->evaluate(pos);
    }
    return eval_core<false>(pos).totalStm;
}

EvalTrace trace(const Position& pos) noexcept {
    return eval_core<true>(pos);
}

std::string format_trace(const Position& pos) {
    const EvalTrace t = trace(pos);
    std::ostringstream os;

    auto row = [&](const char* label, Score s) {
        const int tapered = (s.mg * t.phase + s.eg * (MAX_PHASE - t.phase)) / MAX_PHASE;
        os << "  " << std::left << std::setw(16) << label
           << std::right << std::setw(7) << s.mg
           << std::setw(8) << s.eg
           << std::setw(9) << tapered << '\n';
    };

    os << "Muon Evaluation Trace (White perspective, centipawns)\n";
    os << "  Backend: " << (using_nnue() ? eval_file_path() : "Classical Tapered (PeSTO/Texel)")
       << "  |  Phase: " << t.phase << "/" << MAX_PHASE << "\n";
    os << "  Term                 MG      EG   Tapered\n";
    os << "  -----------------------------------------\n";
    row("Material",     t.material);
    row("PST (PeSTO)",  t.pst);
    row("Pawn Struct",  t.pawns);
    row("Bishop Pair",  t.bishopPair);
    row("Mobility",     t.mobility);
    row("Rook Files",   t.rooks);
    row("King Safety",  t.kingSafety);
    row("Tempo",        t.tempo);
    os << "  -----------------------------------------\n";
    os << "  Total (White): " << std::showpos << t.totalWhite << " cp"
       << "  |  Side-to-move: " << t.totalStm << " cp" << std::noshowpos << '\n';
    return os.str();
}

} // namespace muon::eval

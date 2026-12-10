#include "eval.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <sstream>
#include <vector>

namespace muon::eval {

namespace {

// Tapered material values (PeSTO / Texel-tuned scale: MG / EG in centipawns)
constexpr std::array<int, PIECE_TYPE_NB> MG_VALUE = {0,  82, 337, 365, 477, 1025, 0};
constexpr std::array<int, PIECE_TYPE_NB> EG_VALUE = {0,  94, 286, 304, 514,  942, 0};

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

// Build compile-time pre-summed White-perspective Material + PST table
constexpr std::array<std::array<Score, SQUARE_NB>, PIECE_NB> make_psqt_table() noexcept {
    std::array<std::array<Score, SQUARE_NB>, PIECE_NB> tbl{};
    for (int c = 0; c < COLOR_NB; ++c) {
        const int sign = (c == WHITE) ? 1 : -1;
        for (int pt = PAWN; pt <= KING; ++pt) {
            const auto pc = static_cast<std::size_t>(
                make_piece(static_cast<Color>(c), static_cast<PieceType>(pt)));
            const auto pu = static_cast<std::size_t>(pt);
            const Pst& mgTbl = *MG_PST[pu];
            const Pst& egTbl = *EG_PST[pu];
            for (int sq = 0; sq < SQUARE_NB; ++sq) {
                const auto pstIdx = static_cast<std::size_t>(
                    c == WHITE ? flip_rank(static_cast<Square>(sq)) : static_cast<Square>(sq));
                tbl[pc][static_cast<std::size_t>(sq)] = Score{
                    sign * (MG_VALUE[pu] + mgTbl[pstIdx]),
                    sign * (EG_VALUE[pu] + egTbl[pstIdx])
                };
            }
        }
    }
    return tbl;
}

// Positional & structural weights
constexpr Score BISHOP_PAIR_BONUS     { 32,  52};
constexpr Score BISHOP_SAME_COLOR_PAWN{ -2,  -3};
constexpr Score BISHOP_RAMMED_PAWN    { -3,  -4};
constexpr Score ISOLATED_PAWN         {-12, -17};
constexpr Score ISOLATED_SEMI_OPEN    { -7,  -5};
constexpr Score DOUBLED_PAWN          {-11, -21};
constexpr Score BACKWARD_PAWN         {-10, -13};
constexpr Score BACKWARD_SEMI_OPEN    { -6,  -4};
constexpr Score KNIGHT_OUTPOST_DEF    { 24,  16};
constexpr Score KNIGHT_OUTPOST_UNDEF  {  9,   5};
constexpr Score BISHOP_OUTPOST_DEF    { 16,  10};
constexpr Score ROOK_OPEN_FILE        { 24,  11};
constexpr Score ROOK_SEMI_OPEN        { 12,   6};
constexpr Score ROOK_CONNECTED        {  7,   5};
constexpr Score ROOK_ON_SEVENTH       { 27,  44};
constexpr Score ROOK_SEVENTH_FENCED   { 16,  30};
constexpr Score TEMPO_BONUS           { 14,   8};
constexpr Score PINNED_PIECE_BONUS    { 12,   8};

// Connected / phalanx pawn bonus by relative rank (0..7)
constexpr std::array<Score, 8> CONNECTED_PAWN = {{
    {0, 0}, {4, 5}, {6, 7}, {9, 11}, {15, 20}, {26, 36}, {40, 56}, {0, 0}
}};

// Extra bonus for side-by-side pawn phalanx on advanced ranks
constexpr std::array<Score, 8> PHALANX_EXTRA = {{
    {0, 0}, {0, 0}, {1, 2}, {2, 3}, {3, 5}, {5, 8}, {6, 11}, {0, 0}
}};

// Candidate passer bonus by relative rank (0..7)
constexpr std::array<Score, 8> CANDIDATE_PASSER = {{
    {0, 0}, {1, 2}, {2, 4}, {4, 7}, {7, 13}, {12, 22}, {0, 0}, {0, 0}
}};

// Static passed-pawn base bonus by relative rank (0..7)
constexpr std::array<Score, 8> PASSED_PAWN = {{
    {0, 0}, {6, 12}, {11, 20}, {20, 38}, {38, 68}, {68, 116}, {112, 180}, {0, 0}
}};
constexpr Score PASSED_PROTECTED      {12,  20};

// Dynamic passed-pawn adjustments
constexpr Score PASSED_FREE_STOP      { 6,  16};
constexpr Score PASSED_SAFE_STOP      { 6,  14};
constexpr Score PASSED_CLEAR_PATH     { 4,  12};
constexpr Score PASSED_BLOCKADED      {-8, -22};
constexpr Score ROOK_BEHIND_OWN_PASS  {10,  20};
constexpr Score ROOK_BEHIND_OPP_PASS  {-8, -16};

// Piece threat bonuses
constexpr Score THREAT_PAWN_ON_MINOR  {28,  22};
constexpr Score THREAT_PAWN_ON_MAJOR  {42,  32};
constexpr Score THREAT_PAWN_PUSH      {12,   8};
constexpr Score THREAT_MINOR_ON_MAJOR {24,  18};
constexpr Score THREAT_ROOK_ON_QUEEN  {28,  20};
constexpr Score THREAT_HANGING_MINOR  {16,  14};
constexpr Score THREAT_HANGING_MAJOR  {36,  28};

// Concave non-linear mobility tables
constexpr std::array<Score, 9> KNIGHT_MOB = {{
    {-30, -28}, {-16, -15}, {-8, -8}, {-3, -3}, {0, 0},
    {  4,   4}, {  8,   8}, {11, 11}, {14, 13}
}};

constexpr std::array<Score, 14> BISHOP_MOB = {{
    {-34, -32}, {-22, -20}, {-14, -14}, {-9, -9}, {-5, -5}, {-2, -2}, {0, 0},
    {  4,   4}, {  8,   8}, { 12,  12}, {15, 15}, {18, 18}, {20, 20}, {22, 22}
}};

constexpr std::array<Score, 15> ROOK_MOB = {{
    {-20, -32}, {-13, -24}, {-9, -18}, {-6, -13}, {-4, -9}, {-2, -5}, {-1, -2}, {0, 0},
    {  2,   4}, {  4,   8}, { 6,  11}, { 8,  14}, { 9, 17}, {10, 19}, {11, 21}
}};

constexpr std::array<Score, 28> QUEEN_MOB = {{
    {-22, -30}, {-16, -24}, {-13, -20}, {-10, -17}, {-8, -14}, {-7, -12}, {-6, -10},
    { -5,  -8}, { -4,  -6}, { -3,  -5}, { -2,  -4}, {-1,  -3}, {-1,  -1}, { 0,   0},
    {  1,   2}, {  2,   4}, {  3,   6}, {  4,   8}, { 5,   9}, { 6,  11}, { 7,  12},
    {  7,  14}, {  8,  15}, {  9,  16}, { 9,  17}, {10,  18}, {10,  19}, {11,  20}
}};

// King safety attacker weights per king-ring hit
constexpr std::array<int, PIECE_TYPE_NB> KING_ATK_WEIGHT = {0, 0, 2, 2, 3, 5, 0};

// Manhattan distance from board center (d4/e4/d5/e5 = 0, corners a1/h8 = 6)
constexpr int center_distance(Square s) noexcept {
    const int f = file_of(s);
    const int r = rank_of(s);
    const int df = (f < 4) ? (3 - f) : (f - 4);
    const int dr = (r < 4) ? (3 - r) : (r - 4);
    return df + dr;
}

// =============================================================================
// Exact 24 KiB Retrograde KPK Endgame Bitbase (196,608 states packed in 3072 u64s)
// =============================================================================
inline constexpr std::size_t KPK_STATES = std::size_t{2} * std::size_t{24} * std::size_t{64} * std::size_t{64};
std::array<std::uint64_t, KPK_STATES / 64> g_kpkWinBits{};
bool g_kpkReady = false;

constexpr std::size_t kpk_index(int us, int pIdx, Square wk, Square bk) noexcept {
    return (((static_cast<std::size_t>(us) * std::size_t{24} + static_cast<std::size_t>(pIdx))
             * std::size_t{64} + static_cast<std::size_t>(wk))
            * std::size_t{64}) + static_cast<std::size_t>(bk);
}

constexpr Square kpk_pawn_square(int pIdx) noexcept {
    return make_square(pIdx & 3, (pIdx >> 2) + 1);
}

void build_kpk_bitbase() noexcept {
    enum : std::uint8_t { KPK_UNKNOWN = 0, KPK_DRAW = 1, KPK_WIN = 2, KPK_INVALID = 3 };
    std::vector<std::uint8_t> state(KPK_STATES, KPK_UNKNOWN);

    // 1. Seed invalid, immediate promotion wins, and immediate capture/stalemate draws
    for (int us = 0; us < 2; ++us) {
        for (int pIdx = 0; pIdx < 24; ++pIdx) {
            const Square psq = kpk_pawn_square(pIdx);
            const Bitboard pAtk = bb::pawn_attacks(WHITE, psq);

            for (int wki = 0; wki < 64; ++wki) {
                const Square wk = static_cast<Square>(wki);
                if (wk == psq) {
                    for (int bki = 0; bki < 64; ++bki) {
                        state[kpk_index(us, pIdx, wk, static_cast<Square>(bki))] = KPK_INVALID;
                    }
                    continue;
                }
                for (int bki = 0; bki < 64; ++bki) {
                    const Square bk = static_cast<Square>(bki);
                    const std::size_t idx = kpk_index(us, pIdx, wk, bk);

                    if (bk == psq || chebyshev_distance(wk, bk) <= 1) {
                        state[idx] = KPK_INVALID;
                        continue;
                    }
                    if (us == WHITE && (pAtk & bb::square_bb(bk)) != 0ULL) {
                        state[idx] = KPK_INVALID;
                        continue;
                    }

                    if (us == BLACK) {
                        // Black has a move capturing the undefended pawn -> immediate draw
                        const Bitboard bkMoves = bb::king_attacks(bk)
                                               & ~bb::king_attacks(wk)
                                               & ~pAtk;
                        if (bkMoves == 0ULL) {
                            state[idx] = KPK_DRAW; // Stalemate
                        } else if (bkMoves & bb::square_bb(psq)) {
                            state[idx] = KPK_DRAW; // Pawn captured
                        }
                    } else if (rank_of(psq) == 6) {
                        const Square promo = static_cast<Square>(static_cast<int>(psq) + 8);
                        if (promo != wk && promo != bk) {
                            // Promoting to Queen wins whenever bk cannot safely capture on promo
                            if (chebyshev_distance(bk, promo) > 1 || chebyshev_distance(wk, promo) <= 1) {
                                state[idx] = KPK_WIN;
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. Retrograde fixed-point propagation
    bool changed = true;
    while (changed) {
        changed = false;
        for (int us = 0; us < 2; ++us) {
            for (int pIdx = 0; pIdx < 24; ++pIdx) {
                const Square psq = kpk_pawn_square(pIdx);
                const Bitboard pAtk = bb::pawn_attacks(WHITE, psq);
                const int pRank = rank_of(psq);

                for (int wki = 0; wki < 64; ++wki) {
                    const Square wk = static_cast<Square>(wki);
                    if (wk == psq) continue;

                    for (int bki = 0; bki < 64; ++bki) {
                        const Square bk = static_cast<Square>(bki);
                        const std::size_t idx = kpk_index(us, pIdx, wk, bk);
                        if (state[idx] != KPK_UNKNOWN) continue;

                        if (us == WHITE) {
                            bool allDraw = true;
                            bool won     = false;

                            // White king moves
                            Bitboard wkMoves = bb::king_attacks(wk)
                                             & ~bb::king_attacks(bk)
                                             & ~bb::square_bb(psq);
                            while (wkMoves) {
                                const Square nwk = bb::pop_lsb(wkMoves);
                                const std::uint8_t child = state[kpk_index(BLACK, pIdx, nwk, bk)];
                                if (child == KPK_WIN) {
                                    won = true;
                                    break;
                                }
                                if (child != KPK_DRAW) allDraw = false;
                            }

                            // Pawn push(es)
                            if (!won && pRank < 6) {
                                const Square push1 = static_cast<Square>(static_cast<int>(psq) + 8);
                                if (push1 != wk && push1 != bk) {
                                    const std::uint8_t c1 = state[kpk_index(BLACK, pIdx + 4, wk, bk)];
                                    if (c1 == KPK_WIN) {
                                        won = true;
                                    } else if (c1 != KPK_DRAW) {
                                        allDraw = false;
                                    }
                                    if (!won && pRank == 1) {
                                        const Square push2 = static_cast<Square>(static_cast<int>(psq) + 16);
                                        if (push2 != wk && push2 != bk) {
                                            const std::uint8_t c2 = state[kpk_index(BLACK, pIdx + 8, wk, bk)];
                                            if (c2 == KPK_WIN) {
                                                won = true;
                                            } else if (c2 != KPK_DRAW) {
                                                allDraw = false;
                                            }
                                        }
                                    }
                                }
                            } else if (!won && pRank == 6) {
                                // Promotion already checked for safe Queen; if unsafe, push1 is still a legal move to Draw
                                const Square promo = static_cast<Square>(static_cast<int>(psq) + 8);
                                if (promo != wk && promo != bk) {
                                    // Unsafe promo loses the Queen -> draw
                                }
                            }

                            if (won) {
                                state[idx] = KPK_WIN;
                                changed = true;
                            } else if (allDraw) {
                                state[idx] = KPK_DRAW;
                                changed = true;
                            }
                        } else {
                            bool allWin = true;
                            bool drawn  = false;
                            Bitboard bkMoves = bb::king_attacks(bk)
                                             & ~bb::king_attacks(wk)
                                             & ~pAtk;
                            while (bkMoves) {
                                const Square nbk = bb::pop_lsb(bkMoves);
                                const std::uint8_t child = (nbk == psq)
                                    ? static_cast<std::uint8_t>(KPK_DRAW)
                                    : state[kpk_index(WHITE, pIdx, wk, nbk)];
                                if (child == KPK_DRAW) {
                                    drawn = true;
                                    break;
                                }
                                if (child != KPK_WIN) allWin = false;
                            }

                            if (drawn) {
                                state[idx] = KPK_DRAW;
                                changed = true;
                            } else if (allWin) {
                                state[idx] = KPK_WIN;
                                changed = true;
                            }
                        }
                    }
                }
            }
        }
    }

    g_kpkWinBits.fill(0ULL);
    for (std::size_t i = 0; i < KPK_STATES; ++i) {
        if (state[i] == KPK_WIN) {
            g_kpkWinBits[i >> 6] |= (1ULL << (i & 63ULL));
        }
    }
    g_kpkReady = true;
}

bool kpk_wins(Color stronger, Color stm, Square wk, Square bk, Square psq) noexcept {
    if (!g_kpkReady) return true;
    if (stronger == BLACK) {
        wk  = flip_rank(wk);
        bk  = flip_rank(bk);
        psq = flip_rank(psq);
    }
    if (file_of(psq) >= 4) {
        wk  = static_cast<Square>(static_cast<int>(wk) ^ 7);
        bk  = static_cast<Square>(static_cast<int>(bk) ^ 7);
        psq = static_cast<Square>(static_cast<int>(psq) ^ 7);
    }
    const int pIdx = (rank_of(psq) - 1) * 4 + file_of(psq);
    const int us   = (stm == stronger) ? 0 : 1;
    const std::size_t idx = kpk_index(us, pIdx, wk, bk);
    return ((g_kpkWinBits[idx >> 6] >> (idx & 63ULL)) & 1ULL) != 0ULL;
}

// Thread-local Pawn Structure Hash Table (16,384 slots x 32 bytes = 512 KiB per thread, lock-free)
inline constexpr std::size_t PAWN_HASH_SIZE = 16384;
struct alignas(32) PawnEntry {
    Key      key    = 0ULL;
    Score    score{};
    std::uint32_t valid = 0;
    Bitboard passed[COLOR_NB]{0ULL, 0ULL};
};
static_assert(sizeof(PawnEntry) == 32, "PawnEntry must be 32 bytes");

thread_local std::array<PawnEntry, PAWN_HASH_SIZE> tl_pawnTable{};

template<Color Us>
Score eval_pawns_side(const Position& pos, Bitboard& passedOut) noexcept {
    constexpr Color Them = ~Us;
    const Bitboard ownPawns     = pos.pieces(Us, PAWN);
    const Bitboard enemyPawns   = pos.pieces(Them, PAWN);
    const Bitboard defended     = bb::pawn_attacks_bb<Us>(ownPawns);
    const Bitboard phalanx      = bb::shift_east(ownPawns) | bb::shift_west(ownPawns);
    const Bitboard enemyPawnAtk = bb::pawn_attacks_bb<Them>(enemyPawns);

    passedOut = 0ULL;
    Score s{};
    Bitboard b = ownPawns;

    while (b) {
        const Square sq = bb::pop_lsb(b);
        const Bitboard bit = bb::square_bb(sq);
        const int rRank = relative_rank(Us, sq);
        const Bitboard adjMask   = bb::adjacent_files_bb(sq);
        const Bitboard fwdOwn    = bb::forward_file(Us, sq) & ownPawns;
        const Bitboard fwdEnemy  = bb::forward_file(Us, sq) & enemyPawns;

        if (fwdOwn) {
            s += DOUBLED_PAWN;
        }

        const bool isolated  = (ownPawns & adjMask) == 0ULL;
        const bool connected = (bit & (defended | phalanx)) != 0ULL;
        const bool isPassed  = (bb::passed_mask(Us, sq) & enemyPawns) == 0ULL && (fwdOwn == 0ULL);

        if (isolated) {
            s += ISOLATED_PAWN;
            if (fwdEnemy == 0ULL) {
                s += ISOLATED_SEMI_OPEN;
            }
        } else if (connected) {
            s += CONNECTED_PAWN[static_cast<std::size_t>(rRank)];
            if (bit & phalanx) {
                s += PHALANX_EXTRA[static_cast<std::size_t>(rRank)];
            }
        } else if (!isPassed) {
            const Bitboard supportSpan = adjMask & ~bb::passed_mask(Us, sq);
            if ((ownPawns & supportSpan) == 0ULL) {
                const Square stopSq = static_cast<Square>(static_cast<int>(sq) + pawn_push(Us));
                if (is_ok(stopSq) && (bb::square_bb(stopSq) & (enemyPawnAtk | enemyPawns))) {
                    s += BACKWARD_PAWN;
                    if (fwdEnemy == 0ULL) {
                        s += BACKWARD_SEMI_OPEN;
                    }
                }
            }
        }

        if (isPassed) {
            passedOut |= bit;
            s += PASSED_PAWN[static_cast<std::size_t>(rRank)];
            if (bit & defended) {
                s += PASSED_PROTECTED;
            }
        } else if (fwdEnemy == 0ULL && fwdOwn == 0ULL && rRank >= 2 && rRank <= 5) {
            // Candidate passer: open on own file, local adjacent support >= enemy stoppers,
            // and stop square not outnumbered by enemy pawn sentries.
            const Bitboard stoppers = bb::passed_mask(Us, sq) & adjMask & enemyPawns;
            const int r = rank_of(sq);
            const int behindR = (Us == WHITE) ? (r - 1) : (r + 1);
            const Bitboard localRanks = bb::RANK_BB[static_cast<std::size_t>(r)]
                                      | bb::RANK_BB[static_cast<std::size_t>(behindR)];
            const Bitboard localHelpers = adjMask & localRanks & ownPawns;
            const Square stopSq = static_cast<Square>(static_cast<int>(sq) + pawn_push(Us));
            const Bitboard pushSupporters = bb::pawn_attacks(Them, stopSq) & ownPawns;
            const Bitboard sentries       = bb::pawn_attacks(Us,   stopSq) & enemyPawns;
            if (bb::popcount(localHelpers) >= bb::popcount(stoppers)
                && bb::popcount(pushSupporters) >= bb::popcount(sentries)) {
                s += CANDIDATE_PASSER[static_cast<std::size_t>(rRank)];
            }
        }
    }
    return s;
}

const PawnEntry& probe_pawns(const Position& pos) noexcept {
    const Key pk = pos.pawn_key();
    PawnEntry& slot = tl_pawnTable[static_cast<std::size_t>(pk & (PAWN_HASH_SIZE - 1ULL))];
    if (slot.valid && slot.key == pk) {
        return slot;
    }

    Bitboard wPassed = 0ULL;
    Bitboard bPassed = 0ULL;
    const Score wScore = eval_pawns_side<WHITE>(pos, wPassed);
    const Score bScore = eval_pawns_side<BLACK>(pos, bPassed);

    slot.key           = pk;
    slot.score         = wScore - bScore;
    slot.passed[WHITE] = wPassed;
    slot.passed[BLACK] = bPassed;
    slot.valid         = 1u;
    return slot;
}

struct SideAttacks {
    Bitboard all    = 0ULL;
    Bitboard dbl    = 0ULL;
    std::array<Bitboard, PIECE_TYPE_NB> byType{};
    int kingAtkCount = 0;
    int kingAtkUnits = 0;
};

// Dynamic passed-pawn interaction with live blockers, rooks, king distances, and Rule of the Square
template<Color Us>
Score eval_passed_dynamic(const Position& pos, Bitboard passers,
                          Bitboard enemyAllAtk) noexcept {
    if (!passers) return Score{};

    constexpr Color Them = ~Us;
    const Bitboard occ       = pos.occupied();
    const Square   ownKing   = pos.king_square(Us);
    const Square   enemyKing = pos.king_square(Them);
    const Bitboard ownRooks  = pos.pieces(Us, ROOK);
    const Bitboard oppRooks  = pos.pieces(Them, ROOK);
    const bool     oppNoPieces = (pos.non_pawn_phase(Them) == 0);
    const int      tempoTurn   = (pos.side_to_move() == Us) ? 0 : 1;

    Score s{};
    while (passers) {
        const Square sq     = bb::pop_lsb(passers);
        const int    rRank  = relative_rank(Us, sq);
        const Square stopSq = static_cast<Square>(static_cast<int>(sq) + pawn_push(Us));
        if (!is_ok(stopSq)) continue;

        const Bitboard stopBit = bb::square_bb(stopSq);
        const bool pathClear   = (bb::forward_file(Us, sq) & occ) == 0ULL;

        const bool oppBlocked = (pos.pieces(Them) & stopBit) != 0ULL;
        if ((occ & stopBit) == 0ULL) {
            s += PASSED_FREE_STOP;
            if ((enemyAllAtk & stopBit) == 0ULL) {
                s += PASSED_SAFE_STOP;
            }
            if (pathClear) {
                s += PASSED_CLEAR_PATH;
            }
        } else if (oppBlocked) {
            s += PASSED_BLOCKADED;
            if (rRank >= 3) {
                s -= Score{2 * (rRank - 2), 5 * (rRank - 2)};
            }
        }

        // Rule of the Square: unstoppable passer in pawn endgames
        if (oppNoPieces && pathClear) {
            const Square promoSq = make_square(file_of(sq), Us == WHITE ? 7 : 0);
            const int pawnSteps  = (rRank == 1) ? 5 : (7 - rRank);
            const int kingSteps  = chebyshev_distance(enemyKing, promoSq) - tempoTurn;
            if (pawnSteps < kingSteps) {
                s += Score{0, 280 + 25 * rRank};
            }
        }

        // Endgame king proximity to stop square
        if (rRank >= 3) {
            const int w = rRank - 2;
            const int kingProx = chebyshev_distance(enemyKing, stopSq) * 5
                               - chebyshev_distance(ownKing,   stopSq) * 2;
            const int proxEg = oppBlocked ? ((kingProx * w * 3) / 4) : (kingProx * w);
            s += Score{0, proxEg};
        }

        // Tarrasch rule: rook directly behind passed pawn along the file
        if (ownRooks | oppRooks) {
            const Bitboard rearRay = bb::rook_attacks(sq, occ) & bb::forward_file(Them, sq);
            if (rearRay & ownRooks)      s += ROOK_BEHIND_OWN_PASS;
            else if (rearRay & oppRooks) s += ROOK_BEHIND_OPP_PASS;
        }
    }
    return s;
}

// Threats delivered by Us against Them's pieces
template<Color Us>
Score eval_threats_side(const Position& pos,
                        const SideAttacks& usAtk,
                        const SideAttacks& themAtk) noexcept {
    constexpr Color Them = ~Us;
    const Bitboard occ        = pos.occupied();
    const Bitboard ownPawns   = pos.pieces(Us, PAWN);
    const Bitboard themMinors = pos.pieces(Them, KNIGHT, BISHOP);
    const Bitboard themRooks  = pos.pieces(Them, ROOK);
    const Bitboard themQueens = pos.pieces(Them, QUEEN);
    const Bitboard themMajors = themRooks | themQueens;
    const Bitboard themPieces = themMinors | themMajors;
    if (!themPieces) return Score{};

    Score s{};
    Bitboard credited = 0ULL;

    const Bitboard pawnAtk = usAtk.byType[PAWN];
    if (pawnAtk & themPieces) {
        const Bitboard onMinor = pawnAtk & themMinors;
        const Bitboard onMajor = pawnAtk & themMajors;
        s += THREAT_PAWN_ON_MINOR * bb::popcount(onMinor);
        s += THREAT_PAWN_ON_MAJOR * bb::popcount(onMajor);
        credited = onMinor | onMajor;
    }

    const Bitboard safePushSq = ((Us == WHITE) ? bb::shift_north(ownPawns) : bb::shift_south(ownPawns))
                              & ~occ & ~themAtk.all;
    if (safePushSq) {
        const Bitboard pushThreats = bb::pawn_attacks_bb<Us>(safePushSq) & themPieces;
        if (pushThreats) {
            s += THREAT_PAWN_PUSH * bb::popcount(pushThreats);
        }
    }

    const Bitboard minorAtk = usAtk.byType[KNIGHT] | usAtk.byType[BISHOP];
    const Bitboard minorOnMajor = minorAtk & themMajors & ~credited;
    if (minorOnMajor) {
        s += THREAT_MINOR_ON_MAJOR * bb::popcount(minorOnMajor);
        credited |= minorOnMajor;
    }

    const Bitboard rookOnQueen = usAtk.byType[ROOK] & themQueens & ~credited;
    if (rookOnQueen) {
        s += THREAT_ROOK_ON_QUEEN * bb::popcount(rookOnQueen);
        credited |= rookOnQueen;
    }

    const Bitboard hanging = themPieces & usAtk.all & ~themAtk.all & ~credited;
    if (hanging) {
        s += THREAT_HANGING_MINOR * bb::popcount(hanging & themMinors);
        s += THREAT_HANGING_MAJOR * bb::popcount(hanging & themMajors);
    }

    return s;
}

// Middlegame Space evaluation: safe central squares behind own pawns
template<Color Us>
Score eval_space_side(const Position& pos,
                      const SideAttacks& usAtk,
                      const SideAttacks& themAtk,
                      int ownNpPhase,
                      int ownNpCount) noexcept {
    if (ownNpPhase < 4) return Score{};

    constexpr Bitboard CENTER_FILES = bb::FILE_C | bb::FILE_D | bb::FILE_E | bb::FILE_F;
    constexpr Bitboard SPACE_MASK = (Us == WHITE)
        ? (CENTER_FILES & (bb::RANK_2 | bb::RANK_3 | bb::RANK_4))
        : (CENTER_FILES & (bb::RANK_7 | bb::RANK_6 | bb::RANK_5));

    const Bitboard ownPawns = pos.pieces(Us, PAWN);
    const Bitboard safe = SPACE_MASK & ~ownPawns & ~themAtk.byType[PAWN];
    const Bitboard behindPawns = (Us == WHITE)
        ? (bb::shift_south(ownPawns) | bb::shift_south(bb::shift_south(ownPawns)))
        : (bb::shift_north(ownPawns) | bb::shift_north(bb::shift_north(ownPawns)));

    const int safeCount    = bb::popcount(safe);
    const int bonusCount   = bb::popcount(safe & (behindPawns | usAtk.byType[PAWN]));
    const int totalUnits   = std::min(safeCount + bonusCount, 14);
    const int piecesWeight = std::min(ownNpCount + 1, 6);
    const int spaceMg      = (totalUnits * piecesWeight) / 4;
    return Score{spaceMg, 0};
}

// Defensive king safety (shelter deficit, pawn storm, safe checks, virtual mobility, quadratic danger)
template<Color Us>
Score eval_king_safety_side(const Position& pos,
                            const SideAttacks& usAtk,
                            const SideAttacks& themAtk,
                            Bitboard kDiag,
                            Bitboard kOrth,
                            int ownNpPhase,
                            int enemyNpPhase) noexcept {
    constexpr Color Them = ~Us;

    const bool enemyHasQueen = pos.pieces(Them, QUEEN) != 0ULL;

    const bool hasHeavyAttacker = enemyHasQueen
                               || (pos.pieces(Them, ROOK) != 0ULL)
                               || enemyNpPhase >= 4;

    const Square   ksq        = pos.king_square(Us);
    const int      kf         = file_of(ksq);
    const int      kr         = relative_rank(Us, ksq);
    const Bitboard ownPawns   = pos.pieces(Us, PAWN);
    const Bitboard enemyPawns = pos.pieces(Them, PAWN);

    int shelterPenalty = 0;

    if (kr == 0 && (kf == 3 || kf == 4) && enemyHasQueen) {
        const Bitboard centerShield = (bb::FILE_D | bb::FILE_E)
                                    & (Us == WHITE ? (bb::RANK_2 | bb::RANK_3)
                                                   : (bb::RANK_7 | bb::RANK_6));
        if (bb::popcount(ownPawns & centerShield) < 2) {
            shelterPenalty += 18;
        }
        const std::uint8_t ownCastleMask = (Us == WHITE) ? WHITE_CASTLE : BLACK_CASTLE;
        if ((pos.castling_rights() & ownCastleMask) == 0) {
            shelterPenalty += 14;
        }
    }

    if (kr <= 2) {
        const int centerF = std::clamp(kf, 1, 6);
        const Bitboard r2 = bb::RANK_BB[static_cast<std::size_t>(Us == WHITE ? 1 : 6)];
        const Bitboard r3 = bb::RANK_BB[static_cast<std::size_t>(Us == WHITE ? 2 : 5)];
        const Bitboard r4 = bb::RANK_BB[static_cast<std::size_t>(Us == WHITE ? 3 : 4)];
        const Bitboard r5 = bb::RANK_BB[static_cast<std::size_t>(Us == WHITE ? 4 : 3)];

        for (int f = centerF - 1; f <= centerF + 1; ++f) {
            const Bitboard fm         = bb::FILE_BB[static_cast<std::size_t>(f)];
            const Bitboard ownOnFile  = ownPawns & fm;
            const Bitboard oppOnFile  = enemyPawns & fm;
            const bool     isKingFile = (f == kf);

            if (ownOnFile & r2) {
                // Intact rank-2 shield
            } else if (ownOnFile & r3) {
                shelterPenalty += isKingFile ? 10 : 6;
            } else if (ownOnFile & r4) {
                shelterPenalty += isKingFile ? 16 : 12;
            } else {
                shelterPenalty += (oppOnFile != 0ULL)
                                ? (isKingFile ? 24 : 18)
                                : (isKingFile ? 36 : 28);
            }

            if (oppOnFile & r3) {
                shelterPenalty += 24;
            } else if (oppOnFile & r4) {
                shelterPenalty += 14;
            } else if (oppOnFile & r5) {
                shelterPenalty += 6;
            }
        }
    }

    if (!enemyHasQueen) {
        shelterPenalty = (shelterPenalty * 4) / 7;
    }

    // Endgame king-drift guard & passive back-rank penalty for queenless endings
    int driftPenalty = 0;
    const int totalNpPhase = ownNpPhase + enemyNpPhase;
    if (ownPawns && enemyNpPhase >= 2 && totalNpPhase > 4) {
        Bitboard shield = ownPawns;
        int nearest = 8;
        while (shield && nearest > 3) {
            nearest = std::min(nearest, chebyshev_distance(ksq, bb::pop_lsb(shield)));
        }
        const int distThresh = (totalNpPhase <= 8) ? 3 : 2;
        if (nearest > distThresh) {
            const int step = (totalNpPhase <= 8) ? 4 : 6;
            driftPenalty = std::min((nearest - distThresh) * step, (totalNpPhase <= 8) ? 20 : 36);
        }
    }
    if (kr == 0 && !enemyHasQueen && ownPawns && enemyNpPhase <= 4 && ownNpPhase <= 4) {
        driftPenalty += 8;
    }

    // Rook infiltration in queenless endings
    int infiltration = 0;
    if (!enemyHasQueen) {
        const Bitboard secondRank = (Us == WHITE) ? bb::RANK_2 : bb::RANK_7;
        const Bitboard rookReach  = themAtk.byType[ROOK];
        const Bitboard kRing      = bb::king_ring(ksq);
        infiltration = 9 * bb::popcount(rookReach & secondRank)
                     + 7 * bb::popcount(rookReach & kRing);
        if (infiltration > 36) infiltration = 36;
    }

    int attackPenalty = 0;
    if (hasHeavyAttacker && themAtk.kingAtkCount >= 1) {
        const Bitboard kRing       = bb::king_ring(ksq);
        const Bitboard weakKingSq  = kRing & themAtk.all & ~usAtk.dbl;
        const Bitboard safeCheckSq = ~pos.pieces(Them) & ~usAtk.all;

        const Bitboard safeQChecks = (kDiag | kOrth)         & themAtk.byType[QUEEN]  & safeCheckSq;
        const Bitboard safeRChecks = kOrth                   & themAtk.byType[ROOK]   & safeCheckSq;
        const Bitboard safeNChecks = bb::knight_attacks(ksq) & themAtk.byType[KNIGHT] & safeCheckSq;
        const Bitboard safeBChecks = kDiag                   & themAtk.byType[BISHOP] & safeCheckSq;

        const bool anySafeCheck = (safeQChecks | safeRChecks | safeNChecks | safeBChecks) != 0ULL;

        int dangerUnits = themAtk.kingAtkUnits
                        + 3 * bb::popcount(weakKingSq)
                        + (shelterPenalty / 5);

        // Virtual king mobility: boxed-in king with 0-1 safe exits increases danger
        if (themAtk.kingAtkCount >= 2) {
            const int safeExits = bb::popcount(bb::king_attacks(ksq) & ~pos.pieces(Us) & ~themAtk.all);
            if (safeExits == 0)      dangerUnits += 7;
            else if (safeExits == 1) dangerUnits += 3;
        }

        if (safeQChecks) dangerUnits += 14 + (bb::more_than_one(safeQChecks) ? 6 : 0);
        if (safeRChecks) dangerUnits += 11 + (bb::more_than_one(safeRChecks) ? 5 : 0);
        if (safeNChecks) dangerUnits +=  8;
        if (safeBChecks) dangerUnits +=  6;

        if (!enemyHasQueen) {
            dangerUnits -= 14;
        }

        if (dangerUnits > 0 && (themAtk.kingAtkCount >= 2 || anySafeCheck)) {
            attackPenalty = std::min((dangerUnits * dangerUnits) / 11, 420);
        }
    }

    if (!enemyHasQueen) {
        attackPenalty = (attackPenalty * 3) / 8;
    }

    const int mgPenalty = shelterPenalty + attackPenalty + infiltration / 2;
    const int egPenalty = attackPenalty / 8 + infiltration + driftPenalty;
    return Score{-mgPenalty, -egPenalty};
}

// Endgame draw scaling (out of SCALE_NORMAL = 128)
int compute_endgame_scale(const Position& pos, int rawEgWhite) noexcept {
    if (rawEgWhite == 0) return SCALE_NORMAL;

    const Color stronger = (rawEgWhite > 0) ? WHITE : BLACK;
    const Color weaker   = ~stronger;

    const Bitboard strongPawns  = pos.pieces(stronger, PAWN);
    const Bitboard weakPawns    = pos.pieces(weaker,   PAWN);
    const int      strongPCount = bb::popcount(strongPawns);

    const int npmStrong = bb::popcount(pos.pieces(stronger, KNIGHT)) * 300
                        + bb::popcount(pos.pieces(stronger, BISHOP)) * 320
                        + bb::popcount(pos.pieces(stronger, ROOK))   * 500
                        + bb::popcount(pos.pieces(stronger, QUEEN))  * 950;
    const int npmWeak   = bb::popcount(pos.pieces(weaker, KNIGHT)) * 300
                        + bb::popcount(pos.pieces(weaker, BISHOP)) * 320
                        + bb::popcount(pos.pieces(weaker, ROOK))   * 500
                        + bb::popcount(pos.pieces(weaker, QUEEN))  * 950;

    if (strongPCount == 0) {
        if (npmStrong <= 330) return 0;
        if (npmStrong == 600 && bb::popcount(pos.pieces(stronger, KNIGHT)) == 2 && weakPawns == 0ULL) {
            return 0;
        }
        if (weakPawns == 0ULL && (npmStrong - npmWeak) <= 350) {
            return 14;
        }
    }

    // Wrong-colored rook pawn(s) with bare defending king
    if (npmWeak == 0 && weakPawns == 0ULL && npmStrong == 320 &&
        bb::popcount(pos.pieces(stronger, BISHOP)) == 1) {
        const bool onlyA = (strongPawns & ~bb::FILE_A) == 0ULL;
        const bool onlyH = (strongPawns & ~bb::FILE_H) == 0ULL;
        if (onlyA || onlyH) {
            const Square promoSq     = make_square(onlyA ? 0 : 7, stronger == WHITE ? 7 : 0);
            const Bitboard promoBit  = bb::square_bb(promoSq);
            const Bitboard bishopBit = pos.pieces(stronger, BISHOP);
            const bool sameColor     = ((promoBit & bb::DARK_SQUARES) != 0ULL)
                                    == ((bishopBit & bb::DARK_SQUARES) != 0ULL);
            if (!sameColor && chebyshev_distance(pos.king_square(weaker), promoSq) <= 1) {
                return 8;
            }
        }
    }

    // Opposite-colored bishop scaling
    if (bb::popcount(pos.pieces(WHITE, BISHOP)) == 1 &&
        bb::popcount(pos.pieces(BLACK, BISHOP)) == 1) {
        const Bitboard bishops = pos.pieces(BISHOP);
        const bool oppositeColors = (bishops & bb::DARK_SQUARES) != 0ULL
                                 && (bishops & bb::LIGHT_SQUARES) != 0ULL;
        if (oppositeColors) {
            const int totalNp = pos.game_phase();
            if (totalNp == 2) {
                if (strongPCount <= 1) return 44;
                int minF = 7, maxF = 0;
                Bitboard sp = strongPawns;
                while (sp) {
                    const int f = file_of(bb::pop_lsb(sp));
                    minF = std::min(minF, f);
                    maxF = std::max(maxF, f);
                }
                const int span = maxF - minF;
                if (strongPCount == 2) return (span >= 3) ? 80 : 56;
                return (span >= 4) ? 94 : 76;
            }
            if (totalNp <= 6 && npmStrong == npmWeak) {
                return 98;
            }
        }
    }

    // KR + P vs KR Philidor / frontal-king drawishness
    if (strongPCount == 1 && weakPawns == 0ULL && npmStrong == 500 && npmWeak == 500) {
        const Square psq = bb::lsb(strongPawns);
        const Square wk  = pos.king_square(weaker);
        if ((bb::forward_file(stronger, psq) & bb::square_bb(wk)) != 0ULL) {
            const int rRank = relative_rank(stronger, psq);
            if (rRank <= 4) {
                return 92;
            }
            const Square sk = pos.king_square(stronger);
            return (chebyshev_distance(sk, psq) <= 2) ? 108 : 96;
        }
    }

    if (strongPCount == 1 && pos.game_phase() <= 4 && npmStrong <= npmWeak + 220) {
        return 100;
    }

    return SCALE_NORMAL;
}

// Bare-king mop-up bonus
Score eval_mop_up(const Position& pos) noexcept {
    const bool blackBare = (pos.pieces(BLACK) == pos.pieces(BLACK, KING));
    const bool whiteBare = (pos.pieces(WHITE) == pos.pieces(WHITE, KING));
    if (!blackBare && !whiteBare) return Score{};

    const Square wk = pos.king_square(WHITE);
    const Square bk = pos.king_square(BLACK);

    if (blackBare && pos.non_pawn_phase(WHITE) >= 2) {
        const int bonus = center_distance(bk) * 14 + (7 - chebyshev_distance(wk, bk)) * 7;
        return Score{0, bonus};
    }
    if (whiteBare && pos.non_pawn_phase(BLACK) >= 2) {
        const int bonus = center_distance(wk) * 14 + (7 - chebyshev_distance(wk, bk)) * 7;
        return Score{0, -bonus};
    }
    return Score{};
}

template<bool DoTrace>
EvalTrace eval_core(const Position& pos) noexcept {
    EvalTrace tr{};

    // Exact KPK endgame shortcut (K+P vs K)
    if (pos.game_phase() == 0 && bb::popcount(pos.pieces(PAWN)) == 1) {
        const Bitboard wPawns = pos.pieces(WHITE, PAWN);
        const Color stronger  = (wPawns != 0ULL) ? WHITE : BLACK;
        const Square psq      = bb::lsb(pos.pieces(PAWN));
        const Square sk       = pos.king_square(stronger);
        const Square wk       = pos.king_square(~stronger);
        const bool won        = kpk_wins(stronger, pos.side_to_move(), sk, wk, psq);

        Value whiteVal = 0;
        if (won) {
            const int rRank = relative_rank(stronger, psq);
            const Square promoSq = make_square(file_of(psq), stronger == WHITE ? 7 : 0);
            const int egBonus = 460 + 28 * rRank
                              - 4 * chebyshev_distance(sk, promoSq)
                              + 4 * chebyshev_distance(wk, promoSq);
            whiteVal = (stronger == WHITE) ? egBonus : -egBonus;
        }
        tr.phase      = 0;
        tr.scale      = won ? SCALE_NORMAL : 0;
        tr.totalWhite = whiteVal;
        tr.totalStm   = (pos.side_to_move() == WHITE) ? whiteVal : -whiteVal;
        return tr;
    }

    const Bitboard occ       = pos.occupied();
    const Bitboard wPawns    = pos.pieces(WHITE, PAWN);
    const Bitboard bPawns    = pos.pieces(BLACK, PAWN);
    const Square   wkSq      = pos.king_square(WHITE);
    const Square   bkSq      = pos.king_square(BLACK);
    const Bitboard wKingZone = bb::king_ring(wkSq);
    const Bitboard bKingZone = bb::king_ring(bkSq);

    std::array<SideAttacks, COLOR_NB> atk{};

    {
        const Bitboard wpe = bb::shift_ne(wPawns);
        const Bitboard wpw = bb::shift_nw(wPawns);
        const Bitboard wk  = bb::king_attacks(wkSq);
        atk[WHITE].byType[PAWN] = wpe | wpw;
        atk[WHITE].byType[KING] = wk;
        atk[WHITE].dbl          = (wpe & wpw) | ((wpe | wpw) & wk);
        atk[WHITE].all          = (wpe | wpw) | wk;

        const Bitboard bpe = bb::shift_se(bPawns);
        const Bitboard bpw = bb::shift_sw(bPawns);
        const Bitboard bk  = bb::king_attacks(bkSq);
        atk[BLACK].byType[PAWN] = bpe | bpw;
        atk[BLACK].byType[KING] = bk;
        atk[BLACK].dbl          = (bpe & bpw) | ((bpe | bpw) & bk);
        atk[BLACK].all          = (bpe | bpw) | bk;
    }

    if constexpr (DoTrace) {
        for (int c = 0; c < COLOR_NB; ++c) {
            const int sign = (c == WHITE) ? 1 : -1;
            for (int ptIdx = PAWN; ptIdx <= KING; ++ptIdx) {
                const auto pu = static_cast<std::size_t>(ptIdx);
                Bitboard b = pos.pieces(static_cast<Color>(c), static_cast<PieceType>(ptIdx));
                const int cnt = bb::popcount(b);
                tr.material += Score{sign * cnt * MG_VALUE[pu], sign * cnt * EG_VALUE[pu]};
                const Pst& mgTbl = *MG_PST[pu];
                const Pst& egTbl = *EG_PST[pu];
                while (b) {
                    const Square sq = bb::pop_lsb(b);
                    const auto pstIdx = static_cast<std::size_t>(
                        c == WHITE ? flip_rank(sq) : sq);
                    tr.pst += Score{sign * mgTbl[pstIdx], sign * egTbl[pstIdx]};
                }
            }
        }
    }

    const std::array<Bitboard, COLOR_NB> kDiag = {
        bb::bishop_attacks(wkSq, occ),
        bb::bishop_attacks(bkSq, occ)
    };
    const std::array<Bitboard, COLOR_NB> kOrth = {
        bb::rook_attacks(wkSq, occ),
        bb::rook_attacks(bkSq, occ)
    };

    std::array<int, COLOR_NB> npPhase{};
    std::array<int, COLOR_NB> npCount{};

    auto score_pieces = [&](Color c) noexcept {
        const int sign             = (c == WHITE) ? 1 : -1;
        const Color them           = ~c;
        const Square enemyKsq      = (c == WHITE) ? bkSq : wkSq;
        const Bitboard ownPieces       = pos.pieces(c);
        const Bitboard ownPawns        = pos.pieces(c, PAWN);
        const Bitboard enemyPawns      = pos.pieces(them, PAWN);
        const Bitboard enemyPinTargets = pos.pieces(them) ^ enemyPawns;
        const Bitboard ownPawnAtk  = atk[c].byType[PAWN];
        const Bitboard enemyPawnA  = atk[them].byType[PAWN];
        const Bitboard enemyKZone  = (c == WHITE) ? bKingZone : wKingZone;
        const Bitboard mobilityOk  = ~(ownPieces | enemyPawnA);
        const Bitboard occRookXray = occ ^ pos.pieces(c, ROOK, QUEEN);
        const Bitboard seventhRank = (c == WHITE) ? bb::RANK_7 : bb::RANK_2;
        SideAttacks&   sa          = atk[c];

        Score outposts{}, mob{}, rookBonus{}, pinThreat{};
        int localNpPhase = 0;
        int localNpCount = 0;

        // Knights
        Bitboard knights = pos.pieces(c, KNIGHT);
        while (knights) {
            ++localNpCount;
            localNpPhase += 1;
            const Square sq = bb::pop_lsb(knights);
            const Bitboard rawAtk = bb::knight_attacks(sq);
            sa.dbl            |= (sa.all & rawAtk);
            sa.all            |= rawAtk;
            sa.byType[KNIGHT] |= rawAtk;

            mob += KNIGHT_MOB[static_cast<std::size_t>(bb::popcount(rawAtk & mobilityOk))];

            const int rRank = relative_rank(c, sq);
            if (rRank >= 3 && rRank <= 5) {
                const Bitboard enemyAdjAhead =
                    (bb::passed_mask(c, sq) & ~bb::file_bb(sq)) & enemyPawns;
                if (enemyAdjAhead == 0ULL) {
                    if (bb::square_bb(sq) & ownPawnAtk) {
                        outposts += KNIGHT_OUTPOST_DEF;
                    } else if (file_of(sq) >= 2 && file_of(sq) <= 5) {
                        outposts += KNIGHT_OUTPOST_UNDEF;
                    }
                }
            }

            const Bitboard kzHits = rawAtk & enemyKZone;
            if (kzHits) {
                ++sa.kingAtkCount;
                sa.kingAtkUnits += KING_ATK_WEIGHT[KNIGHT] * bb::popcount(kzHits);
            }
        }

        // Bishops
        Bitboard bishops = pos.pieces(c, BISHOP);
        const int bishopCount = bb::popcount(bishops);
        localNpCount += bishopCount;
        localNpPhase += bishopCount;
        if (bishopCount >= 2) {
            tr.bishopPair += BISHOP_PAIR_BONUS * sign;
        } else if (bishopCount == 1) {
            // Color-complex penalty: own pawns fixed on the same square color as a lone bishop
            const Square bsq = bb::lsb(bishops);
            const bool isDark = (bb::square_bb(bsq) & bb::DARK_SQUARES) != 0ULL;
            const Bitboard sameMask = isDark ? bb::DARK_SQUARES : bb::LIGHT_SQUARES;
            const Bitboard samePawns = ownPawns & sameMask;
            const int sameCnt = bb::popcount(samePawns);
            if (sameCnt > 3) {
                outposts += BISHOP_SAME_COLOR_PAWN * (sameCnt - 3);
            }
            const Bitboard pushedEnemy = (c == WHITE) ? bb::shift_south(enemyPawns) : bb::shift_north(enemyPawns);
            const Bitboard rammedSame  = samePawns & pushedEnemy & (bb::FILE_C | bb::FILE_D | bb::FILE_E | bb::FILE_F);
            if (rammedSame) {
                outposts += BISHOP_RAMMED_PAWN * bb::popcount(rammedSame);
            }
        }
        while (bishops) {
            const Square sq = bb::pop_lsb(bishops);
            const Bitboard rawAtk = bb::bishop_attacks(sq, occ);
            sa.dbl            |= (sa.all & rawAtk);
            sa.all            |= rawAtk;
            sa.byType[BISHOP] |= rawAtk;

            mob += BISHOP_MOB[static_cast<std::size_t>(bb::popcount(rawAtk & mobilityOk))];

            const int rRank = relative_rank(c, sq);
            if (rRank >= 3 && rRank <= 5 && (bb::square_bb(sq) & ownPawnAtk)) {
                const Bitboard enemyAdjAhead =
                    (bb::passed_mask(c, sq) & ~bb::file_bb(sq)) & enemyPawns;
                if (enemyAdjAhead == 0ULL) {
                    outposts += BISHOP_OUTPOST_DEF;
                }
            }

            const Bitboard kzHits = rawAtk & enemyKZone;
            if (kzHits) {
                ++sa.kingAtkCount;
                sa.kingAtkUnits += KING_ATK_WEIGHT[BISHOP] * bb::popcount(kzHits);
            }
        }

        // Rooks
        Bitboard rooks = pos.pieces(c, ROOK);
        const Bitboard rooksAll = rooks;
        while (rooks) {
            ++localNpCount;
            localNpPhase += 2;
            const Square sq = bb::pop_lsb(rooks);
            const Bitboard rawAtk = bb::rook_attacks(sq, occ);
            const Bitboard mobAtk = bb::rook_attacks(sq, occRookXray);
            sa.dbl          |= (sa.all & rawAtk);
            sa.all          |= rawAtk;
            sa.byType[ROOK] |= rawAtk;

            mob += ROOK_MOB[static_cast<std::size_t>(bb::popcount(mobAtk & mobilityOk))];

            if (rawAtk & rooksAll & ~bb::square_bb(sq)) {
                rookBonus += ROOK_CONNECTED;
            }

            const Bitboard fm = bb::file_bb(sq);
            if ((ownPawns & fm) == 0ULL) {
                rookBonus += ((enemyPawns & fm) == 0ULL) ? ROOK_OPEN_FILE : ROOK_SEMI_OPEN;
            }
            if (bb::square_bb(sq) & seventhRank) {
                rookBonus += ROOK_ON_SEVENTH;
                const Bitboard enemyBackRank = (c == WHITE) ? bb::RANK_8 : bb::RANK_1;
                if ((pos.pieces(them, KING) & enemyBackRank) != 0ULL
                    && (mobAtk & bb::king_ring(enemyKsq)) != 0ULL) {
                    rookBonus += ROOK_SEVENTH_FENCED;
                }
            }

            const Bitboard kzHits = mobAtk & enemyKZone;
            if (kzHits) {
                ++sa.kingAtkCount;
                sa.kingAtkUnits += KING_ATK_WEIGHT[ROOK] * bb::popcount(kzHits);
            }
        }

        // Queens
        Bitboard queens = pos.pieces(c, QUEEN);
        while (queens) {
            ++localNpCount;
            localNpPhase += 4;
            const Square sq = bb::pop_lsb(queens);
            const Bitboard rawAtk = bb::queen_attacks(sq, occ);
            sa.dbl           |= (sa.all & rawAtk);
            sa.all           |= rawAtk;
            sa.byType[QUEEN] |= rawAtk;

            mob += QUEEN_MOB[static_cast<std::size_t>(bb::popcount(rawAtk & mobilityOk))];

            const Bitboard kzHits = rawAtk & enemyKZone;
            if (kzHits) {
                ++sa.kingAtkCount;
                sa.kingAtkUnits += KING_ATK_WEIGHT[QUEEN] * bb::popcount(kzHits);
            }
        }

        // O(1) King-ray X-ray detection of all absolute pins against enemy king (B/R/Q)
        const Bitboard diagBlockers = kDiag[them] & enemyPinTargets;
        if (diagBlockers) {
            const Bitboard diagPinners =
                (bb::bishop_attacks(enemyKsq, occ ^ diagBlockers) & ~kDiag[them])
                & pos.pieces(c, BISHOP, QUEEN);
            if (diagPinners) {
                pinThreat += PINNED_PIECE_BONUS * bb::popcount(diagPinners);
            }
        }
        const Bitboard orthBlockers = kOrth[them] & enemyPinTargets;
        if (orthBlockers) {
            const Bitboard orthPinners =
                (bb::rook_attacks(enemyKsq, occ ^ orthBlockers) & ~kOrth[them])
                & pos.pieces(c, ROOK, QUEEN);
            if (orthPinners) {
                pinThreat += PINNED_PIECE_BONUS * bb::popcount(orthPinners);
            }
        }

        npPhase[c] = localNpPhase;
        npCount[c] = localNpCount;

        tr.outposts += outposts * sign;
        tr.mobility += mob * sign;
        tr.rooks    += rookBonus * sign;
        tr.threats  += pinThreat * sign;
    };

    score_pieces(WHITE);
    score_pieces(BLACK);

    // Cached static pawn structure + live dynamic passed-pawn evaluation
    const PawnEntry& pe = probe_pawns(pos);
    tr.pawns  = pe.score;
    tr.passed = eval_passed_dynamic<WHITE>(pos, pe.passed[WHITE], atk[BLACK].all)
              - eval_passed_dynamic<BLACK>(pos, pe.passed[BLACK], atk[WHITE].all);

    // Tactical & positional threats
    tr.threats += eval_threats_side<WHITE>(pos, atk[WHITE], atk[BLACK])
                - eval_threats_side<BLACK>(pos, atk[BLACK], atk[WHITE]);

    // Middlegame space control
    if (pos.game_phase() >= 10) {
        tr.space = eval_space_side<WHITE>(pos, atk[WHITE], atk[BLACK], npPhase[WHITE], npCount[WHITE])
                 - eval_space_side<BLACK>(pos, atk[BLACK], atk[WHITE], npPhase[BLACK], npCount[BLACK]);
    }

    // Defensive king safety
    tr.kingSafety = eval_king_safety_side<WHITE>(pos, atk[WHITE], atk[BLACK], kDiag[WHITE], kOrth[WHITE], npPhase[WHITE], npPhase[BLACK])
                  - eval_king_safety_side<BLACK>(pos, atk[BLACK], atk[WHITE], kDiag[BLACK], kOrth[BLACK], npPhase[BLACK], npPhase[WHITE]);

    // Bare-king endgame mop-up
    tr.mopUp = eval_mop_up(pos);

    // Tempo bonus for side to move
    tr.tempo = (pos.side_to_move() == WHITE) ? TEMPO_BONUS : -TEMPO_BONUS;

    // Combine incremental Material+PST with dynamic terms and apply endgame draw scaling
    const Score total = pos.psqt_score() + tr.pawns + tr.passed + tr.bishopPair
                      + tr.outposts + tr.mobility + tr.rooks + tr.threats
                      + tr.space + tr.kingSafety + tr.mopUp + tr.tempo;

    const int mgPhase  = std::min(pos.game_phase(), MAX_PHASE);
    const int egPhase  = MAX_PHASE - mgPhase;
    const int totalMg  = total.mg();
    const int totalEg  = total.eg();
    const int scale    = compute_endgame_scale(pos, totalEg);
    const int scaledEg = (totalEg * scale) / SCALE_NORMAL;
    Value blended      = (totalMg * mgPhase + scaledEg * egPhase) / MAX_PHASE;

    const int hmc = pos.halfmove_clock();
    if (hmc >= 50) {
        const int t = std::min(hmc, 100) - 50;
        blended = (blended * (110 - t)) / 110;
    }
    blended = std::clamp(blended, -VALUE_EVAL_MAX, VALUE_EVAL_MAX);

    tr.phase      = mgPhase;
    tr.scale      = scale;
    tr.totalWhite = blended;
    tr.totalStm   = (pos.side_to_move() == WHITE) ? blended : -blended;

    return tr;
}

} // namespace

const std::array<std::array<Score, SQUARE_NB>, PIECE_NB> PSQT_TABLE = make_psqt_table();

void init() noexcept {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;
    build_kpk_bitbase();
}

void prefetch_pawns(Key pawnKey) noexcept {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(&tl_pawnTable[static_cast<std::size_t>(pawnKey & (PAWN_HASH_SIZE - 1ULL))], 0, 1);
#else
    (void)pawnKey;
#endif
}

void clear_pawn_cache() noexcept {
    for (auto& slot : tl_pawnTable) {
        slot.valid = 0u;
        slot.key   = 0ULL;
    }
}

Value evaluate(const Position& pos) noexcept {
    return eval_core<false>(pos).totalStm;
}

EvalTrace trace(const Position& pos) noexcept {
    return eval_core<true>(pos);
}

std::string format_trace(const Position& pos) {
    const EvalTrace t = trace(pos);
    std::ostringstream os;

    auto row = [&](const char* label, Score s) {
        const int mg = s.mg();
        const int eg = s.eg();
        const int scaledEg = (eg * t.scale) / SCALE_NORMAL;
        const int tapered  = (mg * t.phase + scaledEg * (MAX_PHASE - t.phase)) / MAX_PHASE;
        os << "  " << std::left << std::setw(16) << label
           << std::right << std::setw(7) << mg
           << std::setw(8) << eg
           << std::setw(9) << tapered << '\n';
    };

    os << "Muon Evaluation Trace (White perspective, centipawns)\n";
    os << "  Backend: Classical Tapered v1.1D (Packed Score + Exact KPK + Space + Pins)"
       << "\n  Phase: " << t.phase << "/" << MAX_PHASE
       << "  |  EG Scale: " << t.scale << "/" << SCALE_NORMAL
       << "  |  HMC: " << pos.halfmove_clock() << "/100\n";
    os << "  Term                 MG      EG   Tapered\n";
    os << "  -----------------------------------------\n";
    row("Material",     t.material);
    row("PST (PeSTO)",  t.pst);
    row("Pawn Struct",  t.pawns);
    row("Passed Pawns", t.passed);
    row("Bishop Pair",  t.bishopPair);
    row("Outposts",     t.outposts);
    row("Mobility",     t.mobility);
    row("Rook Files",   t.rooks);
    row("Threats",      t.threats);
    row("Space",        t.space);
    row("King Safety",  t.kingSafety);
    row("Mop-Up",       t.mopUp);
    row("Tempo",        t.tempo);
    os << "  -----------------------------------------\n";
    os << "  Total (White): " << std::showpos << t.totalWhite << " cp"
       << "  |  Side-to-move: " << t.totalStm << " cp" << std::noshowpos << '\n';
    return os.str();
}

} // namespace muon::eval

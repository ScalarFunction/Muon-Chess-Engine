#pragma once

#include "types.hpp"

#include <bit>

#if defined(MUON_USE_PEXT) && defined(__BMI2__)
  #include <immintrin.h>
  #define MUON_HAS_PEXT 1
#else
  #define MUON_HAS_PEXT 0
#endif

namespace muon::bb {

inline constexpr Bitboard FILE_A = 0x0101010101010101ULL;
inline constexpr Bitboard FILE_B = FILE_A << 1;
inline constexpr Bitboard FILE_C = FILE_A << 2;
inline constexpr Bitboard FILE_D = FILE_A << 3;
inline constexpr Bitboard FILE_E = FILE_A << 4;
inline constexpr Bitboard FILE_F = FILE_A << 5;
inline constexpr Bitboard FILE_G = FILE_A << 6;
inline constexpr Bitboard FILE_H = FILE_A << 7;

inline constexpr Bitboard RANK_1 = 0x00000000000000FFULL;
inline constexpr Bitboard RANK_2 = RANK_1 << (8 * 1);
inline constexpr Bitboard RANK_3 = RANK_1 << (8 * 2);
inline constexpr Bitboard RANK_4 = RANK_1 << (8 * 3);
inline constexpr Bitboard RANK_5 = RANK_1 << (8 * 4);
inline constexpr Bitboard RANK_6 = RANK_1 << (8 * 5);
inline constexpr Bitboard RANK_7 = RANK_1 << (8 * 6);
inline constexpr Bitboard RANK_8 = RANK_1 << (8 * 7);

inline constexpr Bitboard DARK_SQUARES  = 0xAA55AA55AA55AA55ULL;
inline constexpr Bitboard LIGHT_SQUARES = ~DARK_SQUARES;

inline constexpr std::array<Bitboard, 8> FILE_BB = {
    FILE_A, FILE_B, FILE_C, FILE_D, FILE_E, FILE_F, FILE_G, FILE_H
};
inline constexpr std::array<Bitboard, 8> RANK_BB = {
    RANK_1, RANK_2, RANK_3, RANK_4, RANK_5, RANK_6, RANK_7, RANK_8
};

constexpr Bitboard square_bb(Square s) noexcept {
    assert(is_ok(s));
    return 1ULL << static_cast<unsigned>(s);
}

constexpr bool more_than_one(Bitboard b) noexcept {
    return (b & (b - 1ULL)) != 0ULL;
}

constexpr int popcount(Bitboard b) noexcept {
    return std::popcount(b);
}

constexpr Square lsb(Bitboard b) noexcept {
    assert(b != 0ULL);
    return static_cast<Square>(std::countr_zero(b));
}

constexpr Square pop_lsb(Bitboard& b) noexcept {
    const Square s = lsb(b);
    b &= (b - 1ULL);
    return s;
}

constexpr Bitboard shift_north(Bitboard b) noexcept { return b << 8; }
constexpr Bitboard shift_south(Bitboard b) noexcept { return b >> 8; }
constexpr Bitboard shift_east(Bitboard b)  noexcept { return (b & ~FILE_H) << 1; }
constexpr Bitboard shift_west(Bitboard b)  noexcept { return (b & ~FILE_A) >> 1; }
constexpr Bitboard shift_ne(Bitboard b)    noexcept { return (b & ~FILE_H) << 9; }
constexpr Bitboard shift_nw(Bitboard b)    noexcept { return (b & ~FILE_A) << 7; }
constexpr Bitboard shift_se(Bitboard b)    noexcept { return (b & ~FILE_H) >> 7; }
constexpr Bitboard shift_sw(Bitboard b)    noexcept { return (b & ~FILE_A) >> 9; }

template<Color C>
constexpr Bitboard pawn_attacks_bb(Bitboard pawns) noexcept {
    if constexpr (C == WHITE)
        return shift_ne(pawns) | shift_nw(pawns);
    else
        return shift_se(pawns) | shift_sw(pawns);
}

struct Magic {
    const Bitboard* attacks = nullptr;
    Bitboard mask  = 0;
    Bitboard magic = 0;
    unsigned shift = 0;

    std::size_t index(Bitboard occupied) const noexcept {
#if MUON_HAS_PEXT
        return static_cast<std::size_t>(_pext_u64(occupied, mask));
#else
        return static_cast<std::size_t>(((occupied & mask) * magic) >> shift);
#endif
    }
};

extern std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> PawnAttacks;
extern std::array<Bitboard, SQUARE_NB> KnightAttacks;
extern std::array<Bitboard, SQUARE_NB> KingAttacks;
extern std::array<Bitboard, SQUARE_NB> KingRing;
extern std::array<Bitboard, 8> AdjacentFiles;
extern std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> PassedPawnMask;
extern std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> ForwardFileMask;
extern std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> BetweenBB;
extern std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> LineBB;
extern std::array<Magic, SQUARE_NB> RookMagics;
extern std::array<Magic, SQUARE_NB> BishopMagics;

// Initialize all bitboard lookup tables and verify slider magics (call once at startup)
void init() noexcept;

// Compile-time slider backend tag for diagnostics / uci info
constexpr const char* slider_backend() noexcept {
#if MUON_HAS_PEXT
    return "BMI2 PEXT";
#else
    return "Fancy Magic Bitboards";
#endif
}

inline Bitboard pawn_attacks(Color c, Square s) noexcept {
    return PawnAttacks[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)];
}

inline Bitboard knight_attacks(Square s) noexcept {
    return KnightAttacks[static_cast<std::size_t>(s)];
}

inline Bitboard king_attacks(Square s) noexcept {
    return KingAttacks[static_cast<std::size_t>(s)];
}

inline Bitboard bishop_attacks(Square s, Bitboard occupied) noexcept {
    const Magic& m = BishopMagics[static_cast<std::size_t>(s)];
    return m.attacks[m.index(occupied)];
}

inline Bitboard rook_attacks(Square s, Bitboard occupied) noexcept {
    const Magic& m = RookMagics[static_cast<std::size_t>(s)];
    return m.attacks[m.index(occupied)];
}

inline Bitboard queen_attacks(Square s, Bitboard occupied) noexcept {
    return bishop_attacks(s, occupied) | rook_attacks(s, occupied);
}

inline Bitboard attacks_bb(PieceType pt, Square s, Bitboard occupied) noexcept {
    assert(pt != PAWN && pt != NO_PIECE_TYPE);
    switch (pt) {
        case KNIGHT: return knight_attacks(s);
        case BISHOP: return bishop_attacks(s, occupied);
        case ROOK:   return rook_attacks(s, occupied);
        case QUEEN:  return queen_attacks(s, occupied);
        case KING:   return king_attacks(s);
        default:     return 0ULL;
    }
}

inline Bitboard file_bb(Square s) noexcept {
    return FILE_BB[static_cast<std::size_t>(file_of(s))];
}

inline Bitboard adjacent_files_bb(Square s) noexcept {
    return AdjacentFiles[static_cast<std::size_t>(file_of(s))];
}

inline Bitboard passed_mask(Color c, Square s) noexcept {
    return PassedPawnMask[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)];
}

inline Bitboard forward_file(Color c, Square s) noexcept {
    return ForwardFileMask[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)];
}

inline Bitboard king_ring(Square s) noexcept {
    return KingRing[static_cast<std::size_t>(s)];
}

inline Bitboard between_bb(Square s1, Square s2) noexcept {
    return BetweenBB[static_cast<std::size_t>(s1)][static_cast<std::size_t>(s2)];
}

inline Bitboard line_bb(Square s1, Square s2) noexcept {
    return LineBB[static_cast<std::size_t>(s1)][static_cast<std::size_t>(s2)];
}

} // namespace muon::bb

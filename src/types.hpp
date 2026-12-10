#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <string>

namespace muon {

using Bitboard = std::uint64_t;
using Key      = std::uint64_t;
using Value    = int;

inline constexpr const char* ENGINE_NAME    = "Muon";
inline constexpr const char* ENGINE_VERSION = "1.1D";
inline constexpr const char* ENGINE_AUTHOR  = "Lucas Harris";

inline constexpr int MAX_PLY   = 128;
inline constexpr int MAX_MOVES = 256;

// Search & evaluation score bounds (fits comfortably inside int16_t for TT storage)
inline constexpr Value VALUE_ZERO      = 0;
inline constexpr Value VALUE_DRAW      = 0;
inline constexpr Value VALUE_NONE      = 32002;
inline constexpr Value VALUE_INFINITE  = 32001;
inline constexpr Value VALUE_MATE      = 32000;
inline constexpr Value VALUE_MATE_IN_MAX_PLY  = VALUE_MATE - 2 * MAX_PLY;
inline constexpr Value VALUE_MATED_IN_MAX_PLY = -VALUE_MATE_IN_MAX_PLY;
inline constexpr Value VALUE_EVAL_MAX         = 30000;

enum Color : int {
    WHITE = 0,
    BLACK = 1,
    COLOR_NB = 2
};

constexpr Color operator~(Color c) noexcept {
    return static_cast<Color>(c ^ 1);
}

enum PieceType : int {
    NO_PIECE_TYPE = 0,
    PAWN   = 1,
    KNIGHT = 2,
    BISHOP = 3,
    ROOK   = 4,
    QUEEN  = 5,
    KING   = 6,
    PIECE_TYPE_NB = 7
};

// Piece codes: White 1..6, Black 9..14 (bit 3 stores color)
enum Piece : int {
    NO_PIECE = 0,
    W_PAWN = 1, W_KNIGHT = 2, W_BISHOP = 3, W_ROOK = 4, W_QUEEN = 5, W_KING = 6,
    B_PAWN = 9, B_KNIGHT = 10, B_BISHOP = 11, B_ROOK = 12, B_QUEEN = 13, B_KING = 14,
    PIECE_NB = 16
};

constexpr Piece make_piece(Color c, PieceType pt) noexcept {
    return static_cast<Piece>((static_cast<int>(c) << 3) | static_cast<int>(pt));
}

constexpr PieceType type_of(Piece pc) noexcept {
    return static_cast<PieceType>(static_cast<int>(pc) & 7);
}

constexpr Color color_of(Piece pc) noexcept {
    assert(pc != NO_PIECE);
    return static_cast<Color>(static_cast<int>(pc) >> 3);
}

inline constexpr int DENSE_PIECE_NB = 12;

// Maps W_PAWN..W_KING -> 0..5, B_PAWN..B_KING -> 6..11 (compact continuation history indexing)
constexpr int dense_piece_index(Piece pc) noexcept {
    assert(pc != NO_PIECE);
    return static_cast<int>(color_of(pc)) * 6 + (static_cast<int>(type_of(pc)) - 1);
}

// Little-endian rank-file square mapping: A1 = 0, H1 = 7, A8 = 56, H8 = 63
enum Square : int {
    SQ_A1, SQ_B1, SQ_C1, SQ_D1, SQ_E1, SQ_F1, SQ_G1, SQ_H1,
    SQ_A2, SQ_B2, SQ_C2, SQ_D2, SQ_E2, SQ_F2, SQ_G2, SQ_H2,
    SQ_A3, SQ_B3, SQ_C3, SQ_D3, SQ_E3, SQ_F3, SQ_G3, SQ_H3,
    SQ_A4, SQ_B4, SQ_C4, SQ_D4, SQ_E4, SQ_F4, SQ_G4, SQ_H4,
    SQ_A5, SQ_B5, SQ_C5, SQ_D5, SQ_E5, SQ_F5, SQ_G5, SQ_H5,
    SQ_A6, SQ_B6, SQ_C6, SQ_D6, SQ_E6, SQ_F6, SQ_G6, SQ_H6,
    SQ_A7, SQ_B7, SQ_C7, SQ_D7, SQ_E7, SQ_F7, SQ_G7, SQ_H7,
    SQ_A8, SQ_B8, SQ_C8, SQ_D8, SQ_E8, SQ_F8, SQ_G8, SQ_H8,
    SQ_NONE = 64,
    SQUARE_NB = 64
};

constexpr Square make_square(int file, int rank) noexcept {
    return static_cast<Square>((rank << 3) | file);
}

constexpr int file_of(Square s) noexcept { return static_cast<int>(s) & 7; }
constexpr int rank_of(Square s) noexcept { return static_cast<int>(s) >> 3; }

constexpr Square flip_rank(Square s) noexcept {
    return static_cast<Square>(static_cast<int>(s) ^ 56);
}

constexpr Square relative_square(Color c, Square s) noexcept {
    return c == WHITE ? s : flip_rank(s);
}

constexpr int relative_rank(Color c, int rank) noexcept {
    return c == WHITE ? rank : (7 - rank);
}

constexpr int relative_rank(Color c, Square s) noexcept {
    return relative_rank(c, rank_of(s));
}

constexpr int pawn_push(Color c) noexcept {
    return c == WHITE ? 8 : -8;
}

constexpr bool is_ok(Square s) noexcept {
    return static_cast<unsigned>(s) < 64u;
}

constexpr int chebyshev_distance(Square s1, Square s2) noexcept {
    const int df = file_of(s1) >= file_of(s2) ? file_of(s1) - file_of(s2) : file_of(s2) - file_of(s1);
    const int dr = rank_of(s1) >= rank_of(s2) ? rank_of(s1) - rank_of(s2) : rank_of(s2) - rank_of(s1);
    return df >= dr ? df : dr;
}

inline std::string square_to_string(Square s) {
    if (!is_ok(s)) return "-";
    std::string str(2, ' ');
    str[0] = static_cast<char>('a' + file_of(s));
    str[1] = static_cast<char>('1' + rank_of(s));
    return str;
}

inline Square string_to_square(const char* s) noexcept {
    if (!s || s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8') return SQ_NONE;
    return make_square(s[0] - 'a', s[1] - '1');
}

// Castling rights bitmask (4 bits, index 0..15)
enum CastlingRights : std::uint8_t {
    NO_CASTLING  = 0,
    WHITE_OO     = 1,
    WHITE_OOO    = 2,
    BLACK_OO     = 4,
    BLACK_OOO    = 8,
    WHITE_CASTLE = WHITE_OO | WHITE_OOO,
    BLACK_CASTLE = BLACK_OO | BLACK_OOO,
    ANY_CASTLING = WHITE_CASTLE | BLACK_CASTLE,
    CASTLING_NB  = 16
};

// Packed 16-bit move encoding:
//   bits  0..5  : origin square (0..63)
//   bits  6..11 : destination square (0..63)
//   bits 12..15 : move flag (capture=bit2, promo=bit3)
enum MoveFlag : std::uint16_t {
    MF_QUIET        = 0,
    MF_DOUBLE_PUSH  = 1,
    MF_CASTLE_K     = 2,
    MF_CASTLE_Q     = 3,
    MF_CAPTURE      = 4,
    MF_EN_PASSANT   = 5,
    MF_PROMO_N      = 8,
    MF_PROMO_B      = 9,
    MF_PROMO_R      = 10,
    MF_PROMO_Q      = 11,
    MF_PROMO_CAP_N  = 12,
    MF_PROMO_CAP_B  = 13,
    MF_PROMO_CAP_R  = 14,
    MF_PROMO_CAP_Q  = 15
};

using Move = std::uint16_t;

inline constexpr Move MOVE_NONE = 0;

constexpr Move make_move(Square from, Square to, MoveFlag flag = MF_QUIET) noexcept {
    return static_cast<Move>(
        (static_cast<std::uint16_t>(flag) << 12) |
        (static_cast<std::uint16_t>(to) << 6) |
        static_cast<std::uint16_t>(from));
}

constexpr Square move_from(Move m) noexcept {
    return static_cast<Square>(m & 0x3Fu);
}

constexpr Square move_to(Move m) noexcept {
    return static_cast<Square>((m >> 6) & 0x3Fu);
}

constexpr MoveFlag move_flag(Move m) noexcept {
    return static_cast<MoveFlag>((m >> 12) & 0x0Fu);
}

constexpr bool is_capture(Move m) noexcept {
    return (m & (0x4u << 12)) != 0;
}

constexpr bool is_promotion(Move m) noexcept {
    return (m & (0x8u << 12)) != 0;
}

constexpr bool is_en_passant(Move m) noexcept {
    return move_flag(m) == MF_EN_PASSANT;
}

constexpr bool is_castle(Move m) noexcept {
    const MoveFlag f = move_flag(m);
    return f == MF_CASTLE_K || f == MF_CASTLE_Q;
}

constexpr bool is_double_push(Move m) noexcept {
    return move_flag(m) == MF_DOUBLE_PUSH;
}

constexpr bool is_tactical(Move m) noexcept {
    return (m & (0xCu << 12)) != 0;
}

constexpr PieceType promo_piece(Move m) noexcept {
    // Low two bits of flag map 0->KNIGHT, 1->BISHOP, 2->ROOK, 3->QUEEN
    return static_cast<PieceType>(((m >> 12) & 0x3u) + KNIGHT);
}

inline std::string move_to_uci(Move m) {
    if (m == MOVE_NONE) return "0000";
    std::string s = square_to_string(move_from(m)) + square_to_string(move_to(m));
    if (is_promotion(m)) {
        static constexpr char promoChars[4] = {'n', 'b', 'r', 'q'};
        s.push_back(promoChars[(m >> 12) & 0x3u]);
    }
    return s;
}

// Tapered evaluation score packed into a single int32_t (mg in low 16 bits, eg in high 16 bits)
struct Score {
    std::int32_t raw = 0;

    constexpr Score() noexcept = default;
    constexpr explicit Score(std::int32_t packed) noexcept : raw(packed) {}
    constexpr Score(int m, int e) noexcept
        : raw(static_cast<std::int32_t>(
              (static_cast<std::uint32_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(e))) << 16) +
              static_cast<std::uint32_t>(static_cast<std::int32_t>(m)))) {}

    constexpr int mg() const noexcept {
        return static_cast<int>(static_cast<std::int16_t>(static_cast<std::uint16_t>(raw & 0xFFFF)));
    }
    constexpr int eg() const noexcept {
        return static_cast<int>(static_cast<std::int16_t>(
            static_cast<std::uint16_t>((static_cast<std::uint32_t>(raw) + 0x8000u) >> 16)));
    }

    constexpr Score operator+(Score rhs) const noexcept {
        return Score(static_cast<std::int32_t>(
            static_cast<std::uint32_t>(raw) + static_cast<std::uint32_t>(rhs.raw)));
    }
    constexpr Score operator-(Score rhs) const noexcept {
        return Score(static_cast<std::int32_t>(
            static_cast<std::uint32_t>(raw) - static_cast<std::uint32_t>(rhs.raw)));
    }
    constexpr Score operator-() const noexcept {
        return Score(static_cast<std::int32_t>(0u - static_cast<std::uint32_t>(raw)));
    }
    constexpr Score operator*(int k) const noexcept {
        return Score(static_cast<std::int32_t>(
            static_cast<std::uint32_t>(raw) * static_cast<std::uint32_t>(k)));
    }
    constexpr Score& operator+=(Score rhs) noexcept { *this = *this + rhs; return *this; }
    constexpr Score& operator-=(Score rhs) noexcept { *this = *this - rhs; return *this; }
    constexpr bool operator==(Score rhs) const noexcept { return raw == rhs.raw; }
    constexpr bool operator!=(Score rhs) const noexcept { return raw != rhs.raw; }
};
static_assert(sizeof(Score) == 4, "Packed Score must be 4 bytes");

constexpr Value mated_in(int ply) noexcept { return -VALUE_MATE + ply; }
constexpr Value mate_in(int ply) noexcept { return VALUE_MATE - ply; }

constexpr bool is_mate_score(Value v) noexcept {
    return v >= VALUE_MATE_IN_MAX_PLY || v <= VALUE_MATED_IN_MAX_PLY;
}

// Simple fixed-capacity stack list for zero-allocation move generation
struct MoveList {
    std::array<Move, MAX_MOVES> moves;
    int count = 0;

    void clear() noexcept { count = 0; }
    void push(Move m) noexcept {
        assert(count < MAX_MOVES);
        moves[static_cast<std::size_t>(count++)] = m;
    }
    int size() const noexcept { return count; }
    bool empty() const noexcept { return count == 0; }
    Move operator[](int idx) const noexcept { return moves[static_cast<std::size_t>(idx)]; }
    Move& operator[](int idx) noexcept { return moves[static_cast<std::size_t>(idx)]; }
    const Move* begin() const noexcept { return moves.data(); }
    const Move* end() const noexcept { return moves.data() + count; }
};

} // namespace muon

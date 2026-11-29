#pragma once

#include "bitboard.hpp"
#include "types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace muon {

inline constexpr const char* STARTPOS_FEN =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

struct UndoInfo {
    Key          key                 = 0ULL;
    Key          pawnKey             = 0ULL;
    Key          nonPawnKey[COLOR_NB]{0ULL, 0ULL};
    Key          minorKey            = 0ULL;
    Score        psqt{};
    int          phase               = 0;
    Piece        captured            = NO_PIECE;
    Square       epSquare            = SQ_NONE;
    std::uint8_t castling            = NO_CASTLING;
    std::uint8_t halfmoveClock       = 0;
    int          pliesFromNull       = 0;
};

class Position {
public:
    Position();

    bool set_fen(std::string_view fen) noexcept;
    void set_startpos() noexcept { set_fen(STARTPOS_FEN); }
    std::string to_fen() const;
    std::string pretty() const;

    // Accessors
    Color side_to_move() const noexcept { return stm_; }
    Key key() const noexcept { return key_; }
    Key pawn_key() const noexcept { return pawnKey_; }
    Key non_pawn_key(Color c) const noexcept { return nonPawnKey_[static_cast<std::size_t>(c)]; }
    Key minor_key() const noexcept { return minorKey_; }
    Score psqt_score() const noexcept { return psqt_; }
    int game_phase() const noexcept { return phase_; }
    Square ep_square() const noexcept { return epSquare_; }
    std::uint8_t castling_rights() const noexcept { return castling_; }
    int halfmove_clock() const noexcept { return static_cast<int>(halfmoveClock_); }
    int fullmove_number() const noexcept { return fullmoveNumber_; }
    int game_ply() const noexcept { return static_cast<int>(history_.size()); }

    Piece piece_on(Square s) const noexcept { return board_[static_cast<std::size_t>(s)]; }
    Bitboard occupied() const noexcept { return byType_[NO_PIECE_TYPE]; }
    Bitboard pieces(Color c) const noexcept { return byColor_[static_cast<std::size_t>(c)]; }
    Bitboard pieces(PieceType pt) const noexcept { return byType_[static_cast<std::size_t>(pt)]; }
    Bitboard pieces(Color c, PieceType pt) const noexcept {
        return byColor_[static_cast<std::size_t>(c)] & byType_[static_cast<std::size_t>(pt)];
    }
    Bitboard pieces(PieceType pt1, PieceType pt2) const noexcept {
        return byType_[static_cast<std::size_t>(pt1)] | byType_[static_cast<std::size_t>(pt2)];
    }
    Bitboard pieces(Color c, PieceType pt1, PieceType pt2) const noexcept {
        return byColor_[static_cast<std::size_t>(c)] & pieces(pt1, pt2);
    }

    Square king_square(Color c) const noexcept {
        return bb::lsb(pieces(c, KING));
    }

    bool has_non_pawn_material(Color c) const noexcept {
        return (pieces(c) ^ pieces(c, PAWN) ^ pieces(c, KING)) != 0ULL;
    }

    int non_pawn_phase() const noexcept {
        return bb::popcount(pieces(KNIGHT)) * 1
             + bb::popcount(pieces(BISHOP)) * 1
             + bb::popcount(pieces(ROOK))   * 2
             + bb::popcount(pieces(QUEEN))  * 4;
    }

    int non_pawn_phase(Color c) const noexcept {
        return bb::popcount(pieces(c, KNIGHT)) * 1
             + bb::popcount(pieces(c, BISHOP)) * 1
             + bb::popcount(pieces(c, ROOK))   * 2
             + bb::popcount(pieces(c, QUEEN))  * 4;
    }

    // Attack queries
    bool is_square_attacked(Square sq, Color by) const noexcept;
    bool is_square_attacked(Square sq, Color by, Bitboard occ) const noexcept;
    Bitboard attackers_to(Square sq, Bitboard occ) const noexcept;
    bool in_check() const noexcept { return is_square_attacked(king_square(stm_), ~stm_); }
    bool in_check(Color c) const noexcept { return is_square_attacked(king_square(c), ~c); }
    bool gives_check(Move m) const noexcept;
    bool is_pseudo_legal(Move m) const noexcept;

    // Make/unmake move (returns false and leaves state untouched if move leaves king in check)
    bool make_move(Move m, UndoInfo& undo) noexcept;
    void unmake_move(Move m, const UndoInfo& undo) noexcept;

    // Make/unmake null move (for Null Move Pruning)
    void make_null_move(UndoInfo& undo) noexcept;
    void unmake_null_move(const UndoInfo& undo) noexcept;

    // Push a move permanently (used by UCI `position ... moves ...`)
    bool apply_uci_move(std::string_view uciMove);
    Move parse_uci_move(std::string_view uciMove) const;

    // FIDE draw conditions
    bool is_repetition(int searchPly) const noexcept;
    bool is_fifty_move_rule() const noexcept { return halfmoveClock_ >= 100; }
    bool is_insufficient_material() const noexcept;
    bool is_draw(int searchPly) const noexcept;

    // Recompute hash keys from scratch (debug integrity + set_fen)
    Key compute_key() const noexcept;
    Key compute_pawn_key() const noexcept;
    bool verify_integrity() const noexcept;

private:
    void clear() noexcept;
    void put_piece(Piece pc, Square s) noexcept;
    void remove_piece(Square s) noexcept;
    void move_piece(Square from, Square to) noexcept;

    std::array<Piece, SQUARE_NB> board_{};
    std::array<Bitboard, PIECE_TYPE_NB> byType_{};
    std::array<Bitboard, COLOR_NB> byColor_{};

    Color        stm_            = WHITE;
    Square       epSquare_       = SQ_NONE;
    std::uint8_t castling_       = NO_CASTLING;
    std::uint8_t halfmoveClock_  = 0;
    int          fullmoveNumber_ = 1;
    int          pliesFromNull_  = 0;

    Key   key_                  = 0ULL;
    Key   pawnKey_              = 0ULL;
    Key   nonPawnKey_[COLOR_NB]{0ULL, 0ULL};
    Key   minorKey_             = 0ULL;
    Score psqt_{};
    int   phase_                = 0;

    // Prior position Zobrist keys (excluding current position) for repetition detection
    std::vector<Key> history_;
};

} // namespace muon

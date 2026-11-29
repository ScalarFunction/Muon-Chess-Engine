#include "position.hpp"
#include "eval.hpp"
#include "movegen.hpp"
#include "zobrist.hpp"

#include <charconv>
#include <iomanip>
#include <sstream>

namespace muon {

namespace {

// Bitmask AND-ed into castling_ on every move's from and to square
constexpr std::array<std::uint8_t, SQUARE_NB> make_castling_mask() noexcept {
    std::array<std::uint8_t, SQUARE_NB> mask{};
    for (std::size_t i = 0; i < SQUARE_NB; ++i) mask[i] = ANY_CASTLING;
    mask[SQ_A1] &= static_cast<std::uint8_t>(~WHITE_OOO);
    mask[SQ_E1] &= static_cast<std::uint8_t>(~WHITE_CASTLE);
    mask[SQ_H1] &= static_cast<std::uint8_t>(~WHITE_OO);
    mask[SQ_A8] &= static_cast<std::uint8_t>(~BLACK_OOO);
    mask[SQ_E8] &= static_cast<std::uint8_t>(~BLACK_CASTLE);
    mask[SQ_H8] &= static_cast<std::uint8_t>(~BLACK_OO);
    return mask;
}

inline constexpr auto CASTLING_MASK = make_castling_mask();

char piece_to_char(Piece pc) noexcept {
    switch (pc) {
        case W_PAWN:   return 'P';
        case W_KNIGHT: return 'N';
        case W_BISHOP: return 'B';
        case W_ROOK:   return 'R';
        case W_QUEEN:  return 'Q';
        case W_KING:   return 'K';
        case B_PAWN:   return 'p';
        case B_KNIGHT: return 'n';
        case B_BISHOP: return 'b';
        case B_ROOK:   return 'r';
        case B_QUEEN:  return 'q';
        case B_KING:   return 'k';
        default:       return '.';
    }
}

Piece char_to_piece(char ch) noexcept {
    switch (ch) {
        case 'P': return W_PAWN;
        case 'N': return W_KNIGHT;
        case 'B': return W_BISHOP;
        case 'R': return W_ROOK;
        case 'Q': return W_QUEEN;
        case 'K': return W_KING;
        case 'p': return B_PAWN;
        case 'n': return B_KNIGHT;
        case 'b': return B_BISHOP;
        case 'r': return B_ROOK;
        case 'q': return B_QUEEN;
        case 'k': return B_KING;
        default:  return NO_PIECE;
    }
}

std::string_view next_token(std::string_view& sv) noexcept {
    while (!sv.empty() && sv.front() == ' ') sv.remove_prefix(1);
    std::size_t pos = 0;
    while (pos < sv.size() && sv[pos] != ' ') ++pos;
    std::string_view tok = sv.substr(0, pos);
    sv.remove_prefix(pos);
    return tok;
}

} // namespace

Position::Position() {
    history_.reserve(1024);
    set_startpos();
}

void Position::clear() noexcept {
    board_.fill(NO_PIECE);
    byType_.fill(0ULL);
    byColor_.fill(0ULL);
    stm_ = WHITE;
    epSquare_ = SQ_NONE;
    castling_ = NO_CASTLING;
    halfmoveClock_ = 0;
    fullmoveNumber_ = 1;
    pliesFromNull_ = 0;
    key_ = 0ULL;
    pawnKey_ = 0ULL;
    nonPawnKey_[WHITE] = 0ULL;
    nonPawnKey_[BLACK] = 0ULL;
    minorKey_ = 0ULL;
    psqt_ = Score{};
    phase_ = 0;
    history_.clear();
}

void Position::put_piece(Piece pc, Square s) noexcept {
    const Bitboard b = bb::square_bb(s);
    const Color c = color_of(pc);
    const PieceType pt = type_of(pc);
    const auto pci = static_cast<std::size_t>(pc);
    const auto sqi = static_cast<std::size_t>(s);
    const auto pti = static_cast<std::size_t>(pt);
    board_[sqi] = pc;
    byType_[NO_PIECE_TYPE] |= b;
    byType_[pti] |= b;
    byColor_[static_cast<std::size_t>(c)] |= b;
    const Key zk = zobrist::psq[pci][sqi];
    key_ ^= zk;
    if (pt == PAWN) {
        pawnKey_ ^= zk;
    } else {
        nonPawnKey_[static_cast<std::size_t>(c)] ^= zk;
        if (pt == KNIGHT || pt == BISHOP || pt == KING) {
            minorKey_ ^= zk;
        }
    }
    psqt_  += eval::PSQT_TABLE[pci][sqi];
    phase_ += eval::PHASE_INC[pti];
}

void Position::remove_piece(Square s) noexcept {
    const Piece pc = board_[static_cast<std::size_t>(s)];
    assert(pc != NO_PIECE);
    const Bitboard b = bb::square_bb(s);
    const Color c = color_of(pc);
    const PieceType pt = type_of(pc);
    const auto pci = static_cast<std::size_t>(pc);
    const auto sqi = static_cast<std::size_t>(s);
    const auto pti = static_cast<std::size_t>(pt);
    board_[sqi] = NO_PIECE;
    byType_[NO_PIECE_TYPE] ^= b;
    byType_[pti] ^= b;
    byColor_[static_cast<std::size_t>(c)] ^= b;
    const Key zk = zobrist::psq[pci][sqi];
    key_ ^= zk;
    if (pt == PAWN) {
        pawnKey_ ^= zk;
    } else {
        nonPawnKey_[static_cast<std::size_t>(c)] ^= zk;
        if (pt == KNIGHT || pt == BISHOP || pt == KING) {
            minorKey_ ^= zk;
        }
    }
    psqt_  -= eval::PSQT_TABLE[pci][sqi];
    phase_ -= eval::PHASE_INC[pti];
}

void Position::move_piece(Square from, Square to) noexcept {
    const Piece pc = board_[static_cast<std::size_t>(from)];
    assert(pc != NO_PIECE && board_[static_cast<std::size_t>(to)] == NO_PIECE);
    const Bitboard fromTo = bb::square_bb(from) | bb::square_bb(to);
    const Color c = color_of(pc);
    const PieceType pt = type_of(pc);
    const auto pci = static_cast<std::size_t>(pc);
    const auto fi  = static_cast<std::size_t>(from);
    const auto ti  = static_cast<std::size_t>(to);
    board_[fi] = NO_PIECE;
    board_[ti] = pc;
    byType_[NO_PIECE_TYPE] ^= fromTo;
    byType_[static_cast<std::size_t>(pt)] ^= fromTo;
    byColor_[static_cast<std::size_t>(c)] ^= fromTo;
    const Key delta = zobrist::psq[pci][fi] ^ zobrist::psq[pci][ti];
    key_ ^= delta;
    if (pt == PAWN) {
        pawnKey_ ^= delta;
    } else {
        nonPawnKey_[static_cast<std::size_t>(c)] ^= delta;
        if (pt == KNIGHT || pt == BISHOP || pt == KING) {
            minorKey_ ^= delta;
        }
    }
    psqt_ += eval::PSQT_TABLE[pci][ti] - eval::PSQT_TABLE[pci][fi];
}

bool Position::set_fen(std::string_view fen) noexcept {
    // Preserve prior valid position if incoming FEN is malformed or illegal
    const bool hadValidState = (bb::popcount(pieces(WHITE, KING)) == 1 &&
                                bb::popcount(pieces(BLACK, KING)) == 1);
    const Position backup = *this;
    auto rollback = [&]() noexcept -> bool {
        if (hadValidState) {
            *this = backup;
        } else {
            set_fen(STARTPOS_FEN);
        }
        return false;
    };

    clear();

    const std::string_view placement = next_token(fen);
    if (placement.empty()) return rollback();

    int rank = 7;
    int file = 0;
    for (char ch : placement) {
        if (ch == '/') {
            if (file != 8 || rank == 0) return rollback();
            --rank;
            file = 0;
        } else if (ch >= '1' && ch <= '8') {
            file += (ch - '0');
            if (file > 8) return rollback();
        } else {
            const Piece pc = char_to_piece(ch);
            if (pc == NO_PIECE || file >= 8) return rollback();
            put_piece(pc, make_square(file, rank));
            ++file;
        }
    }
    if (rank != 0 || file != 8) return rollback();
    if (bb::popcount(pieces(WHITE, KING)) != 1 || bb::popcount(pieces(BLACK, KING)) != 1) {
        return rollback();
    }
    // Reject pawns on 1st or 8th rank (prevents off-board shift UB)
    if ((pieces(PAWN) & (bb::RANK_1 | bb::RANK_8)) != 0ULL) {
        return rollback();
    }

    // Side to move
    const std::string_view sideTok = next_token(fen);
    if (sideTok == "w") {
        stm_ = WHITE;
    } else if (sideTok == "b") {
        stm_ = BLACK;
        key_ ^= zobrist::side;
    } else {
        return rollback();
    }

    // Reject illegal FIDE positions where the side NOT to move is already in check
    if (in_check(~stm_)) {
        return rollback();
    }

    // Castling availability (sanitized against actual king/rook squares to prevent UB on malformed FENs)
    const std::string_view castleTok = next_token(fen);
    if (!castleTok.empty() && castleTok != "-") {
        for (char ch : castleTok) {
            switch (ch) {
                case 'K': castling_ |= WHITE_OO;  break;
                case 'Q': castling_ |= WHITE_OOO; break;
                case 'k': castling_ |= BLACK_OO;  break;
                case 'q': castling_ |= BLACK_OOO; break;
                default: return rollback();
            }
        }
    }
    if (piece_on(SQ_E1) != W_KING) castling_ = static_cast<std::uint8_t>(castling_ & ~WHITE_CASTLE);
    if (piece_on(SQ_H1) != W_ROOK) castling_ = static_cast<std::uint8_t>(castling_ & ~WHITE_OO);
    if (piece_on(SQ_A1) != W_ROOK) castling_ = static_cast<std::uint8_t>(castling_ & ~WHITE_OOO);
    if (piece_on(SQ_E8) != B_KING) castling_ = static_cast<std::uint8_t>(castling_ & ~BLACK_CASTLE);
    if (piece_on(SQ_H8) != B_ROOK) castling_ = static_cast<std::uint8_t>(castling_ & ~BLACK_OO);
    if (piece_on(SQ_A8) != B_ROOK) castling_ = static_cast<std::uint8_t>(castling_ & ~BLACK_OOO);
    key_ ^= zobrist::castling[castling_];

    // En passant square (FIDE Art. 9.2: only retain & hash when an enemy pawn attacks epSquare)
    const std::string_view epTok = next_token(fen);
    if (epTok.size() == 2 && epTok[0] >= 'a' && epTok[0] <= 'h' &&
        ((stm_ == WHITE && epTok[1] == '6') || (stm_ == BLACK && epTok[1] == '3'))) {
        const Square epCand = make_square(epTok[0] - 'a', epTok[1] - '1');
        if ((bb::pawn_attacks(~stm_, epCand) & pieces(stm_, PAWN)) != 0ULL) {
            epSquare_ = epCand;
            key_ ^= zobrist::enPassant[static_cast<std::size_t>(file_of(epSquare_))];
        }
    } else if (!epTok.empty() && epTok != "-") {
        return rollback();
    }

    // Optional halfmove clock & fullmove number
    const std::string_view hmcTok = next_token(fen);
    if (!hmcTok.empty()) {
        int val = 0;
        const auto res = std::from_chars(hmcTok.data(), hmcTok.data() + hmcTok.size(), val);
        if (res.ec == std::errc{} && val >= 0) {
            halfmoveClock_ = static_cast<std::uint8_t>(std::min(val, 255));
        }
    }

    const std::string_view fmnTok = next_token(fen);
    if (!fmnTok.empty()) {
        int val = 1;
        const auto res = std::from_chars(fmnTok.data(), fmnTok.data() + fmnTok.size(), val);
        if (res.ec == std::errc{} && val >= 1) {
            fullmoveNumber_ = val;
        }
    }

    assert(verify_integrity());
    return true;
}

std::string Position::to_fen() const {
    std::string out;
    out.reserve(92);

    for (int r = 7; r >= 0; --r) {
        int empty = 0;
        for (int f = 0; f < 8; ++f) {
            const Piece pc = board_[static_cast<std::size_t>(make_square(f, r))];
            if (pc == NO_PIECE) {
                ++empty;
            } else {
                if (empty > 0) {
                    out.push_back(static_cast<char>('0' + empty));
                    empty = 0;
                }
                out.push_back(piece_to_char(pc));
            }
        }
        if (empty > 0) out.push_back(static_cast<char>('0' + empty));
        if (r > 0) out.push_back('/');
    }

    out += (stm_ == WHITE) ? " w " : " b ";

    if (castling_ == NO_CASTLING) {
        out.push_back('-');
    } else {
        if (castling_ & WHITE_OO)  out.push_back('K');
        if (castling_ & WHITE_OOO) out.push_back('Q');
        if (castling_ & BLACK_OO)  out.push_back('k');
        if (castling_ & BLACK_OOO) out.push_back('q');
    }

    out.push_back(' ');
    out += square_to_string(epSquare_);
    out.push_back(' ');
    out += std::to_string(static_cast<int>(halfmoveClock_));
    out.push_back(' ');
    out += std::to_string(fullmoveNumber_);
    return out;
}

std::string Position::pretty() const {
    std::ostringstream os;
    os << "\n +---+---+---+---+---+---+---+---+\n";
    for (int r = 7; r >= 0; --r) {
        os << ' ';
        for (int f = 0; f < 8; ++f) {
            const Piece pc = board_[static_cast<std::size_t>(make_square(f, r))];
            os << "| " << (pc == NO_PIECE ? ' ' : piece_to_char(pc)) << ' ';
        }
        os << "| " << (r + 1) << "\n +---+---+---+---+---+---+---+---+\n";
    }
    os << "   a   b   c   d   e   f   g   h\n\n";
    os << "FEN:      " << to_fen() << "\n";
    os << "Key:      0x" << std::hex << std::uppercase << std::setw(16) << std::setfill('0') << key_
       << std::dec << "\n";
    os << "PawnKey:  0x" << std::hex << std::uppercase << std::setw(16) << std::setfill('0') << pawnKey_
       << std::dec << "\n";
    os << "InCheck:  " << (in_check() ? "yes" : "no") << "\n";
    return os.str();
}

bool Position::is_square_attacked(Square sq, Color by, Bitboard occ) const noexcept {
    // Check pieces in ascending compute cost order
    if (bb::pawn_attacks(~by, sq) & pieces(by, PAWN)) return true;
    if (bb::knight_attacks(sq) & pieces(by, KNIGHT)) return true;
    if (bb::king_attacks(sq) & pieces(by, KING)) return true;

    const Bitboard bq = pieces(by, BISHOP, QUEEN);
    if (bq && (bb::bishop_attacks(sq, occ) & bq)) return true;

    const Bitboard rq = pieces(by, ROOK, QUEEN);
    if (rq && (bb::rook_attacks(sq, occ) & rq)) return true;

    return false;
}

bool Position::is_square_attacked(Square sq, Color by) const noexcept {
    return is_square_attacked(sq, by, occupied());
}

Bitboard Position::attackers_to(Square sq, Bitboard occ) const noexcept {
    return (bb::pawn_attacks(BLACK, sq) & pieces(WHITE, PAWN))
         | (bb::pawn_attacks(WHITE, sq) & pieces(BLACK, PAWN))
         | (bb::knight_attacks(sq)      & pieces(KNIGHT))
         | (bb::king_attacks(sq)        & pieces(KING))
         | (bb::bishop_attacks(sq, occ) & pieces(BISHOP, QUEEN))
         | (bb::rook_attacks(sq, occ)   & pieces(ROOK, QUEEN));
}

bool Position::gives_check(Move m) const noexcept {
    const Color    us   = stm_;
    const Color    them = ~us;
    const Square   ksq  = king_square(them);
    const Square   from = move_from(m);
    const Square   to   = move_to(m);
    const MoveFlag flag = move_flag(m);
    const Bitboard toBB = bb::square_bb(to);
    const Bitboard kBB  = bb::square_bb(ksq);

    if (flag == MF_CASTLE_K || flag == MF_CASTLE_Q) {
        const Square rFrom = (flag == MF_CASTLE_K) ? (us == WHITE ? SQ_H1 : SQ_H8)
                                                   : (us == WHITE ? SQ_A1 : SQ_A8);
        const Square rTo   = (flag == MF_CASTLE_K) ? (us == WHITE ? SQ_F1 : SQ_F8)
                                                   : (us == WHITE ? SQ_D1 : SQ_D8);
        if (bb::line_bb(ksq, rTo) == 0ULL) return false;
        const Bitboard occ = occupied() ^ bb::square_bb(from) ^ toBB
                           ^ bb::square_bb(rFrom) ^ bb::square_bb(rTo);
        return (bb::rook_attacks(rTo, occ) & kBB) != 0ULL;
    }

    const Bitboard notFrom = ~bb::square_bb(from);

    if (flag == MF_EN_PASSANT) {
        if (bb::pawn_attacks(them, ksq) & toBB) return true;
        const Square capSq = static_cast<Square>(static_cast<int>(to) - pawn_push(us));
        const Bitboard occ = (occupied() ^ bb::square_bb(from) ^ bb::square_bb(capSq)) | toBB;
        const Bitboard bq  = pieces(us, BISHOP, QUEEN) & notFrom;
        const Bitboard rq  = pieces(us, ROOK, QUEEN)   & notFrom;
        return (bq && (bb::bishop_attacks(ksq, occ) & bq))
            || (rq && (bb::rook_attacks(ksq, occ)   & rq));
    }

    const Bitboard occ = (occupied() ^ bb::square_bb(from)) | toBB;
    const PieceType pt = is_promotion(m) ? promo_piece(m) : type_of(piece_on(from));

    // 1. Direct check from destination square
    switch (pt) {
        case PAWN:
            if (bb::pawn_attacks(them, ksq) & toBB) return true;
            break;
        case KNIGHT:
            if (bb::knight_attacks(ksq) & toBB) return true;
            break;
        case BISHOP:
            if (bb::line_bb(ksq, to) && (bb::bishop_attacks(ksq, occ) & toBB)) return true;
            break;
        case ROOK:
            if (bb::line_bb(ksq, to) && (bb::rook_attacks(ksq, occ) & toBB)) return true;
            break;
        case QUEEN:
            if (bb::line_bb(ksq, to) && (bb::queen_attacks(ksq, occ) & toBB)) return true;
            break;
        default:
            break;
    }

    // 2. Discovered check through vacated origin square
    const Bitboard ray = bb::line_bb(ksq, from);
    if (ray != 0ULL && (ray & toBB) == 0ULL) {
        const Bitboard bq = pieces(us, BISHOP, QUEEN) & notFrom;
        if (bq && (bb::bishop_attacks(ksq, occ) & bq)) return true;
        const Bitboard rq = pieces(us, ROOK, QUEEN) & notFrom;
        if (rq && (bb::rook_attacks(ksq, occ) & rq)) return true;
    }

    return false;
}

bool Position::is_pseudo_legal(Move m) const noexcept {
    if (m == MOVE_NONE) return false;

    const Square   from   = move_from(m);
    const Square   to     = move_to(m);
    const MoveFlag flag   = move_flag(m);
    const Color    us     = stm_;
    const Color    them   = ~us;
    const Piece    moved  = board_[static_cast<std::size_t>(from)];

    if (moved == NO_PIECE || color_of(moved) != us) return false;

    const PieceType pt     = type_of(moved);
    const Piece     target = board_[static_cast<std::size_t>(to)];
    const Bitboard  occ    = occupied();

    if (flag == MF_EN_PASSANT) {
        if (pt != PAWN || to != epSquare_ || target != NO_PIECE) return false;
        if ((bb::pawn_attacks(them, to) & bb::square_bb(from)) == 0ULL) return false;
        const Square capSq = static_cast<Square>(static_cast<int>(to) - pawn_push(us));
        return board_[static_cast<std::size_t>(capSq)] == make_piece(them, PAWN);
    }

    if (flag == MF_CASTLE_K) {
        if (pt != KING) return false;
        if (us == WHITE) {
            return from == SQ_E1 && to == SQ_G1 && (castling_ & WHITE_OO) != 0
                && !(occ & (bb::square_bb(SQ_F1) | bb::square_bb(SQ_G1)))
                && !is_square_attacked(SQ_E1, BLACK, occ)
                && !is_square_attacked(SQ_F1, BLACK, occ)
                && !is_square_attacked(SQ_G1, BLACK, occ);
        }
        return from == SQ_E8 && to == SQ_G8 && (castling_ & BLACK_OO) != 0
            && !(occ & (bb::square_bb(SQ_F8) | bb::square_bb(SQ_G8)))
            && !is_square_attacked(SQ_E8, WHITE, occ)
            && !is_square_attacked(SQ_F8, WHITE, occ)
            && !is_square_attacked(SQ_G8, WHITE, occ);
    }

    if (flag == MF_CASTLE_Q) {
        if (pt != KING) return false;
        if (us == WHITE) {
            return from == SQ_E1 && to == SQ_C1 && (castling_ & WHITE_OOO) != 0
                && !(occ & (bb::square_bb(SQ_B1) | bb::square_bb(SQ_C1) | bb::square_bb(SQ_D1)))
                && !is_square_attacked(SQ_E1, BLACK, occ)
                && !is_square_attacked(SQ_D1, BLACK, occ)
                && !is_square_attacked(SQ_C1, BLACK, occ);
        }
        return from == SQ_E8 && to == SQ_C8 && (castling_ & BLACK_OOO) != 0
            && !(occ & (bb::square_bb(SQ_B8) | bb::square_bb(SQ_C8) | bb::square_bb(SQ_D8)))
            && !is_square_attacked(SQ_E8, WHITE, occ)
            && !is_square_attacked(SQ_D8, WHITE, occ)
            && !is_square_attacked(SQ_C8, WHITE, occ);
    }

    if (is_capture(m)) {
        if (target == NO_PIECE || color_of(target) != them || type_of(target) == KING) return false;
    } else {
        if (target != NO_PIECE) return false;
    }

    if (pt == PAWN) {
        const int promoRank = (us == WHITE) ? 6 : 1;
        const int startRank = (us == WHITE) ? 1 : 6;
        const int push      = pawn_push(us);

        if (is_promotion(m)) {
            if (rank_of(from) != promoRank) return false;
        } else {
            if (rank_of(from) == promoRank) return false;
        }

        if (is_capture(m)) {
            return (bb::pawn_attacks(us, from) & bb::square_bb(to)) != 0ULL;
        }
        if (flag == MF_DOUBLE_PUSH) {
            if (rank_of(from) != startRank) return false;
            const int mid = static_cast<int>(from) + push;
            return static_cast<int>(to) == mid + push
                && board_[static_cast<std::size_t>(mid)] == NO_PIECE;
        }
        return static_cast<int>(to) == static_cast<int>(from) + push;
    }

    // Non-pawn piece: only standard quiet or capture flags are valid
    if (flag != MF_QUIET && flag != MF_CAPTURE) return false;
    return (bb::attacks_bb(pt, from, occ) & bb::square_bb(to)) != 0ULL;
}

bool Position::make_move(Move m, UndoInfo& undo) noexcept {
    const Square from = move_from(m);
    const Square to   = move_to(m);
    const MoveFlag flag = move_flag(m);
    const Color us = stm_;
    const Color them = ~us;
    const Piece moved = board_[static_cast<std::size_t>(from)];
    assert(moved != NO_PIECE && color_of(moved) == us);

    // Save irreversible state
    undo.key               = key_;
    undo.pawnKey           = pawnKey_;
    undo.nonPawnKey[WHITE] = nonPawnKey_[WHITE];
    undo.nonPawnKey[BLACK] = nonPawnKey_[BLACK];
    undo.minorKey          = minorKey_;
    undo.psqt              = psqt_;
    undo.phase             = phase_;
    undo.captured          = NO_PIECE;
    undo.epSquare          = epSquare_;
    undo.castling          = castling_;
    undo.halfmoveClock     = halfmoveClock_;
    undo.pliesFromNull     = pliesFromNull_;

    // Push pre-move hash into repetition stack
    history_.push_back(key_);

    // Clear previous en passant hash contribution
    if (epSquare_ != SQ_NONE) {
        key_ ^= zobrist::enPassant[static_cast<std::size_t>(file_of(epSquare_))];
        epSquare_ = SQ_NONE;
    }

    // Increment clocks (reset below on pawn move or capture)
    ++halfmoveClock_;
    ++pliesFromNull_;
    if (us == BLACK) ++fullmoveNumber_;

    if (flag == MF_EN_PASSANT) {
        const Square capSq = static_cast<Square>(static_cast<int>(to) - pawn_push(us));
        undo.captured = board_[static_cast<std::size_t>(capSq)];
        assert(type_of(undo.captured) == PAWN && color_of(undo.captured) == them);
        remove_piece(capSq);
        move_piece(from, to);
        halfmoveClock_ = 0;
    } else if (is_capture(m)) {
        undo.captured = board_[static_cast<std::size_t>(to)];
        assert(undo.captured != NO_PIECE && color_of(undo.captured) == them && type_of(undo.captured) != KING);
        remove_piece(to);
        if (is_promotion(m)) {
            remove_piece(from);
            put_piece(make_piece(us, promo_piece(m)), to);
        } else {
            move_piece(from, to);
        }
        halfmoveClock_ = 0;
    } else if (is_promotion(m)) {
        remove_piece(from);
        put_piece(make_piece(us, promo_piece(m)), to);
        halfmoveClock_ = 0;
    } else if (flag == MF_CASTLE_K) {
        move_piece(from, to);
        if (us == WHITE) move_piece(SQ_H1, SQ_F1);
        else             move_piece(SQ_H8, SQ_F8);
    } else if (flag == MF_CASTLE_Q) {
        move_piece(from, to);
        if (us == WHITE) move_piece(SQ_A1, SQ_D1);
        else             move_piece(SQ_A8, SQ_D8);
    } else {
        move_piece(from, to);
        if (type_of(moved) == PAWN) {
            halfmoveClock_ = 0;
            if (flag == MF_DOUBLE_PUSH) {
                const Square epCand = static_cast<Square>(static_cast<int>(from) + pawn_push(us));
                // Only set & hash en passant when an enemy pawn attacks epCand (FIDE 9.2 repetition accuracy)
                if ((bb::pawn_attacks(us, epCand) & pieces(them, PAWN)) != 0ULL) {
                    epSquare_ = epCand;
                    key_ ^= zobrist::enPassant[static_cast<std::size_t>(file_of(epSquare_))];
                }
            }
        }
    }

    // Update castling rights incrementally
    const std::uint8_t newCastling = static_cast<std::uint8_t>(
        castling_ & CASTLING_MASK[static_cast<std::size_t>(from)]
                  & CASTLING_MASK[static_cast<std::size_t>(to)]);
    if (newCastling != castling_) {
        key_ ^= zobrist::castling[castling_];
        castling_ = newCastling;
        key_ ^= zobrist::castling[castling_];
    }

    // Switch side to move
    stm_ = them;
    key_ ^= zobrist::side;

    // Verify own king is not left in check
    if (is_square_attacked(king_square(us), them)) {
        unmake_move(m, undo);
        return false;
    }

#ifdef MUON_DEBUG
    assert(verify_integrity());
#endif
    return true;
}

void Position::unmake_move(Move m, const UndoInfo& undo) noexcept {
    stm_ = ~stm_;
    const Color us = stm_;
    if (us == BLACK) --fullmoveNumber_;

    const Square from = move_from(m);
    const Square to   = move_to(m);
    const MoveFlag flag = move_flag(m);

    if (flag == MF_EN_PASSANT) {
        move_piece(to, from);
        const Square capSq = static_cast<Square>(static_cast<int>(to) - pawn_push(us));
        put_piece(undo.captured, capSq);
    } else if (is_promotion(m)) {
        remove_piece(to);
        put_piece(make_piece(us, PAWN), from);
        if (undo.captured != NO_PIECE) {
            put_piece(undo.captured, to);
        }
    } else if (flag == MF_CASTLE_K) {
        move_piece(to, from);
        if (us == WHITE) move_piece(SQ_F1, SQ_H1);
        else             move_piece(SQ_F8, SQ_H8);
    } else if (flag == MF_CASTLE_Q) {
        move_piece(to, from);
        if (us == WHITE) move_piece(SQ_D1, SQ_A1);
        else             move_piece(SQ_D8, SQ_A8);
    } else {
        move_piece(to, from);
        if (undo.captured != NO_PIECE) {
            put_piece(undo.captured, to);
        }
    }

    // Restore exact saved irreversible metadata & hashes
    epSquare_          = undo.epSquare;
    castling_          = undo.castling;
    halfmoveClock_     = undo.halfmoveClock;
    pliesFromNull_     = undo.pliesFromNull;
    key_               = undo.key;
    pawnKey_           = undo.pawnKey;
    nonPawnKey_[WHITE] = undo.nonPawnKey[WHITE];
    nonPawnKey_[BLACK] = undo.nonPawnKey[BLACK];
    minorKey_          = undo.minorKey;
    psqt_              = undo.psqt;
    phase_             = undo.phase;
    history_.pop_back();
}

void Position::make_null_move(UndoInfo& undo) noexcept {
    assert(!in_check());
    undo.key           = key_;
    undo.pawnKey       = pawnKey_;
    undo.captured      = NO_PIECE;
    undo.epSquare      = epSquare_;
    undo.castling      = castling_;
    undo.halfmoveClock = halfmoveClock_;
    undo.pliesFromNull = pliesFromNull_;

    history_.push_back(key_);

    if (epSquare_ != SQ_NONE) {
        key_ ^= zobrist::enPassant[static_cast<std::size_t>(file_of(epSquare_))];
        epSquare_ = SQ_NONE;
    }

    stm_ = ~stm_;
    key_ ^= zobrist::side;
    pliesFromNull_ = 0;
    // Note: halfmoveClock_ intentionally unchanged for null-move probe
}

void Position::unmake_null_move(const UndoInfo& undo) noexcept {
    stm_           = ~stm_;
    epSquare_      = undo.epSquare;
    castling_      = undo.castling;
    halfmoveClock_ = undo.halfmoveClock;
    pliesFromNull_ = undo.pliesFromNull;
    key_           = undo.key;
    pawnKey_       = undo.pawnKey;
    history_.pop_back();
}

Move Position::parse_uci_move(std::string_view uciMove) const {
    if (uciMove.size() < 4 || uciMove.size() > 5) return MOVE_NONE;
    const Square from = string_to_square(uciMove.data());
    const Square to   = string_to_square(uciMove.data() + 2);
    if (!is_ok(from) || !is_ok(to)) return MOVE_NONE;

    PieceType promo = NO_PIECE_TYPE;
    if (uciMove.size() == 5) {
        switch (uciMove[4]) {
            case 'n': case 'N': promo = KNIGHT; break;
            case 'b': case 'B': promo = BISHOP; break;
            case 'r': case 'R': promo = ROOK;   break;
            case 'q': case 'Q': promo = QUEEN;  break;
            default: return MOVE_NONE;
        }
    }

    MoveList list;
    movegen::generate_all(*this, list);
    Position copy = *this;
    for (Move m : list) {
        if (move_from(m) == from && move_to(m) == to) {
            if (is_promotion(m)) {
                if (promo_piece(m) != promo) continue;
            } else if (promo != NO_PIECE_TYPE) {
                continue;
            }
            UndoInfo u;
            if (copy.make_move(m, u)) {
                copy.unmake_move(m, u);
                return m;
            }
        }
    }
    return MOVE_NONE;
}

bool Position::apply_uci_move(std::string_view uciMove) {
    const Move m = parse_uci_move(uciMove);
    if (m == MOVE_NONE) return false;
    UndoInfo u;
    return make_move(m, u);
}

bool Position::is_repetition(int searchPly) const noexcept {
    const int histSize = static_cast<int>(history_.size());
    const int limit = std::min({static_cast<int>(halfmoveClock_), pliesFromNull_, histSize});
    if (limit < 2) return false;

    int seen = 0;
    // Compare every 2 plies back (identical side-to-move)
    for (int dist = 2; dist <= limit; dist += 2) {
        if (history_[static_cast<std::size_t>(histSize - dist)] == key_) {
            // Repeating the search root (dist == searchPly) or any node deeper in the
            // active search tree (dist < searchPly) proves a forced cycle / perpetual draw.
            // Across pre-root game history (dist > searchPly), require two prior occurrences (FIDE 3-fold).
            if (dist <= searchPly) return true;
            if (++seen >= 2) return true;
        }
    }
    return false;
}

bool Position::is_insufficient_material() const noexcept {
    // Any pawn, rook, or queen can force mate
    if (pieces(PAWN) | pieces(ROOK) | pieces(QUEEN)) return false;

    const int totalPieces = bb::popcount(occupied());
    // K vs K, K+minor vs K
    if (totalPieces <= 3) return true;

    // K+B vs K+B with same-colored bishops
    if (totalPieces == 4 && bb::popcount(pieces(WHITE, BISHOP)) == 1
                         && bb::popcount(pieces(BLACK, BISHOP)) == 1) {
        const Bitboard b = pieces(BISHOP);
        return (b & bb::DARK_SQUARES) == b || (b & bb::LIGHT_SQUARES) == b;
    }

    return false;
}

bool Position::is_draw(int searchPly) const noexcept {
    if (is_insufficient_material()) return true;
    if (is_repetition(searchPly)) return true;
    // Note: on exactly halfmoveClock_ == 100 in check, caller verifies no checkmate first
    if (halfmoveClock_ >= 100) {
        if (!in_check()) return true;
        MoveList list;
        movegen::generate_all(*this, list);
        // Check if at least one legal move escapes mate
        Position tmp = *this;
        for (Move m : list) {
            UndoInfo u;
            if (tmp.make_move(m, u)) {
                return true;
            }
        }
        return false; // Checkmate takes precedence over 50-move rule (FIDE 5.1.1 / 9.3)
    }
    return false;
}

Key Position::compute_key() const noexcept {
    Key k = 0ULL;
    for (int s = 0; s < SQUARE_NB; ++s) {
        const Piece pc = board_[static_cast<std::size_t>(s)];
        if (pc != NO_PIECE) {
            k ^= zobrist::psq[static_cast<std::size_t>(pc)][static_cast<std::size_t>(s)];
        }
    }
    k ^= zobrist::castling[castling_];
    if (epSquare_ != SQ_NONE) {
        k ^= zobrist::enPassant[static_cast<std::size_t>(file_of(epSquare_))];
    }
    if (stm_ == BLACK) k ^= zobrist::side;
    return k;
}

Key Position::compute_pawn_key() const noexcept {
    Key k = 0ULL;
    Bitboard wp = pieces(WHITE, PAWN);
    while (wp) {
        const Square s = bb::pop_lsb(wp);
        k ^= zobrist::psq[W_PAWN][static_cast<std::size_t>(s)];
    }
    Bitboard bp = pieces(BLACK, PAWN);
    while (bp) {
        const Square s = bb::pop_lsb(bp);
        k ^= zobrist::psq[B_PAWN][static_cast<std::size_t>(s)];
    }
    return k;
}

bool Position::verify_integrity() const noexcept {
    if (key_ != compute_key()) return false;
    if (pawnKey_ != compute_pawn_key()) return false;
    if ((byColor_[WHITE] & byColor_[BLACK]) != 0ULL) return false;
    if ((byColor_[WHITE] | byColor_[BLACK]) != byType_[NO_PIECE_TYPE]) return false;

    Bitboard combined = 0ULL;
    for (int pt = PAWN; pt <= KING; ++pt) {
        const Bitboard b = byType_[static_cast<std::size_t>(pt)];
        if (combined & b) return false;
        combined |= b;
    }
    if (combined != byType_[NO_PIECE_TYPE]) return false;

    Key npk[COLOR_NB]{0ULL, 0ULL};
    Key mk = 0ULL;
    Score ps{};
    int ph = 0;
    for (int s = 0; s < SQUARE_NB; ++s) {
        const Piece pc = board_[static_cast<std::size_t>(s)];
        const Bitboard b = bb::square_bb(static_cast<Square>(s));
        if (pc == NO_PIECE) {
            if (byType_[NO_PIECE_TYPE] & b) return false;
        } else {
            const Color c = color_of(pc);
            const PieceType pt = type_of(pc);
            if (!(pieces(c, pt) & b)) return false;
            const Key zk = zobrist::psq[static_cast<std::size_t>(pc)][static_cast<std::size_t>(s)];
            if (pt != PAWN) {
                npk[static_cast<std::size_t>(c)] ^= zk;
                if (pt == KNIGHT || pt == BISHOP || pt == KING) mk ^= zk;
            }
            ps += eval::PSQT_TABLE[static_cast<std::size_t>(pc)][static_cast<std::size_t>(s)];
            ph += eval::PHASE_INC[static_cast<std::size_t>(pt)];
        }
    }
    if (nonPawnKey_[WHITE] != npk[WHITE] || nonPawnKey_[BLACK] != npk[BLACK]) return false;
    if (minorKey_ != mk) return false;
    if (psqt_.mg != ps.mg || psqt_.eg != ps.eg) return false;
    if (phase_ != ph) return false;
    return true;
}

} // namespace muon

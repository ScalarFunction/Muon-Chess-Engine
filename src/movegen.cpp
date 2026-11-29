#include "movegen.hpp"

#include <chrono>
#include <iomanip>
#include <iostream>

namespace muon::movegen {

namespace {

inline void push_promotions(MoveList& list, Square from, Square to, bool isCap) noexcept {
    if (isCap) {
        list.push(make_move(from, to, MF_PROMO_CAP_Q));
        list.push(make_move(from, to, MF_PROMO_CAP_R));
        list.push(make_move(from, to, MF_PROMO_CAP_B));
        list.push(make_move(from, to, MF_PROMO_CAP_N));
    } else {
        list.push(make_move(from, to, MF_PROMO_Q));
        list.push(make_move(from, to, MF_PROMO_R));
        list.push(make_move(from, to, MF_PROMO_B));
        list.push(make_move(from, to, MF_PROMO_N));
    }
}

template<Color Us, GenMode Mode>
void generate_pawns(const Position& pos, MoveList& list) noexcept {
    constexpr Color    Them       = ~Us;
    constexpr Bitboard Rank3BB    = (Us == WHITE) ? bb::RANK_3 : bb::RANK_6;
    constexpr Bitboard Rank7BB    = (Us == WHITE) ? bb::RANK_7 : bb::RANK_2;
    constexpr int      Up         = (Us == WHITE) ? 8  : -8;
    constexpr int      UpRight    = (Us == WHITE) ? 9  : -7;
    constexpr int      UpLeft     = (Us == WHITE) ? 7  : -9;
    constexpr bool     QuietStage = (Mode == GenMode::ALL || Mode == GenMode::QUIETS);
    constexpr bool     NoisyStage = (Mode == GenMode::ALL || Mode == GenMode::NOISY || Mode == GenMode::CAPTURES);
    constexpr bool     FullPromo  = (Mode == GenMode::ALL || Mode == GenMode::NOISY);

    const Bitboard empty   = ~pos.occupied();
    const Bitboard enemies = pos.pieces(Them);
    const Bitboard pawns   = pos.pieces(Us, PAWN);

    const Bitboard promoPawns    = pawns & Rank7BB;
    const Bitboard nonPromoPawns = pawns & ~Rank7BB;

    auto shift_up = [](Bitboard b) constexpr noexcept -> Bitboard {
        return (Us == WHITE) ? bb::shift_north(b) : bb::shift_south(b);
    };
    auto shift_ur = [](Bitboard b) constexpr noexcept -> Bitboard {
        return (Us == WHITE) ? bb::shift_ne(b) : bb::shift_se(b);
    };
    auto shift_ul = [](Bitboard b) constexpr noexcept -> Bitboard {
        return (Us == WHITE) ? bb::shift_nw(b) : bb::shift_sw(b);
    };

    if constexpr (QuietStage) {
        Bitboard single = shift_up(nonPromoPawns) & empty;
        Bitboard dbl    = shift_up(single & Rank3BB) & empty;

        while (single) {
            const Square to = bb::pop_lsb(single);
            list.push(make_move(static_cast<Square>(static_cast<int>(to) - Up), to, MF_QUIET));
        }
        while (dbl) {
            const Square to = bb::pop_lsb(dbl);
            list.push(make_move(static_cast<Square>(static_cast<int>(to) - 2 * Up), to, MF_DOUBLE_PUSH));
        }
    }

    if constexpr (NoisyStage) {
        Bitboard capR = shift_ur(nonPromoPawns) & enemies;
        Bitboard capL = shift_ul(nonPromoPawns) & enemies;
        while (capR) {
            const Square to = bb::pop_lsb(capR);
            list.push(make_move(static_cast<Square>(static_cast<int>(to) - UpRight), to, MF_CAPTURE));
        }
        while (capL) {
            const Square to = bb::pop_lsb(capL);
            list.push(make_move(static_cast<Square>(static_cast<int>(to) - UpLeft), to, MF_CAPTURE));
        }

        if (promoPawns) {
            Bitboard pushPromo = shift_up(promoPawns) & empty;
            Bitboard capRPromo = shift_ur(promoPawns) & enemies;
            Bitboard capLPromo = shift_ul(promoPawns) & enemies;

            while (pushPromo) {
                const Square to = bb::pop_lsb(pushPromo);
                const Square from = static_cast<Square>(static_cast<int>(to) - Up);
                if constexpr (FullPromo) {
                    push_promotions(list, from, to, false);
                } else {
                    list.push(make_move(from, to, MF_PROMO_Q));
                    list.push(make_move(from, to, MF_PROMO_N));
                }
            }
            while (capRPromo) {
                const Square to = bb::pop_lsb(capRPromo);
                const Square from = static_cast<Square>(static_cast<int>(to) - UpRight);
                if constexpr (FullPromo) {
                    push_promotions(list, from, to, true);
                } else {
                    list.push(make_move(from, to, MF_PROMO_CAP_Q));
                    list.push(make_move(from, to, MF_PROMO_CAP_N));
                }
            }
            while (capLPromo) {
                const Square to = bb::pop_lsb(capLPromo);
                const Square from = static_cast<Square>(static_cast<int>(to) - UpLeft);
                if constexpr (FullPromo) {
                    push_promotions(list, from, to, true);
                } else {
                    list.push(make_move(from, to, MF_PROMO_CAP_Q));
                    list.push(make_move(from, to, MF_PROMO_CAP_N));
                }
            }
        }

        const Square ep = pos.ep_square();
        if (ep != SQ_NONE) {
            Bitboard epAttackers = nonPromoPawns & bb::pawn_attacks(Them, ep);
            while (epAttackers) {
                const Square from = bb::pop_lsb(epAttackers);
                list.push(make_move(from, ep, MF_EN_PASSANT));
            }
        }
    }
}

template<Color Us, PieceType Pt, GenMode Mode>
void generate_piece_moves(const Position& pos, MoveList& list,
                          Bitboard occ, Bitboard targets, Bitboard enemies) noexcept {
    Bitboard pcs = pos.pieces(Us, Pt);
    while (pcs) {
        const Square from = bb::pop_lsb(pcs);
        Bitboard atk = bb::attacks_bb(Pt, from, occ) & targets;
        if constexpr (Mode == GenMode::CAPTURES || Mode == GenMode::NOISY) {
            while (atk) {
                const Square to = bb::pop_lsb(atk);
                list.push(make_move(from, to, MF_CAPTURE));
            }
        } else if constexpr (Mode == GenMode::QUIETS) {
            while (atk) {
                const Square to = bb::pop_lsb(atk);
                list.push(make_move(from, to, MF_QUIET));
            }
        } else {
            Bitboard caps = atk & enemies;
            Bitboard quiets = atk & ~enemies;
            while (caps) {
                list.push(make_move(from, bb::pop_lsb(caps), MF_CAPTURE));
            }
            while (quiets) {
                list.push(make_move(from, bb::pop_lsb(quiets), MF_QUIET));
            }
        }
    }
}

template<Color Us>
void generate_castling(const Position& pos, MoveList& list, Bitboard occ) noexcept {
    const std::uint8_t cr = pos.castling_rights();
    if constexpr (Us == WHITE) {
        if ((cr & WHITE_OO) && !(occ & (bb::square_bb(SQ_F1) | bb::square_bb(SQ_G1)))) {
            if (!pos.is_square_attacked(SQ_E1, BLACK, occ) &&
                !pos.is_square_attacked(SQ_F1, BLACK, occ) &&
                !pos.is_square_attacked(SQ_G1, BLACK, occ)) {
                list.push(make_move(SQ_E1, SQ_G1, MF_CASTLE_K));
            }
        }
        if ((cr & WHITE_OOO) && !(occ & (bb::square_bb(SQ_B1) | bb::square_bb(SQ_C1) | bb::square_bb(SQ_D1)))) {
            if (!pos.is_square_attacked(SQ_E1, BLACK, occ) &&
                !pos.is_square_attacked(SQ_D1, BLACK, occ) &&
                !pos.is_square_attacked(SQ_C1, BLACK, occ)) {
                list.push(make_move(SQ_E1, SQ_C1, MF_CASTLE_Q));
            }
        }
    } else {
        if ((cr & BLACK_OO) && !(occ & (bb::square_bb(SQ_F8) | bb::square_bb(SQ_G8)))) {
            if (!pos.is_square_attacked(SQ_E8, WHITE, occ) &&
                !pos.is_square_attacked(SQ_F8, WHITE, occ) &&
                !pos.is_square_attacked(SQ_G8, WHITE, occ)) {
                list.push(make_move(SQ_E8, SQ_G8, MF_CASTLE_K));
            }
        }
        if ((cr & BLACK_OOO) && !(occ & (bb::square_bb(SQ_B8) | bb::square_bb(SQ_C8) | bb::square_bb(SQ_D8)))) {
            if (!pos.is_square_attacked(SQ_E8, WHITE, occ) &&
                !pos.is_square_attacked(SQ_D8, WHITE, occ) &&
                !pos.is_square_attacked(SQ_C8, WHITE, occ)) {
                list.push(make_move(SQ_E8, SQ_C8, MF_CASTLE_Q));
            }
        }
    }
}

template<Color Us, GenMode Mode>
void generate_impl(const Position& pos, MoveList& list) noexcept {
    list.clear();
    const Bitboard occ     = pos.occupied();
    const Bitboard enemies = pos.pieces(~Us);
    constexpr bool TacticalTargets = (Mode == GenMode::CAPTURES || Mode == GenMode::NOISY);
    const Bitboard targets = TacticalTargets ? enemies
                           : (Mode == GenMode::QUIETS) ? ~occ
                           : ~pos.pieces(Us);

    generate_pawns<Us, Mode>(pos, list);
    generate_piece_moves<Us, KNIGHT, Mode>(pos, list, occ, targets, enemies);
    generate_piece_moves<Us, BISHOP, Mode>(pos, list, occ, targets, enemies);
    generate_piece_moves<Us, ROOK,   Mode>(pos, list, occ, targets, enemies);
    generate_piece_moves<Us, QUEEN,  Mode>(pos, list, occ, targets, enemies);
    generate_piece_moves<Us, KING,   Mode>(pos, list, occ, targets, enemies);

    if constexpr (Mode == GenMode::ALL || Mode == GenMode::QUIETS) {
        if (pos.castling_rights() & (Us == WHITE ? WHITE_CASTLE : BLACK_CASTLE)) {
            generate_castling<Us>(pos, list, occ);
        }
    }
}

// Verifies exact NOISY U QUIETS == ALL partition and is_pseudo_legal() consistency
bool verify_stage_and_pl(const Position& pos) noexcept {
    MoveList all, noisy, quiets;
    generate_all(pos, all);
    generate_noisy(pos, noisy);
    generate_quiets(pos, quiets);
    if (all.size() != noisy.size() + quiets.size()) return false;
    for (Move m : all) {
        if (!pos.is_pseudo_legal(m)) return false;
        int hits = 0;
        for (Move n : noisy)  if (n == m) ++hits;
        for (Move q : quiets) if (q == m) ++hits;
        if (hits != 1) return false;
    }
    return true;
}

} // namespace

void generate_all(const Position& pos, MoveList& list) noexcept {
    if (pos.side_to_move() == WHITE)
        generate_impl<WHITE, GenMode::ALL>(pos, list);
    else
        generate_impl<BLACK, GenMode::ALL>(pos, list);
}

void generate_captures(const Position& pos, MoveList& list) noexcept {
    if (pos.side_to_move() == WHITE)
        generate_impl<WHITE, GenMode::CAPTURES>(pos, list);
    else
        generate_impl<BLACK, GenMode::CAPTURES>(pos, list);
}

void generate_noisy(const Position& pos, MoveList& list) noexcept {
    if (pos.side_to_move() == WHITE)
        generate_impl<WHITE, GenMode::NOISY>(pos, list);
    else
        generate_impl<BLACK, GenMode::NOISY>(pos, list);
}

void generate_quiets(const Position& pos, MoveList& list) noexcept {
    if (pos.side_to_move() == WHITE)
        generate_impl<WHITE, GenMode::QUIETS>(pos, list);
    else
        generate_impl<BLACK, GenMode::QUIETS>(pos, list);
}

void generate_legal(Position& pos, MoveList& list) noexcept {
    MoveList pseudo;
    generate_all(pos, pseudo);
    list.clear();
    UndoInfo u;
    for (Move m : pseudo) {
        if (pos.make_move(m, u)) {
            pos.unmake_move(m, u);
            list.push(m);
        }
    }
}

std::uint64_t perft(Position& pos, int depth) noexcept {
    if (depth <= 0) return 1ULL;

    MoveList list;
    generate_all(pos, list);

    std::uint64_t nodes = 0ULL;
    UndoInfo u;

    if (depth == 1) {
        for (Move m : list) {
            if (pos.make_move(m, u)) {
                pos.unmake_move(m, u);
                ++nodes;
            }
        }
        return nodes;
    }

    for (Move m : list) {
        if (pos.make_move(m, u)) {
            nodes += perft(pos, depth - 1);
            pos.unmake_move(m, u);
        }
    }
    return nodes;
}

std::uint64_t perft_divide(Position& pos, int depth) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    std::uint64_t total = 0ULL;
    if (depth <= 0) {
        total = 1ULL;
    } else {
        MoveList list;
        generate_all(pos, list);
        UndoInfo u;
        for (Move m : list) {
            if (pos.make_move(m, u)) {
                const std::uint64_t child = (depth == 1) ? 1ULL : perft(pos, depth - 1);
                pos.unmake_move(m, u);
                std::cout << move_to_uci(m) << ": " << child << '\n';
                total += child;
            }
        }
    }

    const auto t1 = Clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double mnps = (secs > 1e-6) ? (static_cast<double>(total) / secs / 1e6) : 0.0;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();

    std::cout << "\nNodes searched: " << total
              << " (" << ms << " ms, "
              << std::fixed << std::setprecision(2) << mnps << " MNPS)" << std::endl;
    return total;
}

bool run_perft_suite() {
    struct PerftCase {
        const char*   name;
        const char*   fen;
        int           depth;
        std::uint64_t expected;
    };

    static constexpr std::array<PerftCase, 6> SUITE = {{
        {"Startpos",
         "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
         5, 4865609ULL},
        {"Kiwipete (Pos 2)",
         "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
         4, 4085603ULL},
        {"Position 3 (EP & pins)",
         "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
         5, 674624ULL},
        {"Position 4 (Promotions)",
         "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
         5, 15833292ULL},
        {"Position 5 (TalkChess)",
         "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
         4, 2103487ULL},
        {"Position 6 (Edwards)",
         "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
         4, 3894594ULL},
    }};

    using Clock = std::chrono::steady_clock;
    bool allPassed = true;
    std::uint64_t totalNodes = 0ULL;
    const auto suiteStart = Clock::now();

    std::cout << "Muon perft suite [" << bb::slider_backend() << "]\n";
    std::cout << "-----------------------------------------------------------------------\n";

    Position pos;
    for (const auto& tc : SUITE) {
        pos.set_fen(tc.fen);
        const bool stageOk = verify_stage_and_pl(pos);
        const auto t0 = Clock::now();
        const std::uint64_t got = perft(pos, tc.depth);
        const auto t1 = Clock::now();
        const double secs = std::chrono::duration<double>(t1 - t0).count();
        const double mnps = (secs > 1e-6) ? (static_cast<double>(got) / secs / 1e6) : 0.0;
        const bool ok = (got == tc.expected) && stageOk;
        allPassed = allPassed && ok;
        totalNodes += got;

        std::cout << std::left << std::setw(24) << tc.name
                  << " d=" << tc.depth
                  << "  nodes=" << std::right << std::setw(10) << got
                  << "  expected=" << std::setw(10) << tc.expected
                  << "  " << std::fixed << std::setprecision(2) << std::setw(6) << mnps << " MNPS"
                  << "  [" << (ok ? "PASS" : "FAIL") << "]\n";
    }

    const double totalSecs = std::chrono::duration<double>(Clock::now() - suiteStart).count();
    const double avgMnps = (totalSecs > 1e-6) ? (static_cast<double>(totalNodes) / totalSecs / 1e6) : 0.0;

    std::cout << "-----------------------------------------------------------------------\n";
    std::cout << "Total: " << totalNodes << " nodes in "
              << std::fixed << std::setprecision(3) << totalSecs << " s ("
              << std::setprecision(2) << avgMnps << " MNPS) -> "
              << (allPassed ? "ALL PASSED" : "FAILURES DETECTED") << std::endl;

    return allPassed;
}

} // namespace muon::movegen

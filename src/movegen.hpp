#pragma once

#include "position.hpp"
#include "types.hpp"

#include <cstdint>

namespace muon::movegen {

enum class GenMode {
    ALL,      // All pseudo-legal moves (NOISY union QUIETS)
    CAPTURES, // Captures, en passant, queen/knight promotions (for quiescence search)
    NOISY,    // Captures, en passant, and all 4 promotions (main-search noisy stage)
    QUIETS    // Quiet non-promotion moves including castling (main-search quiet stage)
};

// Generates all pseudo-legal moves into list (clears list first).
void generate_all(const Position& pos, MoveList& list) noexcept;

// Generates pseudo-legal captures, en passant, and Q/N promotions (clears list first).
void generate_captures(const Position& pos, MoveList& list) noexcept;

// Generates pseudo-legal captures, en passant, and all promotions (clears list first).
void generate_noisy(const Position& pos, MoveList& list) noexcept;

// Generates pseudo-legal quiet moves and castling (clears list first).
void generate_quiets(const Position& pos, MoveList& list) noexcept;

// Generates strictly legal moves into list (convenience for root & UI helpers).
void generate_legal(Position& pos, MoveList& list) noexcept;

// Exact leaf-node counter for move-generator correctness verification.
std::uint64_t perft(Position& pos, int depth) noexcept;

// Runs perft with root-level divide printout and MNPS throughput reporting.
std::uint64_t perft_divide(Position& pos, int depth);

// Runs the built-in 6-position canonical FIDE perft test suite; returns true if all pass.
bool run_perft_suite();

} // namespace muon::movegen

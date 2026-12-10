#pragma once

#include "position.hpp"
#include "types.hpp"

#include <string>

namespace muon::eval {

// Standard static piece values in centipawns (for SEE & move ordering)
inline constexpr std::array<int, PIECE_TYPE_NB> SEE_VALUE = {
    0, 100, 320, 330, 500, 900, 20000
};

// Game phase increments per piece (sum at startpos = 4*1 + 4*1 + 4*2 + 2*4 = 24)
inline constexpr std::array<int, PIECE_TYPE_NB> PHASE_INC = {0, 0, 1, 1, 2, 4, 0};

inline constexpr int MAX_PHASE    = 24;
inline constexpr int SCALE_NORMAL = 128;

// Pre-summed White-perspective Material + PeSTO PST table for O(1) incremental updates in Position
extern const std::array<std::array<Score, SQUARE_NB>, PIECE_NB> PSQT_TABLE;

// Per-term diagnostic trace (all Score terms from White's perspective before final STM flip)
struct EvalTrace {
    Score material{};
    Score pst{};
    Score pawns{};
    Score passed{};
    Score bishopPair{};
    Score outposts{};
    Score mobility{};
    Score rooks{};
    Score threats{};
    Score space{};
    Score kingSafety{};
    Score mopUp{};
    Score tempo{};
    int   phase      = 0;
    int   scale      = SCALE_NORMAL; // Endgame scale factor out of 128
    Value totalWhite = 0;
    Value totalStm   = 0;
};

// Initialize exact retrograde KPK bitbase (call once at startup)
void init() noexcept;

// Prefetch thread-local pawn hash bucket for upcoming position
void prefetch_pawns(Key pawnKey) noexcept;

// Clear thread-local pawn hash cache (optional housekeeping on ucinewgame)
void clear_pawn_cache() noexcept;

// Fast self-contained classical HCE evaluation from the side-to-move's perspective (centipawns)
Value evaluate(const Position& pos) noexcept;

// Detailed term-by-term tapered evaluation trace (for UCI debug `eval` command)
EvalTrace trace(const Position& pos) noexcept;
std::string format_trace(const Position& pos);

} // namespace muon::eval

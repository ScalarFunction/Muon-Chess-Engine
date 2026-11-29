#pragma once

#include "position.hpp"
#include "types.hpp"

#include <string>
#include <string_view>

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
// (positive for White pieces, negative for Black pieces).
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
    Score kingSafety{};
    Score mopUp{};
    Score tempo{};
    int   phase      = 0;
    int   scale      = SCALE_NORMAL; // Endgame scale factor out of 128
    Value totalWhite = 0;
    Value totalStm   = 0;
};

// Extension point for an optional NNUE network (e.g. HalfKAv2 / (768->N)x2->1).
// When loaded via UCI `setoption name EvalFile value <path>`, evaluate() delegates
// seamlessly to the neural backend; otherwise the self-contained classical HCE runs.
class NnueAdapter {
public:
    virtual ~NnueAdapter() = default;
    virtual bool load(std::string_view path) noexcept = 0;
    virtual void refresh(const Position& pos) noexcept = 0;
    virtual Value evaluate(const Position& pos) const noexcept = 0;
    virtual std::string_view name() const noexcept = 0;
};

// Optional NNUE file registration (used by UCI `EvalFile` option)
bool load_eval_file(std::string_view path, std::string& statusOut);
void unload_eval_file() noexcept;
bool using_nnue() noexcept;
const std::string& eval_file_path() noexcept;

// Clear thread-local pawn hash cache (optional housekeeping on ucinewgame)
void clear_pawn_cache() noexcept;

// Fast self-contained evaluation from the side-to-move's perspective (in centipawns).
Value evaluate(const Position& pos) noexcept;

// Detailed term-by-term tapered evaluation trace (for UCI debug `eval` command).
EvalTrace trace(const Position& pos) noexcept;
std::string format_trace(const Position& pos);

} // namespace muon::eval

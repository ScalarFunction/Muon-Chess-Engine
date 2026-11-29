#pragma once

#include "position.hpp"
#include "tt.hpp"
#include "types.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>

namespace muon {

struct SearchLimits {
    std::int64_t timeMs[COLOR_NB] = {-1, -1};
    std::int64_t incMs[COLOR_NB]  = {0, 0};
    std::int64_t movetimeMs       = -1;
    std::uint64_t maxNodes        = 0;
    int  movestogo                = 0;
    int  maxDepth                 = 0;
    bool infinite                 = false;
    std::vector<Move> searchMoves;
};

struct SearchResult {
    Move          bestMove   = MOVE_NONE;
    Move          ponderMove = MOVE_NONE;
    Value         score      = VALUE_ZERO;
    int           depth      = 0;
    std::uint64_t nodes      = 0;
    std::int64_t  elapsedMs  = 0;
};

struct TimeBudget {
    std::int64_t softMs      = 0;
    std::int64_t hardMs      = 0;
    bool         timeLimited = false;
    bool         strictFixed = false; // True for `go movetime`
};

// Static Exchange Evaluation: returns true iff static swap-off on `m` achieves >= threshold cp
bool see_ge(const Position& pos, Move m, int threshold) noexcept;

// Compute conservative soft and hard millisecond budgets for UCI clocks (blitz/bullet safe)
TimeBudget compute_time_budget(const SearchLimits& limits, Color stm,
                               int moveOverheadMs) noexcept;

class SearchEngine {
public:
    SearchEngine();

    // Precompute reduction tables (call once at startup)
    static void init() noexcept;

    // Configuration (invoke while search is idle)
    void set_hash_mb(std::size_t mb) { tt_.resize(mb); }
    void clear_hash() noexcept { tt_.clear(); }
    void set_threads(int n) noexcept { threads_ = std::clamp(n, 1, 64); }
    void set_move_overhead(int ms) noexcept { moveOverheadMs_ = std::clamp(ms, 0, 2000); }

    std::size_t hash_mb() const noexcept { return tt_.size_mb(); }
    int threads() const noexcept { return threads_; }
    int move_overhead() const noexcept { return moveOverheadMs_; }

    void new_game() noexcept;

    // Signal an ongoing search to stop ASAP (safe from any thread)
    void request_stop() noexcept { stop_.store(true, std::memory_order_relaxed); }
    bool stop_requested() const noexcept { return stop_.load(std::memory_order_relaxed); }

    // Blocking search entry point (invoked by UCI's worker thread)
    SearchResult search(const Position& rootPos, const SearchLimits& limits,
                        bool emitUciInfo = true);

    // Built-in deterministic benchmark suite (positions -> total nodes + NPS)
    void run_bench(int depth = 10);

private:
    // Dense L2-resident 1-ply Continuation History: [stm][prevPt(0..5)][prevTo][currPt(0..5)][currTo] (576 KiB)
    using ContHistTable = std::array<
        std::array<std::array<std::array<std::array<std::int16_t, SQUARE_NB>, 6>, SQUARE_NB>, 6>,
        COLOR_NB>;

    struct WorkerState {
        std::array<std::array<Move, 2>, MAX_PLY> killers{};
        std::array<std::array<Move, SQUARE_NB>, PIECE_NB> counterMoves{};
        std::array<std::array<std::array<int, SQUARE_NB>, SQUARE_NB>, COLOR_NB> history{};
        std::array<std::array<std::int16_t, 16384>, COLOR_NB> pawnCorrHist{};
        std::unique_ptr<ContHistTable> contHistory = std::make_unique<ContHistTable>();
        bool historyDirty = false;

        std::array<Move, MAX_PLY>  moveStack{};
        std::array<Piece, MAX_PLY> pieceStack{};
        std::array<Value, MAX_PLY> evalStack{};
        std::array<std::array<Move, MAX_PLY>, MAX_PLY> pvTable{};
        std::array<int, MAX_PLY> pvLen{};
        std::array<std::uint64_t, 4096> rootMoveNodes{};

        std::atomic<std::uint64_t> nodes{0};
        std::uint64_t localNodes = 0;
        int seldepth  = 0;
        int threadId  = 0;
        int minNmpPly = 0;
        bool aborted  = false;

        void reset_heuristics() noexcept;
        void age_history() noexcept;
        void clear_pv(int ply) noexcept { pvLen[static_cast<std::size_t>(ply)] = 0; }
        void update_pv(int ply, Move m) noexcept;
    };

    Value negamax(Position& pos, WorkerState& w, int depth, int ply,
                  Value alpha, Value beta, bool isPv, bool allowNull,
                  const std::vector<Move>* rootFilter = nullptr) noexcept;

    Value qsearch(Position& pos, WorkerState& w, int ply,
                  Value alpha, Value beta) noexcept;

    void check_limits(WorkerState& w) noexcept;
    std::uint64_t total_nodes() const noexcept;
    std::int64_t elapsed_ms() const noexcept;

    void emit_info(const WorkerState& w, int depth, Value score,
                   Bound bound, Move fallbackMove) const;

    TranspositionTable tt_;
    int threads_        = 1;
    int moveOverheadMs_ = 15;

    std::atomic<bool> stop_{false};
    std::chrono::steady_clock::time_point startTime_{};
    TimeBudget    budget_{};
    std::uint64_t maxNodes_ = 0;

    // Persistent main-thread history carried cleanly between moves
    std::unique_ptr<WorkerState> mainWorker_;
    std::vector<std::unique_ptr<WorkerState>> activeWorkers_;
};

} // namespace muon

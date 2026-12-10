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
    int          maxScalePct = 225;
    bool         timeLimited = false;
    bool         strictFixed = false; // True for `go movetime`
};

// Static Exchange Evaluation: returns true iff static swap-off on `m` achieves >= threshold cp
bool see_ge(const Position& pos, Move m, int threshold) noexcept;

// Compute conservative soft and hard millisecond budgets for UCI clocks (blitz/bullet/classical)
TimeBudget compute_time_budget(const SearchLimits& limits, Color stm,
                               int moveOverheadMs, int fullmoveNumber = 1) noexcept;

class SearchEngine {
public:
    SearchEngine();

    // Precompute reduction tables (call once at startup)
    static void init() noexcept;

    // Configuration (invoke while search is idle)
    void set_hash_mb(std::size_t mb) { tt_.resize(mb); }
    void clear_hash() noexcept { tt_.clear(); }
    void set_threads(int n) noexcept { threads_ = std::clamp(n, 1, 64); }
    void set_multipv(int n) noexcept { multiPv_ = std::clamp(n, 1, 64); }
    void set_move_overhead(int ms) noexcept { moveOverheadMs_ = std::clamp(ms, 0, 2000); }

    std::size_t hash_mb() const noexcept { return tt_.size_mb(); }
    int threads() const noexcept { return threads_; }
    int multipv() const noexcept { return multiPv_; }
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
    static constexpr std::size_t CORR_SIZE = 16384;

    // Continuation slice [currPt(0..5)][currTo(0..63)] = 768 bytes (12 cache lines)
    using ContSlice = std::array<std::array<std::int16_t, SQUARE_NB>, 6>;
    // Dense continuation table [stm][prevPt(0..5)][prevTo(0..63)] -> ContSlice (576 KiB)
    using ContHistTable = std::array<std::array<std::array<ContSlice, SQUARE_NB>, 6>, COLOR_NB>;

    struct alignas(64) WorkerState {
        std::array<std::array<Move, 2>, MAX_PLY> killers{};
        std::array<std::array<Move, SQUARE_NB>, PIECE_NB> counterMoves{};
        std::array<std::array<std::array<int, SQUARE_NB>, SQUARE_NB>, COLOR_NB> history{};

        // Properly scaled Capture History: [stm][victimPt(1..6)][from][to] (112 KiB)
        std::array<std::array<std::array<std::array<std::int16_t, SQUARE_NB>, SQUARE_NB>, PIECE_TYPE_NB>, COLOR_NB>
            captureHistory{};

        // 1-ply (ply-1) and 2-ply (ply-2) Continuation Histories
        std::unique_ptr<ContHistTable> contHist1 = std::make_unique<ContHistTable>();
        std::unique_ptr<ContHistTable> contHist2 = std::make_unique<ContHistTable>();

        // Multi-table Evaluation Correction History (total 258 KiB, L2-resident):
        std::array<std::array<std::int16_t, CORR_SIZE>, COLOR_NB> pawnCorrHist{};
        std::array<std::array<std::array<std::int16_t, CORR_SIZE>, COLOR_NB>, COLOR_NB> nonPawnCorrHist{};
        std::array<std::array<std::int16_t, CORR_SIZE>, COLOR_NB> minorCorrHist{};
        std::array<std::array<std::int16_t, SQUARE_NB>, PIECE_NB> contCorrHist{};

        bool historyDirty = false;

        std::array<Move, MAX_PLY>  moveStack{};
        std::array<Piece, MAX_PLY> pieceStack{};
        std::array<Value, MAX_PLY> evalStack{};
        std::array<int, MAX_PLY>   doubleExts{};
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

    static Value correct_eval(const Position& pos, const WorkerState& w,
                              int ply, Value rawEval) noexcept;

    static void update_corr_hist(const Position& pos, WorkerState& w,
                                 int ply, int depth, Value diff) noexcept;

    Value negamax(Position& pos, WorkerState& w, int depth, int ply,
                  Value alpha, Value beta, bool isPv, bool cutNode, bool allowNull,
                  const std::vector<Move>* rootFilter = nullptr,
                  Move excluded = MOVE_NONE) noexcept;

    Value qsearch(Position& pos, WorkerState& w, int ply,
                  Value alpha, Value beta) noexcept;

    void check_limits(WorkerState& w) noexcept;
    std::uint64_t total_nodes() const noexcept;
    std::int64_t elapsed_ms() const noexcept;

    void emit_info(const WorkerState& w, int depth, Value score,
                   Bound bound, Move fallbackMove, int multiPvIdx = 0,
                   const Move* customPv = nullptr, int customPvLen = 0) const;

    TranspositionTable tt_;
    int threads_        = 1;
    int multiPv_        = 1;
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

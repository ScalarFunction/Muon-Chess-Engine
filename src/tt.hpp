#pragma once

#include "types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace muon {

enum Bound : std::uint8_t {
    BOUND_NONE  = 0,
    BOUND_UPPER = 1, // Failed low (alpha): real score <= score
    BOUND_LOWER = 2, // Failed high (beta): real score >= score
    BOUND_EXACT = 3  // Exact PV score inside (alpha, beta)
};

// Decoded probe payload returned by value
struct TTProbe {
    bool  hit        = false;
    Move  move       = MOVE_NONE;
    Value score      = VALUE_NONE;
    Value staticEval = VALUE_NONE;
    int   depth      = 0;
    Bound bound      = BOUND_NONE;
};

// 16-byte lockless slot using Hyatt's XOR verification for thread-safe Lazy SMP
struct alignas(16) TTEntry {
    std::atomic<std::uint64_t> keyXor{0ULL};
    std::atomic<std::uint64_t> data{0ULL};
};
static_assert(sizeof(TTEntry) == 16, "TTEntry must fit 4 per 64-byte cache line");

class TranspositionTable {
public:
    explicit TranspositionTable(std::size_t sizeMB = 64);

    // Resize to approximately sizeMB megabytes (clamped to [1, 4096]) and clear
    void resize(std::size_t sizeMB);

    // Zero all entries and reset generation
    void clear() noexcept;

    // Advance age generation at the start of every new search (preserves old useful hits)
    void new_search() noexcept {
        generation_ = static_cast<std::uint8_t>((generation_ + 1u) & 0x3Fu);
    }

    // Hint CPU to pull the slot for key into L1 cache before recursion descends
    void prefetch(Key key) const noexcept {
#if defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(&table_[index(key)], 0, 1);
#else
        (void)key;
#endif
    }

    TTProbe probe(Key key, int ply) const noexcept;

    void store(Key key, Move move, Value score, Value staticEval,
               int depth, Bound bound, int ply) noexcept;

    // UCI permille (0..1000) occupancy estimate for current search generation
    int hashfull() const noexcept;

    std::size_t size_mb() const noexcept { return sizeMB_; }
    std::size_t entry_count() const noexcept { return count_; }

    // Normalize mate scores from search-ply-relative to root-independent distance
    static Value score_to_tt(Value score, int ply) noexcept {
        if (score == VALUE_NONE) return VALUE_NONE;
        if (score >= VALUE_MATE_IN_MAX_PLY)  return score + ply;
        if (score <= VALUE_MATED_IN_MAX_PLY) return score - ply;
        return score;
    }

    static Value score_from_tt(Value score, int ply) noexcept {
        if (score == VALUE_NONE) return VALUE_NONE;
        if (score >= VALUE_MATE_IN_MAX_PLY)  return score - ply;
        if (score <= VALUE_MATED_IN_MAX_PLY) return score + ply;
        return score;
    }

private:
    // Fast range mapping: avoids slow integer modulo while supporting any exact MB size
    std::size_t index(Key key) const noexcept {
#if defined(__SIZEOF_INT128__)
        __extension__ using u128 = unsigned __int128;
        return static_cast<std::size_t>(
            (static_cast<u128>(key) * static_cast<u128>(count_)) >> 64);
#else
        return static_cast<std::size_t>(key % count_);
#endif
    }

    static std::uint64_t pack(Move move, std::int16_t score, std::int16_t staticEval,
                              std::uint8_t depth, std::uint8_t gen, Bound bound) noexcept {
        const auto m  = static_cast<std::uint64_t>(move);
        const auto sc = static_cast<std::uint64_t>(static_cast<std::uint16_t>(score));
        const auto ev = static_cast<std::uint64_t>(static_cast<std::uint16_t>(staticEval));
        const auto d  = static_cast<std::uint64_t>(depth);
        const auto gb = static_cast<std::uint64_t>(((gen & 0x3Fu) << 2) | (bound & 0x3u));
        return m | (sc << 16) | (ev << 32) | (d << 48) | (gb << 56);
    }

    std::unique_ptr<TTEntry[]> table_;
    std::size_t  count_      = 0;
    std::size_t  sizeMB_     = 0;
    std::uint8_t generation_ = 1;
};

} // namespace muon

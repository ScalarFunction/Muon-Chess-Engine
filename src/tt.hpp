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
    bool  pv         = false; // True if this position was ever searched as a PV node
};

// 16-byte lockless slot using Hyatt's XOR verification for thread-safe Lazy SMP:
//   bits  0..15 : move
//   bits 16..31 : score (int16, mate-ply normalized)
//   bits 32..47 : static evaluation (int16)
//   bits 48..54 : depth (0..127)
//   bit  55     : ttPv flag (sticky PV indicator)
//   bits 56..57 : bound (0..3)
//   bits 58..63 : generation (0..63, circular)
struct alignas(16) TTEntry {
    std::atomic<std::uint64_t> keyXor{0ULL};
    std::atomic<std::uint64_t> data{0ULL};
};
static_assert(sizeof(TTEntry) == 16, "TTEntry must be 16 bytes");

// 4-way set-associative bucket = 64 bytes = 1 exact L1/DRAM cache line.
// Probing all 4 ways incurs ZERO extra memory bandwidth over a 1-way table while
// cutting hash conflict misses by ~75%.
struct alignas(64) TTBucket {
    static constexpr std::size_t WAYS = 4;
    TTEntry entries[WAYS];
};
static_assert(sizeof(TTBucket) == 64, "TTBucket must match one 64-byte cache line");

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

    // Hint CPU to pull the entire 4-way 64-byte bucket into L1 cache before recursion descends
    void prefetch(Key key) const noexcept {
#if defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(&buckets_[bucket_index(key)], 0, 1);
#else
        (void)key;
#endif
    }

    TTProbe probe(Key key, int ply) const noexcept;

    void store(Key key, Move move, Value score, Value staticEval,
               int depth, Bound bound, int ply, bool pv = false) noexcept;

    // UCI permille (0..1000) occupancy estimate for current search generation
    int hashfull() const noexcept;

    std::size_t size_mb() const noexcept { return sizeMB_; }
    std::size_t entry_count() const noexcept { return bucketCount_ * TTBucket::WAYS; }

    // Normalize mate scores from search-ply-relative to root-independent distance
    static Value score_to_tt(Value score, int ply) noexcept {
        if (score == VALUE_NONE) return VALUE_NONE;
        if (score >= VALUE_MATE_IN_MAX_PLY)  return std::min<Value>(VALUE_MATE, score + ply);
        if (score <= VALUE_MATED_IN_MAX_PLY) return std::max<Value>(-VALUE_MATE, score - ply);
        return score;
    }

    static Value score_from_tt(Value score, int ply) noexcept {
        if (score == VALUE_NONE) return VALUE_NONE;
        if (score >= VALUE_MATE_IN_MAX_PLY)  return std::max<Value>(VALUE_MATE_IN_MAX_PLY, score - ply);
        if (score <= VALUE_MATED_IN_MAX_PLY) return std::min<Value>(VALUE_MATED_IN_MAX_PLY, score + ply);
        return score;
    }

private:
    // Fast range mapping onto bucket count (avoids modulo, supports any exact MB size)
    std::size_t bucket_index(Key key) const noexcept {
#if defined(__SIZEOF_INT128__)
        __extension__ using u128 = unsigned __int128;
        return static_cast<std::size_t>(
            (static_cast<u128>(key) * static_cast<u128>(bucketCount_)) >> 64);
#else
        return static_cast<std::size_t>(key % bucketCount_);
#endif
    }

    static std::uint64_t pack(Move move, std::int16_t score, std::int16_t staticEval,
                              std::uint8_t depth, std::uint8_t gen, Bound bound, bool pv) noexcept {
        const auto m  = static_cast<std::uint64_t>(move);
        const auto sc = static_cast<std::uint64_t>(static_cast<std::uint16_t>(score));
        const auto ev = static_cast<std::uint64_t>(static_cast<std::uint16_t>(staticEval));
        const auto d  = static_cast<std::uint64_t>(depth & 0x7Fu) | (pv ? 0x80ULL : 0ULL);
        const auto gb = static_cast<std::uint64_t>(((gen & 0x3Fu) << 2) | (bound & 0x3u));
        return m | (sc << 16) | (ev << 32) | (d << 48) | (gb << 56);
    }

    std::unique_ptr<TTBucket[]> buckets_;
    std::size_t  bucketCount_ = 0;
    std::size_t  sizeMB_      = 0;
    std::uint8_t generation_  = 1;
};

} // namespace muon

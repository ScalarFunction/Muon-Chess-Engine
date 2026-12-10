#include "tt.hpp"

#include <algorithm>

namespace muon {

namespace {

inline std::uint8_t depth_of(std::uint64_t raw) noexcept {
    return static_cast<std::uint8_t>((raw >> 48) & 0x7FULL);
}

inline bool pv_of(std::uint64_t raw) noexcept {
    return ((raw >> 55) & 1ULL) != 0ULL;
}

inline Bound bound_of(std::uint64_t raw) noexcept {
    return static_cast<Bound>((raw >> 56) & 0x3ULL);
}

inline std::uint8_t gen_of(std::uint64_t raw) noexcept {
    return static_cast<std::uint8_t>((raw >> 58) & 0x3FULL);
}

} // namespace

TranspositionTable::TranspositionTable(std::size_t sizeMB) {
    resize(sizeMB);
}

void TranspositionTable::resize(std::size_t sizeMB) {
    sizeMB_ = std::clamp<std::size_t>(sizeMB, 1, 4096);
    const std::size_t bytes = sizeMB_ * 1024ULL * 1024ULL;
    bucketCount_ = std::max<std::size_t>(bytes / sizeof(TTBucket), 256);

    buckets_ = std::make_unique<TTBucket[]>(bucketCount_);
    clear();
}

void TranspositionTable::clear() noexcept {
    generation_ = 1;
    for (std::size_t b = 0; b < bucketCount_; ++b) {
        for (std::size_t w = 0; w < TTBucket::WAYS; ++w) {
            buckets_[b].entries[w].keyXor.store(0ULL, std::memory_order_relaxed);
            buckets_[b].entries[w].data.store(0ULL, std::memory_order_relaxed);
        }
    }
}

TTProbe TranspositionTable::probe(Key key, int ply) const noexcept {
    const TTBucket& bucket = buckets_[bucket_index(key)];

    for (std::size_t w = 0; w < TTBucket::WAYS; ++w) {
        const TTEntry& slot = bucket.entries[w];
        const std::uint64_t kx  = slot.keyXor.load(std::memory_order_relaxed);
        const std::uint64_t raw = slot.data.load(std::memory_order_relaxed);

        if (raw != 0ULL && (kx ^ raw) == key) {
            const Bound bound = bound_of(raw);
            if (bound == BOUND_NONE) continue;

            TTProbe res;
            res.hit        = true;
            res.move       = static_cast<Move>(raw & 0xFFFFULL);
            res.score      = score_from_tt(
                static_cast<Value>(static_cast<std::int16_t>((raw >> 16) & 0xFFFFULL)), ply);
            res.staticEval = static_cast<Value>(static_cast<std::int16_t>((raw >> 32) & 0xFFFFULL));
            res.depth      = static_cast<int>(depth_of(raw));
            res.bound      = bound;
            res.pv         = pv_of(raw);
            return res;
        }
    }
    return TTProbe{};
}

void TranspositionTable::store(Key key, Move move, Value score, Value staticEval,
                               int depth, Bound bound, int ply, bool pv) noexcept {
    TTBucket& bucket = buckets_[bucket_index(key)];
    const auto clampedDepth = static_cast<std::uint8_t>(std::clamp(depth, 0, 127));

    std::size_t replaceIdx = 0;
    int worstQuality = 1'000'000;
    bool sameKey = false;
    std::uint64_t oldRaw = 0ULL;

    for (std::size_t w = 0; w < TTBucket::WAYS; ++w) {
        const std::uint64_t kx  = bucket.entries[w].keyXor.load(std::memory_order_relaxed);
        const std::uint64_t raw = bucket.entries[w].data.load(std::memory_order_relaxed);

        if (raw == 0ULL) {
            replaceIdx = w;
            oldRaw = 0ULL;
            sameKey = false;
            break;
        }

        if ((kx ^ raw) == key) {
            replaceIdx = w;
            oldRaw = raw;
            sameKey = true;
            break;
        }

        // Circular 6-bit age distance: favors keeping deep current-generation entries
        const int ageDist = static_cast<int>((64u + generation_ - gen_of(raw)) & 0x3Fu);
        const int quality = static_cast<int>(depth_of(raw)) - 8 * ageDist
                          + (bound_of(raw) == BOUND_EXACT ? 2 : 0);
        if (quality < worstQuality) {
            worstQuality = quality;
            replaceIdx = w;
            oldRaw = raw;
        }
    }

    Move bestMove = move;
    bool storePv  = pv;

    if (sameKey) {
        if (bestMove == MOVE_NONE) {
            bestMove = static_cast<Move>(oldRaw & 0xFFFFULL);
        }
        storePv = storePv || pv_of(oldRaw);

        const int ageDist = static_cast<int>((64u + generation_ - gen_of(oldRaw)) & 0x3Fu);
        const int oldDepth = static_cast<int>(depth_of(oldRaw));
        // Protect deep same-generation bounds from shallow non-exact overwrites
        if (ageDist == 0 && bound != BOUND_EXACT && static_cast<int>(clampedDepth) + 4 < oldDepth) {
            return;
        }
    }

    const auto packedScore = static_cast<std::int16_t>(
        std::clamp<int>(score_to_tt(score, ply), -VALUE_MATE, VALUE_MATE));
    const auto packedEval  = static_cast<std::int16_t>(
        (staticEval == VALUE_NONE)
            ? VALUE_NONE
            : std::clamp<int>(staticEval, -VALUE_EVAL_MAX, VALUE_EVAL_MAX));

    const std::uint64_t newRaw = pack(bestMove, packedScore, packedEval,
                                      clampedDepth, generation_, bound, storePv);
    TTEntry& dst = bucket.entries[replaceIdx];
    dst.keyXor.store(key ^ newRaw, std::memory_order_relaxed);
    dst.data.store(newRaw, std::memory_order_relaxed);
}

int TranspositionTable::hashfull() const noexcept {
    const std::size_t sampleBuckets = std::min<std::size_t>(bucketCount_, 250);
    int used = 0;
    for (std::size_t b = 0; b < sampleBuckets; ++b) {
        for (std::size_t w = 0; w < TTBucket::WAYS; ++w) {
            const std::uint64_t raw = buckets_[b].entries[w].data.load(std::memory_order_relaxed);
            if (raw != 0ULL && bound_of(raw) != BOUND_NONE && gen_of(raw) == generation_) {
                ++used;
            }
        }
    }
    return static_cast<int>((static_cast<std::size_t>(used) * std::size_t{1000})
                            / (sampleBuckets * TTBucket::WAYS));
}

} // namespace muon

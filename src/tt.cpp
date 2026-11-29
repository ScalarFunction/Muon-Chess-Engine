#include "tt.hpp"

#include <algorithm>

namespace muon {

TranspositionTable::TranspositionTable(std::size_t sizeMB) {
    resize(sizeMB);
}

void TranspositionTable::resize(std::size_t sizeMB) {
    sizeMB_ = std::clamp<std::size_t>(sizeMB, 1, 4096);
    const std::size_t bytes = sizeMB_ * 1024ULL * 1024ULL;
    count_ = std::max<std::size_t>(bytes / sizeof(TTEntry), 1024);

    table_ = std::make_unique<TTEntry[]>(count_);
    clear();
}

void TranspositionTable::clear() noexcept {
    generation_ = 1;
    for (std::size_t i = 0; i < count_; ++i) {
        table_[i].keyXor.store(0ULL, std::memory_order_relaxed);
        table_[i].data.store(0ULL, std::memory_order_relaxed);
    }
}

TTProbe TranspositionTable::probe(Key key, int ply) const noexcept {
    const TTEntry& slot = table_[index(key)];
    const std::uint64_t kx   = slot.keyXor.load(std::memory_order_relaxed);
    const std::uint64_t raw  = slot.data.load(std::memory_order_relaxed);

    // Reject both empty slots and torn concurrent writes (lockless XOR check)
    if (raw == 0ULL || (kx ^ raw) != key) {
        return TTProbe{};
    }

    const auto bound = static_cast<Bound>((raw >> 56) & 0x3ULL);
    if (bound == BOUND_NONE) return TTProbe{};

    TTProbe res;
    res.hit        = true;
    res.move       = static_cast<Move>(raw & 0xFFFFULL);
    res.score      = score_from_tt(
        static_cast<Value>(static_cast<std::int16_t>((raw >> 16) & 0xFFFFULL)), ply);
    res.staticEval = static_cast<Value>(static_cast<std::int16_t>((raw >> 32) & 0xFFFFULL));
    res.depth      = static_cast<int>((raw >> 48) & 0xFFULL);
    res.bound      = bound;
    return res;
}

void TranspositionTable::store(Key key, Move move, Value score, Value staticEval,
                               int depth, Bound bound, int ply) noexcept {
    TTEntry& slot = table_[index(key)];

    const std::uint64_t oldKx  = slot.keyXor.load(std::memory_order_relaxed);
    const std::uint64_t oldRaw = slot.data.load(std::memory_order_relaxed);

    const std::uint8_t clampedDepth = static_cast<std::uint8_t>(std::clamp(depth, 0, 127));
    const bool sameKey = (oldRaw != 0ULL) && ((oldKx ^ oldRaw) == key);

    Move bestMove = move;
    if (sameKey) {
        // Preserve existing best move when failing low with no concrete best move
        if (bestMove == MOVE_NONE) {
            bestMove = static_cast<Move>(oldRaw & 0xFFFFULL);
        }

        // Depth-preferred / generation-aware replacement
        const std::uint8_t oldDepth = static_cast<std::uint8_t>((oldRaw >> 48) & 0xFFULL);
        const std::uint8_t oldGen   = static_cast<std::uint8_t>((oldRaw >> 58) & 0x3FULL);
        const bool sameGen = (oldGen == generation_);
        if (sameGen && bound != BOUND_EXACT && clampedDepth + 3 < oldDepth) {
            return;
        }
    } else if (oldRaw != 0ULL) {
        const std::uint8_t oldDepth = static_cast<std::uint8_t>((oldRaw >> 48) & 0xFFULL);
        const std::uint8_t oldGen   = static_cast<std::uint8_t>((oldRaw >> 58) & 0x3FULL);
        const bool sameGen = (oldGen == generation_);
        // Protect deep entries from current search against shallow collisions
        if (sameGen && bound != BOUND_EXACT && clampedDepth + 2 < oldDepth) {
            return;
        }
    }

    const auto packedScore = static_cast<std::int16_t>(
        std::clamp<int>(score_to_tt(score, ply), -VALUE_INFINITE, VALUE_INFINITE));
    const auto packedEval  = static_cast<std::int16_t>(
        std::clamp<int>(staticEval, -VALUE_INFINITE, VALUE_INFINITE));

    const std::uint64_t newRaw = pack(bestMove, packedScore, packedEval,
                                      clampedDepth, generation_, bound);
    slot.keyXor.store(key ^ newRaw, std::memory_order_relaxed);
    slot.data.store(newRaw, std::memory_order_relaxed);
}

int TranspositionTable::hashfull() const noexcept {
    const std::size_t sample = std::min<std::size_t>(count_, 1000);
    int used = 0;
    for (std::size_t i = 0; i < sample; ++i) {
        const std::uint64_t raw = table_[i].data.load(std::memory_order_relaxed);
        if (raw != 0ULL) {
            const auto bound = static_cast<Bound>((raw >> 56) & 0x3ULL);
            const auto gen   = static_cast<std::uint8_t>((raw >> 58) & 0x3FULL);
            if (bound != BOUND_NONE && gen == generation_) {
                ++used;
            }
        }
    }
    return used;
}

} // namespace muon

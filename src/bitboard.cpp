#include "bitboard.hpp"

#include <cstring>
#include <vector>

namespace muon::bb {

std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> PawnAttacks{};
std::array<Bitboard, SQUARE_NB> KnightAttacks{};
std::array<Bitboard, SQUARE_NB> KingAttacks{};
std::array<Bitboard, SQUARE_NB> KingRing{};
std::array<Bitboard, 8> AdjacentFiles{};
std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> PassedPawnMask{};
std::array<std::array<Bitboard, SQUARE_NB>, COLOR_NB> ForwardFileMask{};
std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> BetweenBB{};
std::array<std::array<Bitboard, SQUARE_NB>, SQUARE_NB> LineBB{};
std::array<Magic, SQUARE_NB> RookMagics{};
std::array<Magic, SQUARE_NB> BishopMagics{};

namespace {

// Exact total table capacities for fancy magic / PEXT slider lookups:
//   Rook:   4 corners * 2^12 + 24 edges * 2^11 + 36 inner * 2^10 = 102,400 entries (800 KiB)
//   Bishop: exact sum over 64 squares = 5,248 entries (41 KiB)
alignas(64) std::array<Bitboard, 102400> RookTable{};
alignas(64) std::array<Bitboard, 5248>   BishopTable{};

// Deterministic SplitMix64 / sparse PRNG for magic generation (zero static bloat)
struct SparseRng {
    std::uint64_t state;
    explicit constexpr SparseRng(std::uint64_t seed) noexcept : state(seed) {}

    constexpr std::uint64_t next() noexcept {
        std::uint64_t s = state;
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        state = s;
        return s * 0x2545F4914F6CDD1DULL;
    }

    constexpr std::uint64_t sparse() noexcept {
        return next() & next() & next();
    }
};

// Compute exact sliding attacks on the fly for table initialization
Bitboard sliding_attack(bool isRook, Square sq, Bitboard occ) noexcept {
    static constexpr int rookDirs[4][2]   = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    static constexpr int bishopDirs[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    const auto& dirs = isRook ? rookDirs : bishopDirs;

    Bitboard attacks = 0ULL;
    const int sf = file_of(sq);
    const int sr = rank_of(sq);

    for (const auto& d : dirs) {
        int f = sf + d[0];
        int r = sr + d[1];
        while (f >= 0 && f < 8 && r >= 0 && r < 8) {
            const Bitboard bit = square_bb(make_square(f, r));
            attacks |= bit;
            if (occ & bit) break;
            f += d[0];
            r += d[1];
        }
    }
    return attacks;
}

// Compute relevant occupancy mask (excludes outer board edges along the ray)
Bitboard relevant_mask(bool isRook, Square sq) noexcept {
    const int f = file_of(sq);
    const int r = rank_of(sq);
    Bitboard edges = ((RANK_1 | RANK_8) & ~RANK_BB[static_cast<std::size_t>(r)])
                   | ((FILE_A | FILE_H) & ~FILE_BB[static_cast<std::size_t>(f)]);
    return sliding_attack(isRook, sq, 0ULL) & ~edges;
}

// Well-known deterministic per-rank seeds (same class as Stockfish) for sub-millisecond init
constexpr std::array<std::uint64_t, 8> MAGIC_SEEDS = {
    728ULL, 10316ULL, 55013ULL, 32803ULL, 12281ULL, 15100ULL, 16645ULL, 255ULL
};

template<std::size_t TableSize>
void init_magics(bool isRook,
                 std::array<Magic, SQUARE_NB>& magics,
                 std::array<Bitboard, TableSize>& table) noexcept {
    std::array<Bitboard, 4096> occupancy{};
    std::array<Bitboard, 4096> reference{};
    std::array<int, 4096> epoch{};
    int currentEpoch = 0;

    std::size_t offset = 0;

    for (int s = 0; s < SQUARE_NB; ++s) {
        const Square sq = static_cast<Square>(s);
        const Bitboard mask = relevant_mask(isRook, sq);
        const int bits = popcount(mask);
        const std::size_t subsetCount = std::size_t{1} << static_cast<unsigned>(bits);

        Magic& m = magics[static_cast<std::size_t>(s)];
        m.mask = mask;
        m.shift = static_cast<unsigned>(64 - bits);
        m.attacks = table.data() + offset;

        Bitboard* dst = table.data() + offset;

        // Carry-Rippler trick enumerates every subset of mask cleanly
        Bitboard occ = 0ULL;
        std::size_t n = 0;
        do {
            occupancy[n] = occ;
            reference[n] = sliding_attack(isRook, sq, occ);
#if MUON_HAS_PEXT
            dst[static_cast<std::size_t>(_pext_u64(occ, mask))] = reference[n];
#endif
            ++n;
            occ = (occ - mask) & mask;
        } while (occ != 0ULL);

        assert(n == subsetCount);

#if !MUON_HAS_PEXT
        SparseRng rng(MAGIC_SEEDS[static_cast<std::size_t>(rank_of(sq))] + (isRook ? 0ULL : 0x9E3779B97F4A7C15ULL));
        for (;;) {
            const Bitboard candidate = rng.sparse();
            // Reject weak multipliers quickly
            if (popcount((mask * candidate) >> 56) < 6) continue;

            ++currentEpoch;
            bool ok = true;
            for (std::size_t i = 0; i < subsetCount; ++i) {
                const std::size_t idx = static_cast<std::size_t>((occupancy[i] * candidate) >> m.shift);
                if (epoch[idx] < currentEpoch) {
                    epoch[idx] = currentEpoch;
                    dst[idx] = reference[i];
                } else if (dst[idx] != reference[i]) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                m.magic = candidate;
                break;
            }
        }
#else
        m.magic = 0ULL;
        (void)currentEpoch;
        (void)epoch;
#endif

        offset += subsetCount;
    }

    assert(offset == TableSize);
}

} // namespace

void init() noexcept {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;

    // Adjacent file masks
    for (int f = 0; f < 8; ++f) {
        Bitboard adj = 0ULL;
        if (f > 0) adj |= FILE_BB[static_cast<std::size_t>(f - 1)];
        if (f < 7) adj |= FILE_BB[static_cast<std::size_t>(f + 1)];
        AdjacentFiles[static_cast<std::size_t>(f)] = adj;
    }

    // Leaper attacks (pawns, knights, kings) & extended king rings
    static constexpr int knightOff[8][2] = {
        {1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}
    };

    for (int s = 0; s < SQUARE_NB; ++s) {
        const Square sq = static_cast<Square>(s);
        const Bitboard b = square_bb(sq);
        const int f = file_of(sq);
        const int r = rank_of(sq);
        const auto idx = static_cast<std::size_t>(s);

        PawnAttacks[WHITE][idx] = pawn_attacks_bb<WHITE>(b);
        PawnAttacks[BLACK][idx] = pawn_attacks_bb<BLACK>(b);

        Bitboard kn = 0ULL;
        for (const auto& o : knightOff) {
            const int nf = f + o[0];
            const int nr = r + o[1];
            if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8) {
                kn |= square_bb(make_square(nf, nr));
            }
        }
        KnightAttacks[idx] = kn;

        Bitboard kg = 0ULL;
        for (int df = -1; df <= 1; ++df) {
            for (int dr = -1; dr <= 1; ++dr) {
                if (df == 0 && dr == 0) continue;
                const int nf = f + df;
                const int nr = r + dr;
                if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8) {
                    kg |= square_bb(make_square(nf, nr));
                }
            }
        }
        KingAttacks[idx] = kg;
        KingRing[idx] = kg | b;

        // Forward-file and passed-pawn masks (White & Black)
        Bitboard wFwd = 0ULL;
        Bitboard bFwd = 0ULL;
        for (int rr = r + 1; rr < 8; ++rr) wFwd |= square_bb(make_square(f, rr));
        for (int rr = r - 1; rr >= 0; --rr) bFwd |= square_bb(make_square(f, rr));

        ForwardFileMask[WHITE][idx] = wFwd;
        ForwardFileMask[BLACK][idx] = bFwd;

        Bitboard wPass = 0ULL;
        Bitboard bPass = 0ULL;
        const Bitboard span = FILE_BB[static_cast<std::size_t>(f)]
                            | AdjacentFiles[static_cast<std::size_t>(f)];
        for (int rr = r + 1; rr < 8; ++rr) wPass |= span & RANK_BB[static_cast<std::size_t>(rr)];
        for (int rr = r - 1; rr >= 0; --rr) bPass |= span & RANK_BB[static_cast<std::size_t>(rr)];
        PassedPawnMask[WHITE][idx] = wPass;
        PassedPawnMask[BLACK][idx] = bPass;
    }

    // Slider magic bitboards (or BMI2 PEXT dense tables)
    init_magics(true,  RookMagics,   RookTable);
    init_magics(false, BishopMagics, BishopTable);

    // Precompute BetweenBB and LineBB for exact pin/check alignment queries
    for (int s1 = 0; s1 < SQUARE_NB; ++s1) {
        const Square sq1 = static_cast<Square>(s1);
        const Bitboard b1 = square_bb(sq1);
        for (int s2 = 0; s2 < SQUARE_NB; ++s2) {
            if (s1 == s2) continue;
            const Square sq2 = static_cast<Square>(s2);
            const Bitboard b2 = square_bb(sq2);
            const auto i1 = static_cast<std::size_t>(s1);
            const auto i2 = static_cast<std::size_t>(s2);

            if (rook_attacks(sq1, 0ULL) & b2) {
                LineBB[i1][i2]    = (rook_attacks(sq1, 0ULL) & rook_attacks(sq2, 0ULL)) | b1 | b2;
                BetweenBB[i1][i2] = rook_attacks(sq1, b2) & rook_attacks(sq2, b1);
            } else if (bishop_attacks(sq1, 0ULL) & b2) {
                LineBB[i1][i2]    = (bishop_attacks(sq1, 0ULL) & bishop_attacks(sq2, 0ULL)) | b1 | b2;
                BetweenBB[i1][i2] = bishop_attacks(sq1, b2) & bishop_attacks(sq2, b1);
            }
        }
    }
}

} // namespace muon::bb

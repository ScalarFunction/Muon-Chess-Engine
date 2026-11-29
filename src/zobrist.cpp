#include "zobrist.hpp"

namespace muon::zobrist {

std::array<std::array<Key, SQUARE_NB>, PIECE_NB> psq{};
std::array<Key, CASTLING_NB> castling{};
std::array<Key, 8> enPassant{};
Key side = 0ULL;

namespace {

constexpr std::uint64_t splitmix64(std::uint64_t& x) noexcept {
    std::uint64_t z = (x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

} // namespace

void init() noexcept {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;

    std::uint64_t seed = 0x4D554F4E5F434832ULL; // "MUON_CH2"

    for (int c = 0; c < COLOR_NB; ++c) {
        for (int pt = PAWN; pt <= KING; ++pt) {
            const auto pc = static_cast<std::size_t>(make_piece(static_cast<Color>(c), static_cast<PieceType>(pt)));
            for (std::size_t sq = 0; sq < SQUARE_NB; ++sq) {
                psq[pc][sq] = splitmix64(seed);
            }
        }
    }

    for (std::size_t cr = 0; cr < CASTLING_NB; ++cr) {
        castling[cr] = splitmix64(seed);
    }

    for (std::size_t f = 0; f < 8; ++f) {
        enPassant[f] = splitmix64(seed);
    }

    side = splitmix64(seed);
}

} // namespace muon::zobrist

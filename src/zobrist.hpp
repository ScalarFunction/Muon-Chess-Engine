#pragma once

#include "types.hpp"

namespace muon::zobrist {

extern std::array<std::array<Key, SQUARE_NB>, PIECE_NB> psq;
extern std::array<Key, CASTLING_NB> castling;
extern std::array<Key, 8> enPassant;
extern Key side;

void init() noexcept;

} // namespace muon::zobrist

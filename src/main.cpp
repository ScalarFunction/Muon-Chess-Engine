#include "bitboard.hpp"
#include "eval.hpp"
#include "search.hpp"
#include "uci.hpp"
#include "zobrist.hpp"

#include <iostream>

int main(int argc, char* argv[]) {
    // Immediate pipe flushing for strict cutechess-cli / En Croissant compliance
    std::cout << std::unitbuf;

    // One-time static initialization (zero external files, sub-millisecond startup)
    muon::bb::init();
    muon::zobrist::init();
    muon::eval::init();
    muon::SearchEngine::init();

    muon::UciEngine uci;

    if (argc > 1) {
        const int rc = uci.run_cli(argc, argv);
        if (rc >= 0) return rc;
    }

    uci.loop();
    return 0;
}

#include "uci.hpp"
#include "bitboard.hpp"
#include "eval.hpp"
#include "movegen.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <iostream>
#include <sstream>

namespace muon {

namespace {

template<typename T>
bool parse_int(const std::string& tok, T& out) noexcept {
    if (tok.empty()) return false;
    T val{};
    const char* begin = tok.data();
    const char* end   = begin + tok.size();
    const auto res = std::from_chars(begin, end, val);
    if (res.ec == std::errc{} && res.ptr == end) {
        out = val;
        return true;
    }
    return false;
}

std::string to_lower(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool is_go_keyword(const std::string& tok) {
    return tok == "wtime" || tok == "btime" || tok == "winc" || tok == "binc"
        || tok == "movestogo" || tok == "depth" || tok == "nodes"
        || tok == "mate" || tok == "movetime" || tok == "infinite"
        || tok == "ponder" || tok == "perft" || tok == "searchmoves";
}

} // namespace

UciEngine::UciEngine() = default;

UciEngine::~UciEngine() {
    stop_and_join();
}

void UciEngine::stop_and_join() {
    engine_.request_stop();
    if (searchThread_.joinable()) {
        searchThread_.join();
    }
}

void UciEngine::loop() {
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!execute(line)) break;
    }
    stop_and_join();
}

bool UciEngine::execute(const std::string& rawLine) {
    const std::string line = trim(rawLine);
    if (line.empty()) return true;

    std::istringstream iss(line);
    std::string cmd;
    iss >> cmd;

    std::string rest;
    std::getline(iss, rest);
    rest = trim(rest);

    if (cmd == "uci") {
        handle_uci();
    } else if (cmd == "isready") {
        // Always answer immediately per UCI spec (even while search runs)
        std::cout << "readyok" << std::endl;
    } else if (cmd == "ucinewgame") {
        stop_and_join();
        engine_.new_game();
        pos_.set_startpos();
    } else if (cmd == "setoption") {
        handle_setoption(rest);
    } else if (cmd == "position") {
        handle_position(rest);
    } else if (cmd == "go") {
        handle_go(rest);
    } else if (cmd == "stop") {
        stop_and_join();
    } else if (cmd == "ponderhit") {
        // Ponder support placeholder; current search transitions cleanly
    } else if (cmd == "quit") {
        stop_and_join();
        return false;
    } else if (cmd == "perft") {
        handle_perft(rest);
    } else if (cmd == "perftsuite") {
        stop_and_join();
        movegen::run_perft_suite();
    } else if (cmd == "bench") {
        stop_and_join();
        int depth = 10;
        if (!rest.empty()) parse_int(rest, depth);
        engine_.run_bench(depth);
    } else if (cmd == "eval") {
        stop_and_join();
        std::cout << eval::format_trace(pos_) << std::flush;
    } else if (cmd == "d") {
        stop_and_join();
        std::cout << pos_.pretty() << std::flush;
    }
    // Unknown commands ignored silently per strict UCI compliance
    return true;
}

int UciEngine::run_cli(int argc, char* argv[]) {
    if (argc <= 1) return -1;

    const std::string arg1 = argv[1];
    if (arg1 == "perftsuite") {
        return movegen::run_perft_suite() ? 0 : 1;
    }
    if (arg1 == "perft") {
        int depth = 5;
        if (argc >= 3) parse_int(std::string(argv[2]), depth);
        if (argc >= 4) {
            std::string fen;
            for (int i = 3; i < argc; ++i) {
                if (i > 3) fen.push_back(' ');
                fen += argv[i];
            }
            pos_.set_fen(fen);
        }
        movegen::perft_divide(pos_, std::clamp(depth, 0, 10));
        return 0;
    }
    if (arg1 == "bench") {
        int depth = 10;
        if (argc >= 3) parse_int(std::string(argv[2]), depth);
        engine_.run_bench(depth);
        return 0;
    }
    return -1;
}

void UciEngine::handle_uci() {
    std::cout << "id name " << ENGINE_NAME << ' ' << ENGINE_VERSION << '\n'
              << "id author " << ENGINE_AUTHOR << '\n'
              << "option name Hash type spin default 64 min 1 max 4096\n"
              << "option name Threads type spin default 1 min 1 max 64\n"
              << "option name Move Overhead type spin default 15 min 0 max 2000\n"
              << "option name EvalFile type string default <empty>\n"
              << "option name Clear Hash type button\n"
              << "uciok" << std::endl;
}

void UciEngine::handle_setoption(const std::string& rest) {
    stop_and_join();

    std::istringstream iss(rest);
    std::string tok;
    std::string name;
    std::string value;
    bool readingName  = false;
    bool readingValue = false;

    while (iss >> tok) {
        const std::string lower = to_lower(tok);
        if (lower == "name" && !readingValue) {
            readingName = true;
            name.clear();
        } else if (lower == "value" && readingName) {
            readingName  = false;
            readingValue = true;
            value.clear();
        } else if (readingName) {
            if (!name.empty()) name.push_back(' ');
            name += tok;
        } else if (readingValue) {
            if (!value.empty()) value.push_back(' ');
            value += tok;
        }
    }

    const std::string key = to_lower(trim(name));
    value = trim(value);

    if (key == "hash") {
        std::size_t mb = 64;
        if (parse_int(value, mb)) engine_.set_hash_mb(mb);
    } else if (key == "threads") {
        int t = 1;
        if (parse_int(value, t)) engine_.set_threads(t);
    } else if (key == "move overhead") {
        int ms = 15;
        if (parse_int(value, ms)) engine_.set_move_overhead(ms);
    } else if (key == "clear hash") {
        engine_.clear_hash();
    } else if (key == "evalfile") {
        std::string status;
        eval::load_eval_file(value, status);
        std::cout << status << std::endl;
    }
}

void UciEngine::handle_position(const std::string& rest) {
    stop_and_join();

    std::istringstream iss(rest);
    std::string tok;
    if (!(iss >> tok)) return;

    if (tok == "startpos") {
        pos_.set_startpos();
        iss >> tok; // Consume optional "moves"
    } else if (tok == "fen") {
        std::string fen;
        while (iss >> tok && tok != "moves") {
            if (!fen.empty()) fen.push_back(' ');
            fen += tok;
        }
        if (!pos_.set_fen(fen)) {
            std::cout << "info string Invalid FEN supplied to position command" << std::endl;
            return;
        }
    } else {
        return;
    }

    if (tok == "moves") {
        while (iss >> tok) {
            if (!pos_.apply_uci_move(tok)) {
                std::cout << "info string Illegal move ignored: " << tok << std::endl;
                break;
            }
        }
    }
}

void UciEngine::handle_go(const std::string& rest) {
    stop_and_join();

    SearchLimits limits{};
    std::istringstream iss(rest);
    std::vector<std::string> toks;
    for (std::string t; iss >> t; ) toks.push_back(std::move(t));

    for (std::size_t i = 0; i < toks.size(); ++i) {
        const std::string& tok = toks[i];
        const bool hasNext = (i + 1 < toks.size());

        if (tok == "wtime" && hasNext) {
            parse_int(toks[++i], limits.timeMs[WHITE]);
        } else if (tok == "btime" && hasNext) {
            parse_int(toks[++i], limits.timeMs[BLACK]);
        } else if (tok == "winc" && hasNext) {
            parse_int(toks[++i], limits.incMs[WHITE]);
        } else if (tok == "binc" && hasNext) {
            parse_int(toks[++i], limits.incMs[BLACK]);
        } else if (tok == "movestogo" && hasNext) {
            parse_int(toks[++i], limits.movestogo);
        } else if (tok == "movetime" && hasNext) {
            parse_int(toks[++i], limits.movetimeMs);
        } else if (tok == "depth" && hasNext) {
            parse_int(toks[++i], limits.maxDepth);
        } else if (tok == "nodes" && hasNext) {
            parse_int(toks[++i], limits.maxNodes);
        } else if (tok == "infinite" || tok == "ponder") {
            limits.infinite = true;
        } else if (tok == "perft" && hasNext) {
            int d = 1;
            parse_int(toks[++i], d);
            movegen::perft_divide(pos_, std::clamp(d, 0, 12));
            return;
        } else if (tok == "searchmoves") {
            while (i + 1 < toks.size() && !is_go_keyword(toks[i + 1])) {
                const Move m = pos_.parse_uci_move(toks[++i]);
                if (m != MOVE_NONE) limits.searchMoves.push_back(m);
            }
        }
    }

    // Launch search asynchronously so stdin remains responsive to `stop`, `isready`, `quit`
    Position snapshot = pos_;
    searchThread_ = std::thread([this, snapshot = std::move(snapshot), limits]() mutable {
        const SearchResult res = engine_.search(snapshot, limits, true);
        std::cout << "bestmove " << move_to_uci(res.bestMove);
        if (res.ponderMove != MOVE_NONE) {
            std::cout << " ponder " << move_to_uci(res.ponderMove);
        }
        std::cout << std::endl;
    });
}

void UciEngine::handle_perft(const std::string& rest) {
    stop_and_join();
    int depth = 5;
    if (!rest.empty()) parse_int(rest, depth);
    movegen::perft_divide(pos_, std::clamp(depth, 0, 12));
}

} // namespace muon

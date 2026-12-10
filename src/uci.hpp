#pragma once

#include "position.hpp"
#include "search.hpp"
#include "thread.hpp"

#include <string>

namespace muon {

class UciEngine {
public:
    UciEngine();
    ~UciEngine();

    UciEngine(const UciEngine&)            = delete;
    UciEngine& operator=(const UciEngine&) = delete;

    // Run blocking UCI stdin command loop until `quit` or EOF
    void loop();

    // Execute a single command line (returns false on `quit`)
    bool execute(const std::string& line);

    // Run direct CLI helpers (e.g. `./muon bench 10`, `./muon perftsuite`)
    int run_cli(int argc, char* argv[]);

private:
    void stop_and_join();
    void handle_uci();
    void handle_setoption(const std::string& rest);
    void handle_position(const std::string& rest);
    void handle_go(const std::string& rest);
    void handle_perft(const std::string& rest);

    Position      pos_;
    SearchEngine  engine_;
    ManagedThread searchThread_;
};

} // namespace muon

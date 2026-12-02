# Muon 1.1

Muon is a UCI chess engine written from scratch in C++20 with no external dependencies. It is designed to be fast, lightweight, and reliable in sharp or unbalanced positions (`UHO` openings).

## Building

Works on Linux and macOS (x86_64 and Apple Silicon).

```sh
make -j                 # Standard optimized build (g++)
make CXX=clang++ -j     # Build with Clang / Apple Clang
make PEXT=1 -j          # Faster sliding-piece lookups on modern x86_64 CPUs (Haswell+ / Zen 3+)
make pgo                # Profile-Guided Optimization build (runs a benchmark to tune the binary)
make debug -j           # Debug build with memory and undefined-behavior sanitizers
make test               # Verify move generation accuracy and run the search benchmark
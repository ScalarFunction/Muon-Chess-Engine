# Muon 1.1

Zero-dependency C++20 UCI chess engine built from scratch for speed, tactical/defensive resilience in unbalanced openings (`UHO`), strict UCI compliance, and zero undefined behavior.

## Build (Linux & macOS — x86_64 and Apple Silicon ARM64)

```sh
make -j                 # Optimized native release build (g++, -O3 -march=native -flto=auto)
make CXX=clang++ -j     # Build with Clang / Apple Clang (-O3 -march=native -flto)
make PEXT=1 -j          # Enable hardware BMI2 PEXT on x86_64 (Intel Haswell+ / AMD Zen 3+)
make pgo                # Profile-Guided Optimization build using built-in bench workload
make debug -j           # Debug + ASan + UBSan + runtime bitboard/Zobrist/gives_check asserts
make test               # Verify canonical 6-position FIDE perftsuite + deterministic bench 10
```

## Architecture & v1.1 Upgrades Over v1.0

- **`src/types.hpp` & `src/bitboard.{hpp,cpp}`** — 64-bit bitboards (`<bit>`), Chebyshev king distance, dense 841 KiB Fancy Magic Bitboard / BMI2 PEXT slider tables.
- **`src/zobrist.{hpp,cpp}` & `src/position.{hpp,cpp}`** — Transactional FEN validation (rejects illegal opponent-in-check / rank-1&8 pawns / invalid castling without corrupting state), FIDE Art. 9.2 en-passant Zobrist canonicalization, exact root-inclusive repetition detection (`dist <= searchPly` + `limit >= 2`), and O(1) pre-make `Position::gives_check(Move)`.
- **`src/movegen.{hpp,cpp}`** — Bulk pseudo-legal/legal move generator (`ALL` and `CAPTURES`), `perft`, root divide, and 6-position `perftsuite` (31,457,209 leaf nodes).
- **`src/tt.{hpp,cpp}`** — 16-byte cache-aligned lockless XOR-verified Zobrist TT (`1–4096 MB`), 128-bit fastrange indexing, prefetch, mate-ply normalization, generation-aware replacement, `hashfull`.
- **`src/eval.{hpp,cpp}`** — Self-contained tapered evaluation with per-thread lock-free **16K Pawn Hash Table**, backward/isolated/doubled/connected pawns, dynamic passed pawns (blockaders, Tarrasch rook-behind-passer, endgame king proximity), knight/bishop outposts, rook battery X-ray mobility, tactical piece threats (pawn attacks, safe pawn pushes, minor-on-major, hanging pieces), overhauled **King Safety** (shelter deficit, enemy pawn storm, safe Q/R/N/B checks, quadratic danger up to 420 cp), **Endgame Draw Scaling** (OCB, pawnless minor edges, wrong-colored rook pawn), and `NnueAdapter` (`EvalFile`) hook.
- **`src/search.{hpp,cpp}`** — Iterative deepening, aspiration windows, PVS/negamax, QSearch (`rawEval`-anchored delta pruning + MVV-LVA + X-ray SEE), pre-make check-guarded LMP/futility/SEE pruning, pawn-threat escape protection, zugzwang-guarded NMP with high-depth verification, **Countermove Heuristic**, L2-dense **1-ply Continuation History**, **Pawn Correction History**, Lazy SMP (`1–64` threads), and **Node-Effort + Score-Drop Time Management** (`10+0.1s` / `60+0.6s`).
- **`src/uci.{hpp,cpp}` & `src/main.cpp`** — Unbuffered async UCI loop (`uci`, `isready`, `ucinewgame`, `position`, `go`, responsive `stop`, `quit`, `Hash`, `Threads`, `Move Overhead`, `EvalFile`, `Clear Hash`) + `perft`, `perftsuite`, `bench`, `eval`, `d`.

## Verification & `fastchess` Gauntlet

```sh
./muon perftsuite       # 6 canonical FIDE positions (31,457,209 total leaf nodes)
./muon bench 10         # Deterministic 12-position search node signature & NPS

# Run UHO_4060_v3.epd blitz match or SPRT via fastchess (10+0.1s)
fastchess \
  -engine cmd=./muon name="Muon 1.1" option.Hash=64 option.Threads=1 "option.Move Overhead=15" \
  -engine cmd=./sf-2850 name="SF-2850" option.Hash=64 option.Threads=1 \
  -openings file=UHO_4060_v3.epd format=epd order=random \
  -each tc=10+0.1 timemargin=50 \
  -rounds 100 -games 2 -repeat -recover -concurrency 4 \
  -pgnout file=muon_1.1_vs_sf2850.pgn
```

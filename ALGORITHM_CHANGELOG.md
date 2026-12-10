# Muon 1.1D — Algorithm & Engine Changelog (vs. Muon 1.1C)

- **Version:** `1.1D` (compared against `1.1C` / `e7bd091` baseline)
- **Modified areas:** `src/eval.*`, `src/search.*`, `src/types.hpp`, `src/tt.*`, `src/uci.*`, `src/main.cpp`, `src/thread.hpp`

## Overview

Muon 1.1D builds on Muon 1.1C's proven search pruning baseline while upgrading **endgame knowledge**, **positional evaluation**, **time allocation on complex positions**, and **platform stability** (especially on macOS/Apple Silicon).

Unlike an intermediate test patch that tried adding draw contempt, tightening Null Move Pruning, and cutting off deep iterations early—which hurt both depth and match results—the final 1.1D release keeps draw evaluation neutral (`0 cp`), restores 1.1C's Null Move Pruning rules, and invests saved clock time into contested positions.

---

## What Changed Over Muon 1.1C

### 1. Smarter Evaluation (`src/eval.cpp`, `src/eval.hpp`)
- **Exact K+P vs. K Endgame Bitbase:** Precomputes all `196,608` King-and-Pawn vs. King positions at startup so Muon immediately knows whether a single-pawn endgame is a forced win or a theoretical draw.
- **Middlegame Space & Bishop Color Penalties:** Added a central space-control term for middlegames and small penalties when a lone bishop's own pawns are stuck on the same square color as the bishop.
- **Absolute Pins, Pawn Phalanxes & Candidate Passers:** Added fast detection of pieces pinned to the enemy king, extra bonuses for side-by-side advanced pawn pairs (phalanges), candidate passed-pawn bonuses, and a bonus for connected rooks.
- **Virtual King-Safety Checks:** Penalizes boxed-in kings that have `0` or `1` safe escape squares during an enemy attack.
- **Updated Endgame Values & Draw Scaling:**
  - Adjusted endgame piece weights (`EG_VALUE`: Knight `286`, Bishop `304`, Rook `514`, Queen `942`).
  - Improved draw scaling for opposite-colored bishop endings (using pawn file span) and `KR+P vs. KR` Philidor positions where the defending king stands in front of the pawn.
  - Refined the endgame king-drift penalty and added a small penalty for keeping a king passive on the back rank in quiet endings.
  - Delayed the 50-move-rule evaluation fade-out from `halfmove_clock >= 20` to `>= 50` so long endgame maneuvers keep clear positional guidance.

### 2. Search & Time Management (`src/search.cpp`, `src/search.hpp`)
- **More Time for Complex Positions:** Lowered the base moves-to-go divisor from `28` to `24` (while keeping early-opening conservation and strict low-clock safety limits below `1.2s` and `4.0s`), raised soft time usage from `75%` to `84%` of base (`30%` soft cap), and lifted the complexity scaling ceiling from `225%` to `245%` so difficult positions search deeper.
- **7th-Rank Passed-Pawn Awareness:** Protected safe passed-pawn pushes to the 6th/7th rank from shallow pruning, reduced their Late Move Reductions (`-1.0` ply), and added a `+1` ply extension on PV/TT-PV nodes in low-phase endgames.
- **50-Move Transposition Safety:** Disabled Transposition Table cutoffs when `halfmove_clock >= 96` so cached scores cannot hide an imminent 50-move draw.
- **Memory Prefetching:** Added pawn-hash prefetching alongside Transposition Table prefetching before recursive calls.
- **Clean Draw & Null-Move Discipline:** Tested and rejected dynamic contempt and tighter Null Move Pruning restrictions, keeping draws strictly at `0 cp` and preserving 1.1C's NMP material and depth-12 verification rules.

### 3. Speed, Stability & UCI Features (`src/types.hpp`, `src/thread.hpp`, `src/tt.*`, `src/uci.*`)
- **8 MiB Search Thread Stacks (`ManagedThread`):** Replaced raw `std::thread` spawns with an explicit 8 MiB stack wrapper so deep searches never risk stack overflow on macOS (`512 KiB` default stack).
- **Packed `Score` & Cache-Aligned Pawn Table:** Packed middlegame/endgame scores into a single 32-bit integer for faster arithmetic and aligned `PawnEntry` slots to 32 bytes.
- **MultiPV Support & Safer TT Score Packing:** Added UCI `MultiPV` (`1..64`) support, tightened mate-score bounds stored in the Transposition Table, and removed the unused `EvalFile` placeholder option.

---

## Verification & Match Results

- **Build:** Compiled cleanly with `g++ -std=c++20 -O3 -march=native -flto=auto` (0 warnings, 0 errors).
- **Move Generation (`./muon perftsuite`):** Passed all 6 positions (`31,457,209` nodes total).
- **Deterministic Benchmark (`./muon bench 10`):** `467,589` nodes searched (`~1.73 MNPS`).

### Gauntlet Performance (`10+0.1s`, `360` games, `1 Thread`, `64 MB Hash`, `UHO_4060_v3`)

| Matchup | Record (W/D/L) | Score % | Elo Diff (95% CI) | LOS | Notes |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **Muon 1.1D vs. Muon 1.1C** | `36 / 61 / 23` | `55.4%` | **`+37.8 +- 43.6`** | `95.7%` | `+12.6%` higher Black score (`43.8%` vs. `31.2%`) |
| **Muon 1.1D vs. Stockfish 2850** | `53 / 20 / 47` | `52.5%` | **`+17.4 +- 56.8`** | `72.6%` | `78.6%` middlegame score (`21/2/5`) |
| **Muon 1.1C vs. Stockfish 2850** | `50 / 17 / 53` | `48.8%` | `-8.7 +- 57.6` | `38.4%` | `69.6%` middlegame score (`18/3/7`) |

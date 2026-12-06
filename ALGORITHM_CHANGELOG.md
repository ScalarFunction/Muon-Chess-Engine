# Revert 1.1B Search Relaxations

- **Date:** 2026-12-01
- **Base commit:** `e7bd091` (Muon 1.1A)
- **Modified files:** `src/search.cpp` only

## What Happened

In `10+0.1s` testing against Muon 1.1A, the 1.1B changes caused the search tree to grow too large. Nodes on `bench 10` more than doubled (`450,481` -> `984,104`), search speed dropped, and playing strength fell by **83 Elo**.

Three changes in `src/search.cpp` kept too many weak or slow branches in the search:

1. **Quiescence search** checked losing captures by default instead of skipping them right away.
2. **Reverse Futility Pruning (RFP)** turned off at shallow depths (`1-2`) whenever a threat was present.
3. **A new `answersThreat` rule** exempted quiet moves from shallow pruning and reduced how much Late Move Reductions (LMR) trimmed them.

## What Changed

All search pruning rules in `src/search.cpp` have been restored to match Muon 1.1A, while keeping the newer evaluation terms in `src/eval.cpp`:

- **Quiescence search (`qsearch`):** Brought back the strict Static Exchange Evaluation check (`see_ge(pos, m, 0)`) so losing captures are skipped immediately, and removed the recapture and `standPat` margin workarounds.
- **Reverse Futility Pruning (`negamax`):** Restored the 1.1A margin values (`{0, 75, 150, 225, 300, 375, 450, 525}`), set the improving-position discount back to `55`, and removed the depth `1-2` threat check.
- **Futility pruning (`negamax`):** Restored the 1.1A margin values (`{0, 125, 240, 360, 485}`) and raised the pruning depth limit back to `4`.
- **Losing capture pruning:** Tightened the capture check from `-140 * depth` back to `-90 * depth`.
- **Removed `answersThreat`:** Removed the `threatSquares` bitboard calculation and its exemptions across Late Move Pruning (LMP), futility pruning, history pruning, and LMR.
- **Cleanup:** Restored the original 1.1A ProbCut comment and kept local variable placement tidy.

Everything else (`src/eval.cpp`, move generation, transposition table, move ordering, and the 15 ms `Move Overhead` default) was left untouched.

## Verification

- **Build:** Compiled cleanly with `g++ -std=c++20 -O3 -march=native -flto=auto` with 0 warnings and 0 errors.
- **Move generation (`./muon perftsuite`):** Passed all 6 positions (`31,457,209` nodes total).
- **File check:** `src/search.cpp` is byte-for-byte identical to 1.1A (`md5: 2fc88e1b551063c7ba333cf390139068`); only `src/eval.cpp` differs from `e7bd091`.

### Benchmark (`./muon bench 10`)

| Build | Nodes Searched | Speed (MNPS) | Notes |
| :--- | :---: | :---: | :--- |
| **1.1A (stock)** | 450,481 | ~1.73 | Baseline |
| **1.1B (before fix)** | 984,104 | ~1.45 | Search tree explosion (-83 Elo) |
| **This commit** | 500,909 | ~1.95 | 1.1A search + updated evaluation |

> **Why node count is ~50k above 1.1A:** Because `src/search.cpp` matches 1.1A, the extra ~50k nodes come from the updated evaluation logic in `src/eval.cpp`, which remains active in this build.
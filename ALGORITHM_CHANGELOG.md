```markdown
# Revert 1.1B2 Search Relaxations

- **Date:** 2026-12-01
- **Base commit:** `e7bd091` (Muon 1.1A)
- **Modified files:** `src/search.cpp` only

## What Happened

In 10+0.1s blitz testing against Muon 1.1A, the 1.1B2 changes caused the search tree to blow up: benchmark nodes more than doubled (`450,481` → `984,104`), search speed dropped, and playing strength fell by **83 Elo**.

The slowdown came from three well-intentioned tweaks in `src/search.cpp` that kept too many bad moves in the search tree:
1. **Quiescence search** started looking at losing captures by default instead of filtering them out.
2. **Reverse Futility Pruning (RFP)** was disabled at shallow depths (`1–2`) whenever any threat was detected.
3. **A new `answersThreat` check** exempted quiet moves from shallow pruning and reduced their depth reductions.

## What Changed

All search pruning rules in `src/search.cpp` have been restored to match Muon 1.1A, while keeping all evaluation improvements in `src/eval.cpp`:

- **Quiescence search (`qsearch`):** Brought back the strict Static Exchange Evaluation (`see_ge(pos, m, 0)`) filter so losing captures are dropped immediately, and removed the recapture/margin bypasses.
- **Reverse Futility Pruning (`negamax`):** Restored the 1.1A margin table (`{0, 75, 150, 225, 300, 375, 450, 525}`), set the improving-position bonus back to `55`, and removed the depth `1–2` threat check.
- **Futility pruning (`negamax`):** Restored the 1.1A margin table (`{0, 125, 240, 360, 485}`) and raised the max depth back to `4`.
- **Bad-capture pruning:** Tightened the SEE threshold back from `-140 * depth` to `-90 * depth`.
- **Removed `answersThreat`:** Stripped out the `threatSquares` bitboard calculation and its exemptions across LMP, futility pruning, history pruning, and LMR.
- **Cleanup:** Restored the original ProbCut comment from 1.1A.

Everything else (`src/eval.cpp`, move generation, transposition table, move ordering, and the 15 ms `Move Overhead` default) was left untouched.

## Verification

- **Build:** Compiled cleanly with `g++ -std=c++20 -O3 -march=native -flto=auto` (0 warnings).
- **Move generation (`./muon perftsuite`):** All 6 positions passed (`31,457,209` nodes).
- **Diff check:** `src/search.cpp` is byte-identical to 1.1A (`md5: 2fc88e1b551063c7ba333cf390139068`); only `src/eval.cpp` differs from `e7bd091`.

### Benchmark (`./muon bench 10`)

| Build | Nodes Searched | Speed (MNPS) | Notes |
| :--- | :---: | :---: | :--- |
| **1.1A (stock)** | 450,481 | ~1.73 | Baseline |
| **1.1B2 (before fix)** | 984,104 | ~1.45 | Search tree explosion (-83 Elo) |
| **This commit** | 500,909 | ~1.95 | 1.1A search + 1.1B2 evaluation |

> **Note on node count:** Because `src/search.cpp` is identical to 1.1A, the extra ~50k nodes compared to stock 1.1A come entirely from the updated evaluation terms in `src/eval.cpp` (which remain active).
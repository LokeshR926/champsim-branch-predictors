# ChampSim Branch Predictors (`TAGE`, `L-TAGE`, `TAGE-SC`)

Standalone collection of branch predictors for [ChampSim](https://github.com/ChampSim/ChampSim), containing:
1. **Upstream ChampSim baseline predictors** (included for reference and fair side-by-side comparison).
2. **My custom branch predictor implementations** (`tage`, `ltage`, `tage_sc`).

> **Note:** This is a standalone repository and is **not** merged into upstream ChampSim directly. You can drop these predictors into any compatible ChampSim checkout without altering upstream history.

---

## Clear Attribution: Upstream vs. My Work

| Folder | Predictor | Origin | Description |
|---|---|---|---|
| `baseline/bimodal/` | `bimodal` | **Already in ChampSim (upstream)** | Standard 2-bit saturating counter bimodal predictor |
| `baseline/gshare/` | `gshare` | **Already in ChampSim (upstream)** | Global-history XOR-indexed branch predictor |
| `baseline/perceptron/` | `perceptron` | **Already in ChampSim (upstream)** | Neural perceptron branch predictor |
| `baseline/hashed_perceptron/` | `hashed_perceptron` | **Already in ChampSim (upstream)** | Hashed perceptron branch predictor |
| `predictors/tage/` | `tage` | **Developed by me (`LokeshR926`)** | 8-component TAGE (8K bimodal + 7×512 tagged, `O(1)` folded history up to 256 bits, PC-bit path history, `use_alt_on_na`, periodic reset) |
| `predictors/ltage/` | `ltage` | **Developed by me (`LokeshR926`)** | 13-component L-TAGE (16K bimodal + 12 tagged tables, folded history up to 640 bits, 256-entry 4-way set-associative loop predictor) |
| `predictors/tage_sc/` | `tage_sc` | **Developed by me (`LokeshR926`)** | 8-component TAGE + Statistical Corrector (Bias + 4 global GEHL + 1 local table, 512 entries each) |

All upstream baseline predictors under `baseline/` are preserved from [ChampSim/ChampSim](https://github.com/ChampSim/ChampSim) under the Apache-2.0 license (see [`LICENSE`](LICENSE)).

---

## Directory Structure

```text
champsim-branch-predictors/
├── baseline/                  # Upstream ChampSim predictors (reference only)
│   ├── bimodal/
│   ├── gshare/
│   ├── perceptron/
│   └── hashed_perceptron/
├── predictors/                # Custom predictors developed in this repo
│   ├── tage/
│   ├── ltage/
│   └── tage_sc/
├── configs/                   # Example ChampSim JSON configurations
│   ├── tage_config.json
│   └── tage_sc_config.json
├── results/
│   └── benchmark_results.csv  # 7-benchmark evaluation data (5M warmup / 10M sim)
├── scripts/
│   └── reproduce.sh           # Install predictors into ChampSim, build & run
├── LICENSE
└── README.md
```

---

## Verified Benchmark Results (5M Warmup / 10M Simulation, No Prefetchers)

Evaluated across **7 SPEC CPU benchmarks** (3 INT + 4 FP) with zero state mismatches across all 21 TAGE-family runs (`results/benchmark_results.csv`).

### Per-Benchmark MPKI (lower is better)

| Benchmark | Suite | `hashed_perceptron` *(upstream)* | `tage_sc` *(mine)* | `tage` *(mine)* | `ltage` *(mine)* |
|---|---|---:|---:|---:|---:|
| `400.perlbench-41B` | INT | 6.2820 | 6.3690 | 6.4850 | **5.8800** |
| `600.perlbench_s-210B` | INT | 1.8780 | 1.8190 | 1.8570 | **1.8020** |
| `464.h264ref-30B` | INT | 0.0659 | 0.0595 | 0.0591 | **0.0520** |
| `416.gamess-875B` | FP | 1.2360 | 1.3090 | 1.4590 | **1.2150** |
| `433.milc-127B` | FP | 0.0000 | 0.0000 | 0.0000 | 0.0000 |
| `437.leslie3d-134B` | FP | 0.0199 | 0.0173 | 0.0173 | **0.0000** |
| `470.lbm-1274B` | FP | 0.0287 | 0.0285 | 0.0285 | **0.0007** |

### Geometric Mean Summary

| Suite | Predictor | GMean IPC | vs `hashed_perceptron` | GMean MPKI | Mean Acc% |
|---|---|---:|---:|---:|---:|
| **ALL (7)** | `hashed_perceptron` *(upstream)* | 1.0054 | +0.00% | 0.0475\* | 99.15% |
| **ALL (7)** | `tage_sc` *(mine)* | 1.0045 | −0.09% | 0.0461\* | 99.14% |
| **ALL (7)** | `tage` *(mine)* | 1.0034 | −0.20% | 0.0471\* | 99.11% |
| **ALL (7)** | **`ltage` *(mine)*** | **1.0063** | **+0.09%** | **0.0065\*** | **99.23%** |
| **INT (3)** | `hashed_perceptron` *(upstream)* | 1.3587 | +0.00% | 0.9195 | 98.55% |
| **INT (3)** | `tage_sc` *(mine)* | 1.3578 | −0.07% | 0.8834 (−3.9%) | 98.56% |
| **INT (3)** | `tage` *(mine)* | 1.3565 | −0.16% | 0.8928 (−2.9%) | 98.53% |
| **INT (3)** | **`ltage` *(mine)*** | **1.3620** | **+0.25%** | **0.8198 (−10.8%)** | **98.64%** |

*\*`433.milc-127B` (all predictors) and `437.leslie3d-134B` (`ltage`) hit `0.0000` MPKI, so those entries were floored at `1e-6` for the ALL (7) geometric mean. The INT (3) row has no flooring.*

### `ltage` Loop Predictor Accuracy

| Benchmark | Loop Predictions | Correct | Wrong | Accuracy |
|---|---:|---:|---:|---:|
| `400.perlbench-41B` | 20,303 | 19,832 | 471 | **97.7%** |
| `600.perlbench_s-210B` | 707 | 686 | 21 | **97.0%** |
| `464.h264ref-30B` | 140,296 | 140,269 | 27 | **100.0%** |
| `416.gamess-875B` | 122,380 | 121,285 | 1,095 | **99.1%** |
| `433.milc-127B` | 314,684 | 314,684 | 0 | **100.0%** |
| `437.leslie3d-134B` | 391,042 | 391,042 | 0 | **100.0%** |

---

## How to Use These Predictors in Your ChampSim Project

1. Clone ChampSim (if you haven't already):
   ```bash
   git clone https://github.com/ChampSim/ChampSim.git
   cd ChampSim
   ```
2. Copy the custom predictor(s) you want into `ChampSim/branch/`:
   ```bash
   cp -r /path/to/champsim-branch-predictors/predictors/tage branch/
   cp -r /path/to/champsim-branch-predictors/predictors/ltage branch/
   cp -r /path/to/champsim-branch-predictors/predictors/tage_sc branch/
   ```
3. In your ChampSim JSON config (e.g., `champsim_config.json`), set:
   ```json
   "branch_predictor": "ltage"
   ```
   (or `"tage"`, `"tage_sc"`, or any upstream baseline: `"bimodal"`, `"gshare"`, `"perceptron"`, `"hashed_perceptron"`).
4. Configure, build, and run:
   ```bash
   ./config.sh champsim_config.json
   make -j$(nproc)
   ./bin/champsim --warmup-instructions 5000000 --simulation-instructions 10000000 /path/to/trace.champsimtrace.xz
   ```

---

## How to Reproduce the Results (One Command)

Use [`scripts/reproduce.sh`](scripts/reproduce.sh) to copy `tage`, `ltage`, and `tage_sc` into a ChampSim directory, build a chosen predictor, and run a trace:

```bash
./scripts/reproduce.sh /path/to/ChampSim ltage /path/to/400.perlbench-41B.champsimtrace.xz
```

Optional 4th and 5th arguments override warmup and simulation instruction counts (defaults: `5000000` and `10000000`).

---

## Key Design Improvements Included in v2 (`tage` & `ltage`)

- **Base-miss allocation:** Allocates into longer-history tagged tables on *any* misprediction (including base bimodal misses).
- **`O(1)` folded history:** Tracks full 256-bit (`tage`) / 640-bit (`ltage`) global history without per-branch bit loops or heap allocations.
- **Path history with PC bits:** Shifts `(pc >> 2) & 1` into `path_history` instead of duplicating direction bits.
- **Conditional-only training & pre-update checks:** Filters `last_branch_result()` to `BRANCH_CONDITIONAL`, caches prediction metadata, uses an explicit `valid` bit, initializes `ctr = taken ? 0 : -1`, and updates `u` / `use_alt_on_na` from pre-update predictions.
- **Hardware-style loop predictor (`ltage`):** Direct 64-set × 4-way set-associative loop table with no `unordered_map`, no recursion, and proper confidence reset on early/not-taken exits.
- **Built-in telemetry:** Destructors print tag hit rate, base fallback rate, allocations, loop accuracy, SC overrides, and state mismatches.

---

## License

Apache License 2.0 — see [`LICENSE`](LICENSE). Baseline predictors under `baseline/` are from upstream [ChampSim](https://github.com/ChampSim/ChampSim).

#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 3 ]]; then
  echo "Usage: $0 <CHAMPSIM_DIR> <PREDICTOR> <TRACE_PATH> [WARMUP_INSTR] [SIM_INSTR]"
  echo "  PREDICTOR: bimodal | gshare | perceptron | hashed_perceptron | tage | ltage | tage_sc"
  exit 1
fi

CHAMPSIM_DIR="$(realpath "$1")"
PREDICTOR="$2"
TRACE_PATH="$(realpath "$3")"
WARMUP="${4:-5000000}"
SIM="${5:-10000000}"
REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if [[ ! -d "$CHAMPSIM_DIR/branch" ]]; then
  echo "Error: $CHAMPSIM_DIR does not look like a ChampSim repository."
  exit 1
fi

# Install custom predictors (upstream baselines are already present in ChampSim)
for p in tage ltage tage_sc; do
  rm -rf "$CHAMPSIM_DIR/branch/$p"
  cp -r "$REPO_DIR/predictors/$p" "$CHAMPSIM_DIR/branch/$p"
done

TMP_CFG="$(mktemp /tmp/champsim_bp_XXXX.json)"
trap 'rm -f "$TMP_CFG"' EXIT

python3 - "$REPO_DIR/configs/tage_config.json" "$TMP_CFG" "$PREDICTOR" << 'PYEOF'
import json, sys
src, dst, bp = sys.argv[1], sys.argv[2], sys.argv[3]
cfg = json.load(open(src))
cfg["executable_name"] = f"champsim_{bp}"
cfg["ooo_cpu"][0]["branch_predictor"] = bp
json.dump(cfg, open(dst, "w"), indent=2)
PYEOF

cd "$CHAMPSIM_DIR"
./config.sh "$TMP_CFG"
make -j"$(nproc)"
./bin/"champsim_${PREDICTOR}" \
  --warmup-instructions "$WARMUP" \
  --simulation-instructions "$SIM" \
  "$TRACE_PATH"

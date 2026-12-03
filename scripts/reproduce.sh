#!/bin/bash
# Reproduce the QuotaMesh results with one command. Run it on the "central"
# machine of hosts.txt, inside tmux (see INSTALL_KHOURY.md):
#
#   bash scripts/reproduce.sh quick    1 rep, 10 s runs  -> results_quick/  (smoke test)
#   bash scripts/reproduce.sh full     3 reps, 60 s runs -> results/        (the report's setup)
#
# Steps: make, ./tests, scripts/preflight.sh, scripts/run_all.sh (the whole
# experiment matrix), scripts/analyze.py. The build comes before preflight
# because preflight checks the binaries.
#
# Resumable: finished runs have a DONE marker and are skipped, so after an
# interruption (lost SSH, Ctrl-C, reboot) run the same command again.
#
# Environment (defaults): HOSTS=<project>/hosts.txt  BASE_PORT=21300
#   RESULTS=<project>/results_quick (quick) or <project>/results (full)
#   SKIP_PREFLIGHT=0   1: continue even if preflight reports a FAIL

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MODE=${1:-}
case "$MODE" in
	quick) REPS=1; D=10; RESULTS=${RESULTS:-$ROOT/results_quick}; MIN_FREE_MB=200 ;;
	full)  REPS=3; D=60; RESULTS=${RESULTS:-$ROOT/results};       MIN_FREE_MB=1000 ;;
	*) sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2 ;;
esac
HOSTS=${HOSTS:-$ROOT/hosts.txt}
BASE_PORT=${BASE_PORT:-21300}
SKIP_PREFLIGHT=${SKIP_PREFLIGHT:-0}
export REPS RESULTS HOSTS BASE_PORT

mkdir -p "$RESULTS/logs" || exit 1
LOG=$RESULTS/reproduce_$MODE.log	# not under logs/: analyze.py reads */rep*
exec > >(tee -a "$LOG") 2>&1	# keep a copy of everything printed here

fmt() { printf '%dh%02dm' $(($1 / 3600)) $((($1 % 3600) / 60)); }
step() { echo; echo "=== [$(date +%H:%M:%S)] $*"; }

# Time estimate, with the same run count as run_all.sh: per rep, 12 accuracy
# runs (+6 if hosts.txt has 8 gateways), 4 interval-sweep runs, 3 fault runs
# and up to 30 throughput runs. ~25 s per run goes to startup and shutdown.
NG=$(awk '$1 == "gateway"' "$HOSTS" 2> /dev/null | wc -l)
NFIXED=19
[ "$NG" -ge 8 ] && NFIXED=25
NRUNS=$(((NFIXED + 30) * REPS))
EST=$((NRUNS * (D + 25)))
echo "QuotaMesh reproduce ($MODE): $REPS rep(s), ${D} s per run, up to $NRUNS runs"
if [ "$MODE" = quick ]; then
	echo "  estimated time: about 15-30 minutes (14 min on the report's machines)"
else
	echo "  estimated time: about $(fmt $EST) (less if the throughput sweep stops early)"
fi
echo "  results: $RESULTS    hosts: $HOSTS    base port: $BASE_PORT"
echo "  log of this script: $LOG"
if [ "$MODE" = full ] && [ -z "${TMUX:-}" ] && [ -z "${STY:-}" ]; then
	echo "  NOTE: not inside tmux/screen; if your SSH session drops, the run stops."
	echo "        Start 'tmux new -s qm' and run this again (finished runs are kept)."
fi
T0=$(date +%s)

step "1/5 build (make)"
(cd "$ROOT" && make) || { echo "ERROR: build failed"; exit 1; }

step "2/5 unit tests (./tests)"
TOUT=$(cd "$ROOT" && ./tests 2>&1)
echo "$TOUT" | tail -3
if ! echo "$TOUT" | grep -q "ALL TESTS PASSED"; then
	echo "ERROR: unit tests failed (run ./tests to see which one)"
	exit 1
fi

step "3/5 preflight"
if ! RUN_TESTS=0 MIN_FREE_MB=$MIN_FREE_MB bash "$ROOT/scripts/preflight.sh"; then
	if [ "$SKIP_PREFLIGHT" = 1 ]; then
		echo "preflight failed, continuing anyway (SKIP_PREFLIGHT=1)"
	else
		echo "ERROR: preflight failed. Fix the FAIL lines above (INSTALL_KHOURY.md, Troubleshooting) and rerun."
		exit 1
	fi
fi

step "4/5 experiment matrix (scripts/run_all.sh $D)"
bash "$ROOT/scripts/run_all.sh" "$D"
MATRIX_STATUS=$?

step "5/5 analysis (scripts/analyze.py)"
if command -v python3 > /dev/null 2>&1; then
	python3 "$ROOT/scripts/analyze.py" "$RESULTS"
else
	echo "python3 not found: skipped. Run later: python3 scripts/analyze.py $RESULTS"
fi

echo
echo "=== finished in $(fmt $(($(date +%s) - T0)))"
if [ $MATRIX_STATUS != 0 ]; then
	echo "  WARNING: some runs FAILED (see the [n/N] lines above and $RESULTS/logs/)."
	echo "  Run the same command again to retry only the failed or missing runs."
fi
echo "  summary:  $RESULTS/summary.csv   (one row per experiment, mean/min/max over reps)"
echo "  per run:  $RESULTS/runs.csv"
if ls "$RESULTS"/plots/*.png > /dev/null 2>&1; then
	echo "  plots:    $RESULTS/plots/"
else
	echo "  plots:    none (matplotlib missing? see INSTALL_KHOURY.md, step 6)"
fi
echo "  compare with the report's numbers: $ROOT/final_results/summary.csv and final_results/plots/"
[ $MATRIX_STATUS = 0 ]

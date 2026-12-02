#!/bin/bash
# Run the full QuotaMesh experiment matrix. Run it on the "central" machine of
# hosts.txt, ideally inside tmux/screen (it takes hours):
#
#   scripts/run_all.sh [duration_s]          (default 60)
#
#   accuracy+latency  {local,central,gossip} x {hot,skewed} x N={2,4[,8]}, gossip_ms=50
#   interval sweep    gossip, skewed, N=4, gossip_ms = 10, 50, 100, 500
#   throughput        {central,gossip} x N={1,2,4}, uniform; per-user rate
#                     raised step by step until throughput stops rising
#                     (< 5% gain) or errors appear
#   faults            crash_gw (gossip), crash_central (central),
#                     partition (gossip); all N=4, skewed
#
# Every run is repeated REPS times. Runs that already finished (DONE marker)
# are skipped, so after an interruption just start it again.
#
# Environment (defaults): REPS=3  TP_RATES="10 20 40 80 160"  TP_WORKERS=64
#   TP_DURATION=<duration>  OVERHEAD_S=15 (per-run startup/shutdown, for the
#   time estimate)  RESULTS=<project>/results  HOSTS=<project>/hosts.txt
#   BASE_PORT=21300 (first port of the generated configs, see gen_config.sh)

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BASE_PORT=${BASE_PORT:-21300}
export BASE_PORT
D=${1:-${DURATION:-60}}
REPS=${REPS:-3}
TP_RATES=${TP_RATES:-"10 20 40 80 160"}
TP_WORKERS=${TP_WORKERS:-64}
TP_D=${TP_DURATION:-$D}
OVERHEAD_S=${OVERHEAD_S:-15}
HOSTS=${HOSTS:-$ROOT/hosts.txt}
RESULTS=${RESULTS:-$ROOT/results}
USERS=${USERS:-1000}
export HOSTS RESULTS USERS

NG=$(awk '$1 == "gateway"' "$HOSTS" | wc -l)
if [ "$NG" -lt 4 ]; then
	echo "ERROR: $HOSTS lists $NG gateway machines; the matrix needs at least 4" >&2
	exit 1
fi
NS="2 4"
[ "$NG" -ge 8 ] && NS="2 4 8"

# Fixed runs: "name mode N pattern gossip_ms fault"
FIXED=()
for mode in local central gossip; do
	for pattern in hot skewed; do
		for n in $NS; do FIXED+=("acc_${mode}_${pattern}_N$n $mode $n $pattern 50 none"); done
	done
done
for g in 10 50 100 500; do FIXED+=("sweep_gossip_skewed_N4_g$g gossip 4 skewed $g none"); done
FIXED+=("fault_crash_gw gossip 4 skewed 50 crash_gw")
FIXED+=("fault_crash_central central 4 skewed 50 crash_central")
FIXED+=("fault_partition gossip 4 skewed 50 partition")

TP_MODES="central gossip"
TP_NS="1 2 4"
n_rates=$(echo $TP_RATES | wc -w)
TOTAL_FIXED=$((${#FIXED[@]} * REPS))
TOTAL_TP_MAX=$((2 * 3 * n_rates * REPS))
TOTAL=$((TOTAL_FIXED + TOTAL_TP_MAX))
EST_S=$((TOTAL_FIXED * (D + OVERHEAD_S) + TOTAL_TP_MAX * (TP_D + OVERHEAD_S)))

fmt() { printf '%dh%02dm' $(($1 / 3600)) $((($1 % 3600) / 60)); }

mkdir -p "$RESULTS/logs"
echo "QuotaMesh experiment matrix: ${D}s per run, $REPS reps, N in {$NS}, gateways from $HOSTS"
echo "  $TOTAL_FIXED fixed runs + up to $TOTAL_TP_MAX throughput runs = up to $TOTAL runs"
echo "  estimated time: up to $(fmt $EST_S) (assuming ~${OVERHEAD_S}s startup/shutdown per run;"
echo "  less if throughput plateaus early). Per-run logs: $RESULTS/logs/"
echo

T_START=$(date +%s)
K=0
FAILED=0

# run_one <name> <mode> <N> <pattern> <gossip_ms> <duration> <rep> <fault> [VAR=value ...]
run_one() {
	local name=$1 mode=$2 n=$3 pattern=$4 g=$5 dur=$6 rep=$7 fault=$8
	shift 8
	K=$((K + 1))
	local t0=$(date +%s) status
	env "$@" bash "$ROOT/scripts/run_experiment.sh" "$name" "$mode" "$n" "$pattern" "$g" "$dur" "$rep" "$fault" \
		> "$RESULTS/logs/${name}_rep$rep.log" 2>&1
	status=$?
	local t1=$(date +%s)
	local summary
	summary=$(grep -E '^sent ' "$RESULTS/$name/rep$rep/loadgen.out" 2> /dev/null | head -1)
	if grep -q '^skip:' "$RESULTS/logs/${name}_rep$rep.log"; then
		summary="(already done, skipped)"
	elif [ $status != 0 ]; then
		FAILED=$((FAILED + 1))
		summary="FAILED (see $RESULTS/logs/${name}_rep$rep.log) $summary"
	fi
	local elapsed=$((t1 - T_START))
	local remaining=$(((TOTAL - K) * (D + OVERHEAD_S)))
	printf '[%3d/%d] %-34s rep%d %4ds  %s | elapsed %s, left <= %s\n' \
		$K $TOTAL "$name" $rep $((t1 - t0)) "$summary" "$(fmt $elapsed)" "$(fmt $remaining)"
}

# --- fixed matrix ------------------------------------------------------------
for spec in "${FIXED[@]}"; do
	set -- $spec
	for ((r = 1; r <= REPS; r++)); do
		run_one "$1" "$2" "$3" "$4" "$5" "$D" "$r" "$6"
	done
done

# --- throughput ----------------------------------------------------------------
# Uniform load, so every user stays under the limit until rate >= 100/s; the
# metric is decisions per second. Per-request CSVs are off (they would be
# hundreds of MB per run); loadgen still reports rate and latency percentiles.
for mode in $TP_MODES; do
	for n in $TP_NS; do
		best=0
		for rate in $TP_RATES; do
			sum=0; errs=0; cpu=""
			for ((r = 1; r <= REPS; r++)); do
				name="tp_${mode}_N${n}_r${rate}"
				run_one "$name" "$mode" "$n" uniform 50 "$TP_D" "$r" none \
					RATE=$rate WORKERS=$TP_WORKERS GW_LOG=0 LG_CSV=0
				out="$RESULTS/$name/rep$r/loadgen.out"
				got=$(awk '/^sent /{ gsub(/\(/, ""); print $4 }' "$out" 2> /dev/null)
				e=$(awk '/^allowed /{ print $6 }' "$out" 2> /dev/null)
				c=$(sed -n 's/^loadgen_cpu_percent=//p' "$out" 2> /dev/null)
				sum=$(awk -v s="$sum" -v g="${got:-0}" 'BEGIN { print s + g }')
				errs=$((errs + ${e:-1}))
				cpu="$cpu ${c:-?}"
			done
			mean=$(awk -v s="$sum" -v r="$REPS" 'BEGIN { printf "%.0f", s / r }')
			target=$((rate * USERS))
			note=""
			if awk -v m="$mean" -v t="$target" 'BEGIN { exit !(m < 0.95 * t) }'; then
				note=" BELOW TARGET: loadgen could not send faster (closed-loop workers or loadgen CPU"
				note="$note saturated; loadgen CPU% per rep:$cpu on $(nproc) cores). Throughput here is a lower bound."
			fi
			echo "    throughput $mode N=$n rate=$rate/user: mean $mean req/s (target $target), errors $errs.$note"
			if [ "$errs" -gt 0 ]; then
				echo "    -> errors appeared, stopping $mode N=$n"
				TOTAL=$((TOTAL - REPS * ($(echo $TP_RATES | tr ' ' '\n' | awk -v r=$rate '$1 > r' | wc -l))))
				break
			fi
			if awk -v m="$mean" -v b="$best" 'BEGIN { exit !(b > 0 && m < 1.05 * b) }'; then
				echo "    -> throughput stopped rising (< 5% over $best), stopping $mode N=$n"
				TOTAL=$((TOTAL - REPS * ($(echo $TP_RATES | tr ' ' '\n' | awk -v r=$rate '$1 > r' | wc -l))))
				break
			fi
			best=$(awk -v m="$mean" -v b="$best" 'BEGIN { print (m > b) ? m : b }')
		done
	done
done

echo
echo "finished $K runs in $(fmt $(($(date +%s) - T_START))), $FAILED failed"
echo "next: python3 scripts/analyze.py $RESULTS"
[ $FAILED = 0 ]

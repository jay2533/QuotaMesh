#!/bin/bash
# Run one QuotaMesh experiment (one repetition). Run it on the "central" machine
# of hosts.txt (the load generator runs here); gateways and central are started
# over SSH.
#
#   scripts/run_experiment.sh <name> <mode> <N> <pattern> <gossip_ms> <duration_s> <rep> [fault]
#
#   mode     local | central | gossip
#   pattern  uniform | skewed | hot
#   fault    none (default) | crash_gw | crash_central | partition
#              crash_gw      kill -9 gateway 1 at 1/3 of the run
#              crash_central kill -9 the central server at 1/3 of the run
#              partition     split gateways into two halves (2+2 for N=4) from
#                            1/3 to 2/3 of the run, using ctl drop/undrop
#
# Output: results/<name>/rep<rep>/
#   config.txt meta.txt events.csv
#   loadgen.csv.gz loadgen.out              (loadgen.csv when COMPRESS=0)
#   gw<i>.csv.gz gw<i>.out trace<i>.csv     (trace: gossip mode only)
#   central_srv.csv.gz central_srv.out      (central mode only)
#   DONE                                    (written only if the run succeeded)
# Every process writes its own files, so no two processes share a file.
# A finished run (DONE present) is skipped; an unfinished one is redone.
#
# Environment (defaults): USERS=1000 RATE=10 LIMIT=100 WORKERS=32
#   GW_LOG=1      gateways/central write per-decision CSVs
#   LG_CSV=1      loadgen writes its per-request CSV (0: summary only)
#   COMPRESS=1    gzip the big CSVs after the run
#   RESULTS=<project>/results   HOSTS=<project>/hosts.txt   BASE_PORT=21300

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)

usage() {
	sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//' >&2
	exit 2
}
[ $# -ge 7 ] && [ $# -le 8 ] || usage
NAME=$1; MODE=$2; N=$3; PATTERN=$4; GOSSIP_MS=$5; DURATION=$6; REP=$7; FAULT=${8:-none}

USERS=${USERS:-1000}
RATE=${RATE:-10}
LIMIT=${LIMIT:-100}
WORKERS=${WORKERS:-32}
GW_LOG=${GW_LOG:-1}
LG_CSV=${LG_CSV:-1}
COMPRESS=${COMPRESS:-1}
RESULTS=${RESULTS:-$ROOT/results}
ME=$(id -un)

case "$MODE" in local|central|gossip) ;; *) echo "ERROR: bad mode $MODE" >&2; usage ;; esac
case "$PATTERN" in uniform|skewed|hot) ;; *) echo "ERROR: bad pattern $PATTERN" >&2; usage ;; esac
case "$FAULT" in
	none|partition|crash_gw) ;;
	crash_central) [ "$MODE" = central ] || { echo "ERROR: crash_central needs mode central" >&2; exit 2; } ;;
	*) echo "ERROR: bad fault $FAULT" >&2; usage ;;
esac
if [ "$FAULT" = crash_gw ] && [ "$N" -lt 2 ]; then echo "ERROR: crash_gw needs N >= 2" >&2; exit 2; fi
if [ "$FAULT" = partition ] && [ "$MODE" != gossip -o "$N" -lt 2 ]; then
	echo "ERROR: partition needs mode gossip and N >= 2" >&2; exit 2
fi
for b in gateway central loadgen ctl; do
	[ -x "$ROOT/$b" ] || { echo "ERROR: $ROOT/$b not built (run make)" >&2; exit 1; }
done

OUT=$RESULTS/$NAME/rep$REP
if [ -f "$OUT/DONE" ]; then
	echo "skip: $OUT already done"
	exit 0
fi
rm -rf "$OUT"
mkdir -p "$OUT" || exit 1
CFG=$OUT/config.txt
bash "$ROOT/scripts/gen_config.sh" "$N" "$CFG" || exit 1

mapfile -t GW_HOST < <(awk '$2 == "gateway" { print $3 }' "$CFG")
mapfile -t GW_PORT < <(awk '$2 == "gateway" { print $4 }' "$CFG")
CENTRAL_HOST=$(awk '$2 == "central" { print $3 }' "$CFG")
CENTRAL_PORT=$(awk '$2 == "central" { print $4 }' "$CFG")

now_ms() { date +%s%3N; }
log() { echo "[$(date +%H:%M:%S)] $*"; }
event() { echo "$(now_ms),$1" >> "$OUT/events.csv"; }

{
	echo "name=$NAME"; echo "mode=$MODE"; echo "n=$N"; echo "pattern=$PATTERN"
	echo "gossip_ms=$GOSSIP_MS"; echo "duration=$DURATION"; echo "rep=$REP"; echo "fault=$FAULT"
	echo "users=$USERS"; echo "rate=$RATE"; echo "limit=$LIMIT"; echo "workers=$WORKERS"
	echo "loadgen_host=$(hostname)"; echo "loadgen_nproc=$(nproc 2>/dev/null || echo ?)"
	echo "start=$(date '+%Y-%m-%d %H:%M:%S')"
} > "$OUT/meta.txt"
echo "timestamp_ms,event" > "$OUT/events.csv"

# ---------------------------------------------------------------------------
# Running commands on (possibly remote) hosts
# ---------------------------------------------------------------------------

LOCAL_NAMES=" localhost 127.0.0.1 $(hostname) $(hostname -f 2>/dev/null) "
on_host() {	# on_host <host> <shell command>
	if [[ "$LOCAL_NAMES" == *" $1 "* ]]; then
		bash -c "$2"
	else
		ssh -n -o BatchMode=yes -o ConnectTimeout=5 "$1" "$2"
	fi
}

# Process patterns for pkill/pgrep -f. The [g] trick stops the pattern from
# matching the shell that runs pkill (its command line contains the pattern
# text, which does not match the regex).
gw_pat() { echo "$ROOT/[g]ateway $CFG $1 "; }
central_pat() { echo "$ROOT/[c]entral $CFG "; }
signal_pat() { on_host "$1" "pkill -$2 -u $ME -f '$3'" > /dev/null 2>&1; }	# host sig pattern
alive_pat() { on_host "$1" "pgrep -u $ME -f '$2'" > /dev/null 2>&1; }	# host pattern

port_open() {	# host port: is something accepting connections?
	timeout 2 bash -c "exec 3<>/dev/tcp/$1/$2" 2> /dev/null
}

all_hosts() { printf '%s\n' "${GW_HOST[@]}" "$CENTRAL_HOST" | sort -u; }

# Kill everything this script may have started (used on abort and at the end).
kill_all() {
	local sig=$1 i
	for ((i = 0; i < N; i++)); do signal_pat "${GW_HOST[$i]}" "$sig" "$(gw_pat $i)"; done
	signal_pat "$CENTRAL_HOST" "$sig" "$(central_pat)"
}
STARTED=0
LG_PID=""
on_exit() {
	if [ "$STARTED" = 1 ]; then
		[ -n "$LG_PID" ] && kill "$LG_PID" 2> /dev/null
		kill_all 9
	fi
}
trap on_exit EXIT
trap 'log "interrupted"; exit 130' INT TERM

# Leftovers from an aborted earlier run would hold our ports.
for h in $(all_hosts); do
	if alive_pat "$h" "$ROOT/([g]ateway|[c]entral) "; then
		log "WARNING: leftover QuotaMesh processes on $h, killing them"
		signal_pat "$h" 9 "$ROOT/([g]ateway|[c]entral) "
		sleep 1
	fi
done

# ---------------------------------------------------------------------------
# Start
# ---------------------------------------------------------------------------

log "$NAME rep$REP: mode=$MODE N=$N pattern=$PATTERN gossip_ms=$GOSSIP_MS duration=${DURATION}s fault=$FAULT rate=$RATE"
STARTED=1

if [ "$MODE" = central ]; then
	CLOG=""; [ "$GW_LOG" = 1 ] && CLOG="$OUT/central_srv.csv"
	on_host "$CENTRAL_HOST" "cd '$ROOT' && (nohup '$ROOT/central' '$CFG' $LIMIT $CLOG > '$OUT/central_srv.out' 2>&1 < /dev/null &)"
	for ((t = 0; t < 50; t++)); do port_open "$CENTRAL_HOST" "$CENTRAL_PORT" && break; sleep 0.2; done
	if ! port_open "$CENTRAL_HOST" "$CENTRAL_PORT"; then
		log "ERROR: central did not start on $CENTRAL_HOST:$CENTRAL_PORT (see central_srv.out)"
		exit 1
	fi
fi

for ((i = 0; i < N; i++)); do
	ARGS="'$CFG' $i $MODE $LIMIT"
	[ "$GW_LOG" = 1 ] && ARGS="$ARGS '$OUT/gw$i.csv'"
	if [ "$MODE" = gossip ]; then
		ARGS="$ARGS --gossip-ms $GOSSIP_MS --trace-user 0 --trace-csv '$OUT/trace$i.csv'"
	fi
	on_host "${GW_HOST[$i]}" "cd '$ROOT' && (nohup '$ROOT/gateway' $ARGS > '$OUT/gw$i.out' 2>&1 < /dev/null &)"
done

# Wait until every control port answers.
for ((i = 0; i < N; i++)); do
	ok=0
	for ((t = 0; t < 75; t++)); do
		if "$ROOT/ctl" "${GW_HOST[$i]}" $((GW_PORT[i] + 100)) status > /dev/null 2>&1; then ok=1; break; fi
		sleep 0.2
	done
	if [ $ok = 0 ]; then
		log "ERROR: gateway $i on ${GW_HOST[$i]} did not come up (see $OUT/gw$i.out)"
		exit 1
	fi
done

# Gateways start one after another, so early gossip attempts hit peers that
# are not up yet and back off for 1 s. Let that settle before resetting.
[ "$MODE" = gossip ] && sleep 1.5

for ((i = 0; i < N; i++)); do
	"$ROOT/ctl" "${GW_HOST[$i]}" $((GW_PORT[i] + 100)) reset-stats > /dev/null || log "WARNING: reset-stats failed on gateway $i"
done
event reset

# ---------------------------------------------------------------------------
# Load + fault injection
# ---------------------------------------------------------------------------

LG_ARGS="'$CFG' $USERS $RATE $DURATION $PATTERN '$OUT/loadgen.csv' $LIMIT --workers $WORKERS"
[ "$LG_CSV" = 1 ] || LG_ARGS="$LG_ARGS --no-csv"
[ "$FAULT" = crash_gw ] && LG_ARGS="$LG_ARGS --failover"	# clients retry on the live gateways
TIMECMD=""
[ -x /usr/bin/time ] && TIMECMD="/usr/bin/time -f loadgen_cpu_percent=%P"

event loadgen_start
eval "$TIMECMD '$ROOT/loadgen' $LG_ARGS" > "$OUT/loadgen.out" 2>&1 &
LG_PID=$!

third=$(awk -v d="$DURATION" 'BEGIN { print d / 3 }')
drop_pairs() {	# drop|undrop: cut every link between the two halves
	local cmd=$1 a b half=$((N / 2))
	for ((a = 0; a < half; a++)); do
		for ((b = half; b < N; b++)); do
			"$ROOT/ctl" "${GW_HOST[$a]}" $((GW_PORT[a] + 100)) $cmd $b > /dev/null || log "WARNING: ctl $cmd failed"
			"$ROOT/ctl" "${GW_HOST[$b]}" $((GW_PORT[b] + 100)) $cmd $a > /dev/null || log "WARNING: ctl $cmd failed"
		done
	done
}
case "$FAULT" in
	crash_gw)
		sleep "$third"
		signal_pat "${GW_HOST[1]}" 9 "$(gw_pat 1)"
		event crash_gw; log "fault: killed gateway 1" ;;
	crash_central)
		sleep "$third"
		signal_pat "$CENTRAL_HOST" 9 "$(central_pat)"
		event crash_central; log "fault: killed central" ;;
	partition)
		sleep "$third"
		drop_pairs drop; event partition_start; log "fault: partitioned {0..$((N/2-1))} | {$((N/2))..$((N-1))}"
		sleep "$third"
		drop_pairs undrop; event partition_end; log "fault: healed" ;;
esac

wait $LG_PID
event loadgen_end
LG_OK=0
grep -q '^wrote ' "$OUT/loadgen.out" && LG_OK=1
[ $LG_OK = 1 ] || log "ERROR: loadgen did not finish (see $OUT/loadgen.out)"

# ---------------------------------------------------------------------------
# Stop: SIGINT makes gateways/central write their CSVs, then exit
# ---------------------------------------------------------------------------

event stop
kill_all INT
for ((t = 0; t < 150; t++)); do	# up to 30 s for the CSVs to be written
	alive=0
	for h in $(all_hosts); do
		alive_pat "$h" "$ROOT/([g]ateway|[c]entral) $CFG " && { alive=1; break; }
	done
	[ $alive = 0 ] && break
	sleep 0.2
done
if [ $alive = 1 ]; then
	log "WARNING: processes still running 30 s after SIGINT, killing (their CSVs may be incomplete)"
	kill_all 9
fi
event stopped
STARTED=0

# Wait until the ports are free, so the next run can start right away.
for ((t = 0; t < 100; t++)); do
	busy=0
	for ((i = 0; i < N; i++)); do
		port_open "${GW_HOST[$i]}" "${GW_PORT[$i]}" && busy=1
		port_open "${GW_HOST[$i]}" $((GW_PORT[i] + 100)) && busy=1
	done
	[ "$MODE" = central ] && port_open "$CENTRAL_HOST" "$CENTRAL_PORT" && busy=1
	[ $busy = 0 ] && break
	sleep 0.2
done
[ $busy = 0 ] || log "WARNING: some ports still open after 20 s"

if [ "$COMPRESS" = 1 ]; then
	for f in "$OUT"/loadgen.csv "$OUT"/gw*.csv "$OUT"/central_srv.csv; do
		[ -f "$f" ] && gzip -f "$f"
	done
fi

grep -E '^(sent|allowed|latency_us) ' "$OUT/loadgen.out" | sed 's/^/    /'
if [ $LG_OK = 1 ]; then
	touch "$OUT/DONE"
	log "done: $OUT"
	exit 0
fi
exit 1

#!/bin/bash
# Check that this machine and every host in hosts.txt are ready for the
# experiments. Run it on the "central" machine of hosts.txt, from anywhere:
#
#   bash scripts/preflight.sh
#
# Prints PASS / WARN / FAIL for each check, with a "fix:" hint under every
# problem. Exit status is 0 when nothing FAILed (WARNs are allowed).
#
# Environment (defaults): HOSTS=<project>/hosts.txt  BASE_PORT=21300
#   MIN_FREE_MB=1000   free disk space needed next to the project folder
#   RUN_TESTS=1        run ./tests (0: only check that the binaries exist)

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOSTS=${HOSTS:-$ROOT/hosts.txt}
BASE_PORT=${BASE_PORT:-21300}
MIN_FREE_MB=${MIN_FREE_MB:-1000}
RUN_TESTS=${RUN_TESTS:-1}
ME=$(id -un)

NFAIL=0
NWARN=0
pass() { echo "  PASS  $1"; }
warn() { echo "  WARN  $1"; [ $# -ge 2 ] && echo "        fix: $2"; NWARN=$((NWARN + 1)); }
fail() { echo "  FAIL  $1"; echo "        fix: $2"; NFAIL=$((NFAIL + 1)); }
section() { echo; echo "== $1"; }

# Same rule as run_experiment.sh: these names mean "this machine, no SSH".
LOCAL_NAMES=" localhost 127.0.0.1 $(hostname) $(hostname -f 2>/dev/null) "
is_local() { [[ "$LOCAL_NAMES" == *" $1 "* ]]; }
on_host() {	# on_host <host> <shell command>; output and status of the command
	if is_local "$1"; then
		bash -c "$2"
	else
		timeout 20 ssh -n -o BatchMode=yes -o ConnectTimeout=5 "$1" "$2"
	fi
}

echo "QuotaMesh preflight"
echo "  project folder: $ROOT"
echo "  hosts file:     $HOSTS"
echo "  base port:      $BASE_PORT"
echo "  user:           $ME on $(hostname)"

# ---------------------------------------------------------------------------
section "Tools on this machine"
missing=""
for t in bash ssh timeout gzip pkill pgrep awk sed make g++; do
	command -v "$t" > /dev/null 2>&1 || missing="$missing $t"
done
if [ -z "$missing" ]; then
	pass "bash ssh timeout gzip pkill pgrep awk sed make g++ all found"
else
	fail "missing:$missing" "run this on a Khoury Linux machine (linux-0xx.khoury.northeastern.edu), not on login or your laptop"
fi

# ---------------------------------------------------------------------------
section "hosts.txt"
if [ ! -f "$HOSTS" ]; then
	fail "$HOSTS not found" "create it: one 'central <host>' line and at least 4 'gateway <host>' lines (see INSTALL_KHOURY.md)"
	echo; echo "preflight: $NFAIL failed, $NWARN warnings (stopped: no hosts file)"
	exit 1
fi
crlf=$(grep -l $'\r' "$HOSTS" "$ROOT"/scripts/*.sh "$ROOT"/scripts/*.py "$ROOT"/configs/*.txt 2> /dev/null)
if [ -z "$crlf" ]; then
	pass "no Windows (CRLF) line endings in hosts.txt, scripts/, configs/"
else
	fail "CRLF line endings in: $(echo $crlf)" "sed -i 's/\\r\$//' $(echo $crlf)"
fi
mapfile -t GWS < <(awk '$1 == "gateway" { print $2 }' "$HOSTS")
mapfile -t CENTRALS < <(awk '$1 == "central" { print $2 }' "$HOSTS")
NG=${#GWS[@]}
CENTRAL=${CENTRALS[0]:-}
if [ ${#CENTRALS[@]} -eq 1 ]; then
	pass "central machine: $CENTRAL"
else
	fail "${#CENTRALS[@]} 'central' lines (need exactly 1)" "edit $HOSTS: one line 'central <full hostname of this machine>'"
fi
if [ "$NG" -ge 4 ]; then
	pass "$NG gateway machines: ${GWS[*]}"
else
	fail "$NG gateway lines (the experiment matrix needs at least 4)" "edit $HOSTS: add 'gateway <full hostname>' lines for free machines"
fi
if [ -n "$CENTRAL" ]; then
	if is_local "$CENTRAL"; then
		pass "this machine is the central machine (the load generator runs here)"
	else
		warn "this machine ($(hostname)) is not the central host $CENTRAL" \
			"ssh to $CENTRAL and run the scripts there, or put this machine's full hostname on the central line"
	fi
fi
if ! [[ "$BASE_PORT" =~ ^[0-9]+$ ]] || [ "$BASE_PORT" -lt 1024 ] || [ "$BASE_PORT" -gt 65000 ]; then
	fail "BASE_PORT=$BASE_PORT is not a number in 1024..65000" "export BASE_PORT=21300 (or any free range)"
	BASE_PORT=21300
fi

ALL_HOSTS=$(printf '%s\n' "${CENTRALS[@]}" "${GWS[@]}" | awk 'NF' | sort -u)

# ---------------------------------------------------------------------------
section "Passwordless SSH (BatchMode, 5 s timeout)"
BAD=" "	# hosts that failed SSH; later checks skip them
for h in $ALL_HOSTS; do
	if is_local "$h"; then
		pass "$h (this machine, no SSH needed)"
		continue
	fi
	out=$(timeout 20 ssh -n -o BatchMode=yes -o ConnectTimeout=5 "$h" true 2>&1)
	st=$?
	if [ $st = 0 ]; then
		pass "$h"
		continue
	fi
	BAD="$BAD$h "
	case "$out" in
		*"Host key verification failed"*|*"authenticity of host"*)
			fail "$h: host key not accepted yet" "ssh -o StrictHostKeyChecking=accept-new $h true" ;;
		*"REMOTE HOST IDENTIFICATION HAS CHANGED"*)
			fail "$h: stored host key differs" "ssh-keygen -R $h   then   ssh -o StrictHostKeyChecking=accept-new $h true" ;;
		*"Permission denied"*)
			fail "$h: key login refused" "cat ~/.ssh/id_ed25519.pub >> ~/.ssh/authorized_keys; chmod 700 ~/.ssh; chmod 600 ~/.ssh/authorized_keys" ;;
		*"Could not resolve"*|*"Name or service not known"*)
			fail "$h: unknown hostname" "use the full name, e.g. linux-075.khoury.northeastern.edu, in $HOSTS" ;;
		*)
			fail "$h: no connection (status $st: $(echo "$out" | tail -1))" "the machine may be down; pick another one in $HOSTS (see INSTALL_KHOURY.md, 'Pick machines')" ;;
	esac
done
GOOD_HOSTS=$(for h in $ALL_HOSTS; do [[ "$BAD" == *" $h "* ]] || echo "$h"; done)

# ---------------------------------------------------------------------------
section "Project folder visible from every host (shared home)"
# Write a random token into the project folder and read it back on each host:
# this proves the hosts see this exact folder, not just a copy of it.
TOKEN_FILE=$ROOT/.preflight_token_$$
TOKEN="$(hostname)-$$-$RANDOM$RANDOM"
trap 'rm -f "$TOKEN_FILE"' EXIT
echo "$TOKEN" > "$TOKEN_FILE"
for h in $GOOD_HOSTS; do
	if is_local "$h"; then
		pass "$h (this machine)"
		continue
	fi
	got=$(on_host "$h" "cat '$TOKEN_FILE'" 2> /dev/null)
	if [ "$got" = "$TOKEN" ]; then
		pass "$h sees $ROOT"
	else
		fail "$h does not see $ROOT" "keep the project under your home directory (shared by all Khoury Linux machines), not /tmp or a local disk"
	fi
done
[ "$BAD" = " " ] || echo "  (skipped hosts without SSH:$BAD)"

# ---------------------------------------------------------------------------
section "Build and unit tests"
missing=""
for b in gateway central loadgen ctl skew tests; do
	[ -x "$ROOT/$b" ] || missing="$missing $b"
done
if [ -z "$missing" ]; then
	pass "binaries built: gateway central loadgen ctl skew tests"
else
	fail "not built:$missing" "cd $ROOT && make"
fi
if [ "$RUN_TESTS" = 1 ] && [ -x "$ROOT/tests" ]; then
	tout=$(cd "$ROOT" && timeout 300 ./tests 2>&1)
	if echo "$tout" | grep -q "ALL TESTS PASSED"; then
		pass "./tests: ALL TESTS PASSED"
	else
		fail "./tests did not pass: $(echo "$tout" | grep -i fail | head -1)" "cd $ROOT && make clean && make && ./tests   (shows which test fails)"
	fi
fi

# ---------------------------------------------------------------------------
section "Leftover QuotaMesh processes"
for h in $GOOD_HOSTS; do
	# Match the process name exactly, so this finds gateway/central/loadgen
	# started from any folder, but not this script or the SSH shell. Zombies
	# (state Z: already dead, hold no ports) are ignored.
	left=$(on_host "$h" "ps -u $ME -o pid=,stat=,comm=" 2> /dev/null |
		awk '$2 !~ /^Z/ && $3 ~ /^(gateway|central|loadgen)$/ { printf "%s(%s) ", $1, $3 }')
	if [ -z "$left" ]; then
		pass "$h: none"
	else
		fail "$h: running PIDs $left" "ssh $h \"pkill -u \$USER -x 'gateway|central|loadgen'\"   (INSTALL_KHOURY.md shows how for all hosts)"
	fi
done

# ---------------------------------------------------------------------------
section "Ports free (gateway BASE_PORT+i, control BASE_PORT+100+i, central BASE_PORT+50)"
# Connect to each port from here, as the load generator will. 0 = something
# accepted (port in use), 124 = no answer at all (filtered), else refused (free).
probe() { timeout 3 bash -c "exec 3<>/dev/tcp/$1/$2" > /dev/null 2>&1; echo $?; }
check_ports() {	# check_ports <host> <port>...
	local h=$1 p busy="" silent=""
	shift
	for p in "$@"; do
		case $(probe "$h" "$p") in
			0) busy="$busy $p" ;;
			124) silent="$silent $p" ;;
		esac
	done
	if [ -n "$busy" ]; then
		fail "$h: in use:$busy" "kill your leftover processes (above), or if they are not yours pick other ports: export BASE_PORT=23000"
	elif [ -n "$silent" ]; then
		warn "$h: no answer on$silent (firewall or host down?)" "check the machine works: ssh $h true"
	else
		pass "$h: $* free"
	fi
}
NPORT=$NG
[ "$NPORT" -gt 50 ] && NPORT=50
for h in $GOOD_HOSTS; do
	ports=""
	for ((i = 0; i < NPORT; i++)); do
		[ "${GWS[$i]}" = "$h" ] && ports="$ports $((BASE_PORT + i)) $((BASE_PORT + 100 + i))"
	done
	[ "$h" = "$CENTRAL" ] && ports="$ports $((BASE_PORT + 50))"
	[ -n "$ports" ] && check_ports "$h" $ports
done

# ---------------------------------------------------------------------------
section "Python (only needed for analyze.py; plots need matplotlib)"
if command -v python3 > /dev/null 2>&1; then
	pass "$(python3 --version 2>&1)"
	if mv=$(python3 -c 'import matplotlib; print(matplotlib.__version__)' 2> /dev/null); then
		pass "matplotlib $mv"
	else
		warn "matplotlib not installed: analyze.py still writes the CSVs but no plots" \
			"python3 -m pip install --user --upgrade \"pip<22\" && python3 -m pip install --user matplotlib"
	fi
else
	warn "python3 not found: analyze.py cannot run" "run this on a Khoury Linux machine (they have python3)"
fi

# ---------------------------------------------------------------------------
section "Disk space"
free_mb=$(df -Pk "$ROOT" | awk 'NR == 2 { printf "%d", $4 / 1024 }')
if [ -z "$free_mb" ]; then
	warn "could not read free space for $ROOT" "check with: df -h $ROOT; quota -s"
elif [ "$free_mb" -ge "$MIN_FREE_MB" ]; then
	pass "${free_mb} MB free on the filesystem of $ROOT (need $MIN_FREE_MB MB)"
else
	fail "only ${free_mb} MB free (need $MIN_FREE_MB MB)" "delete old results folders, or check your home quota with: quota -s"
fi

echo
if [ $NFAIL = 0 ]; then
	echo "preflight: all checks passed ($NWARN warnings)"
	exit 0
fi
echo "preflight: $NFAIL FAILED, $NWARN warnings. Fix the FAIL lines above and run it again."
exit 1

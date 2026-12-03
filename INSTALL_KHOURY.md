# Installing and reproducing QuotaMesh on the Khoury Linux cluster

These steps start from nothing: a Khoury account and the submission zip. Every command is meant to be copied as-is, except `<your-username>` (your Khoury login name) and machine names you choose in step 5. Nothing depends on a particular folder: the scripts find the project from their own location.

## Quick start

Logged in to a Khoury Linux machine ([section 1](#1-log-in)) with `QuotaMesh.zip` copied to your home directory ([section 2](#2-copy-and-unzip-the-code)), run:

1. Unzip anywhere under your home directory ([section 2](#2-copy-and-unzip-the-code)): `mkdir -p ~/anywhere && cd ~/anywhere && unzip ~/QuotaMesh.zip`
2. Enter the project folder ([section 2](#2-copy-and-unzip-the-code)): `cd QuotaMesh`
3. Build and run the unit tests ([section 3](#3-build-and-run-the-unit-tests)): `make && ./tests`
4. Create a passwordless SSH key ([section 4, 4a](#4-one-time-ssh-setup-passwordless-key)): `ls ~/.ssh/id_ed25519.pub 2> /dev/null || ssh-keygen -t ed25519 -N "" -f ~/.ssh/id_ed25519`
5. Authorize it ([section 4, 4b](#4-one-time-ssh-setup-passwordless-key)): `cat ~/.ssh/id_ed25519.pub >> ~/.ssh/authorized_keys && chmod 700 ~/.ssh && chmod 600 ~/.ssh/authorized_keys ~/.ssh/id_ed25519`
6. Pick five free machines and edit `hosts.txt` ([section 5](#5-pick-machines-edit-hoststxt-and-accept-host-keys)): `nano hosts.txt`
7. Accept their host keys ([section 5, 5a](#5-pick-machines-edit-hoststxt-and-accept-host-keys)): `for h in $(awk '!/^#/ && NF { print $2 }' hosts.txt | sort -u); do ssh -o StrictHostKeyChecking=accept-new "$h" hostname; done`
8. Start tmux ([section 7](#7-use-tmux-for-long-runs)): `tmux new -s qm`
9. Check the setup ([section 8](#8-preflight-check)): `bash scripts/preflight.sh`
10. Run the quick reproduction ([section 9](#9-reproduce-quick-check-then-the-full-matrix)): `bash scripts/reproduce.sh quick`

Results appear in `results_quick/`: `summary.csv`, `runs.csv` and `plots/` (the full run, `bash scripts/reproduce.sh full`, writes to `results/`).

Contents:

1. [Log in](#1-log-in)
2. [Copy and unzip the code](#2-copy-and-unzip-the-code)
3. [Build and run the unit tests](#3-build-and-run-the-unit-tests)
4. [One-time SSH setup: passwordless key](#4-one-time-ssh-setup-passwordless-key)
5. [Pick machines: edit hosts.txt and accept host keys](#5-pick-machines-edit-hoststxt-and-accept-host-keys)
6. [Install matplotlib (optional, for plots)](#6-install-matplotlib-optional-for-plots)
7. [Use tmux for long runs](#7-use-tmux-for-long-runs)
8. [Preflight check](#8-preflight-check)
9. [Reproduce: quick check, then the full matrix](#9-reproduce-quick-check-then-the-full-matrix)
10. [Each report experiment and the command behind it](#10-each-report-experiment-and-the-command-behind-it)
11. [Ports and BASE_PORT](#11-ports-and-base_port)
12. [Troubleshooting](#12-troubleshooting)

---

## 1. Log in

**Off campus:** connect to the Northeastern VPN first (GlobalProtect, from Northeastern ITS). On campus Wi-Fi (NUwave) you do not need it.

From a terminal on your laptop (macOS/Linux Terminal, or Windows PowerShell, which includes `ssh`):

```bash
ssh <your-username>@login.khoury.northeastern.edu
```

The experiments run on the Khoury **Linux machines** (`linux-071.khoury.northeastern.edu`, `linux-072...`, and so on), not on the login server. From the login server, hop to one of them; this one becomes your **central machine** (central counter server and load generator):

```bash
ssh linux-079.khoury.northeastern.edu      # any working linux-0xx machine; step 5 shows how to find free ones
```

Your home directory (`~`) is the **same on every Khoury Linux machine** (a shared network filesystem). The scripts depend on this: the gateways on other machines run the binaries from, and write their logs into, the folder you unzip here.

## 2. Copy and unzip the code

On your **laptop**, copy the zip to your Khoury home directory (it lands on all machines at once):

```bash
scp QuotaMesh.zip <your-username>@login.khoury.northeastern.edu:~/
```

On the **Khoury machine**, unzip it into any folder **inside your home directory** (not `/tmp` or another local disk, because the other machines would not see it):

```bash
mkdir -p ~/anywhere/you/like
cd ~/anywhere/you/like
unzip ~/QuotaMesh.zip          # creates QuotaMesh/
cd QuotaMesh
pwd                            # this is the project folder; every command below runs from here
```

## 3. Build and run the unit tests

```bash
make
./tests
```

`make` builds `gateway`, `central`, `loadgen`, `ctl`, `skew` and `tests` with `g++ -std=c++11 -O2 -Wall -pthread`. The last line of `./tests` must be:

```
ALL TESTS PASSED
```

If `make` says `Nothing to be done`, it is already built. To rebuild from scratch: `make clean && make`.

## 4. One-time SSH setup: passwordless key

The experiment scripts start gateways on the other machines with `ssh -o BatchMode=yes`. BatchMode never asks for a password or a "yes/no" host-key prompt: it **fails** instead, so without this setup the runs fail.

**4a. Create a key without a passphrase** (skip `ssh-keygen` if `~/.ssh/id_ed25519` already exists and has no passphrase):

```bash
ls ~/.ssh/id_ed25519.pub 2> /dev/null || ssh-keygen -t ed25519 -N "" -f ~/.ssh/id_ed25519
```

**4b. Authorize it.** Because your home directory is shared, appending the key once authorizes it on every Khoury machine:

```bash
cat ~/.ssh/id_ed25519.pub >> ~/.ssh/authorized_keys
chmod 700 ~/.ssh
chmod 600 ~/.ssh/authorized_keys
chmod 600 ~/.ssh/id_ed25519
```

(The `chmod`s matter: `sshd` ignores `authorized_keys` if the folder or file is writable by others.)

If your key has a passphrase you want to keep, run `eval "$(ssh-agent)"; ssh-add` inside the tmux session (step 7) before starting the runs.

The host keys of the machines are accepted at the end of step 5, after you have chosen them in `hosts.txt`.

## 5. Pick machines: edit hosts.txt and accept host keys

`hosts.txt` lists the machines, one per line, `<role> <full hostname>`:

```
central linux-079.khoury.northeastern.edu     # this machine: central server + load generator
gateway linux-075.khoury.northeastern.edu     # gateway 0
gateway linux-076.khoury.northeastern.edu     # gateway 1
gateway linux-077.khoury.northeastern.edu     # gateway 2
gateway linux-078.khoury.northeastern.edu     # gateway 3
```

- Exactly one `central` line: the machine **you run the scripts on**. Get its full name with `hostname -f`.
- At least 4 `gateway` lines (the matrix uses N = 2 and 4). With 8 or more, the N = 8 runs are added automatically.
- Use five **different** machines, so the measurements match the report. Gateway i of an N-gateway run goes on the i-th gateway line.
- Always use full names (`linux-0xx.khoury.northeastern.edu`).

The machines in the shipped `hosts.txt` are the ones used for the report. They may be down or busy for you, so check them and swap any bad ones for free machines. **Find reachable, idle machines** (from your central machine, after step 4b):

```bash
for n in $(seq 71 90); do
    h=linux-0$n.khoury.northeastern.edu
    printf '%-36s ' "$h"
    ssh -o BatchMode=yes -o ConnectTimeout=5 -o StrictHostKeyChecking=accept-new "$h" \
        'echo "up; load $(cut -d" " -f1 /proc/loadavg); $(nproc) cores; $(who | wc -l) logins"' 2> /dev/null \
        || echo "unreachable"
done
```

Pick machines that print `up` with a low load (well below the number of cores). Not every number in the range exists. Then edit `hosts.txt` (`nano hosts.txt`).

**5a. Accept the host key of every machine in `hosts.txt`, by the exact full name used there.** `known_hosts` entries are per name, so accepting `linux-075` does not cover `linux-075.khoury.northeastern.edu`. Do this after editing `hosts.txt` (and again whenever you add a machine to it):

```bash
for h in $(awk '!/^#/ && NF { print $2 }' hosts.txt | sort -u); do
    ssh -o StrictHostKeyChecking=accept-new "$h" hostname
done
```

Each line must print a hostname without asking for a password. `accept-new` adds unknown keys automatically but still refuses a key that *changed* (see Troubleshooting).

**5b. Check:** this must print each hostname with no prompt at all:

```bash
for h in $(awk '!/^#/ && NF { print $2 }' hosts.txt | sort -u); do
    ssh -o BatchMode=yes -o ConnectTimeout=5 "$h" hostname
done
```

## 6. Install matplotlib (optional, for plots)

`scripts/analyze.py` writes `summary.csv` and `runs.csv` with the Python standard library alone; matplotlib is needed only for the PNG plots. Khoury's `python3` is 3.6, and pip 22+ no longer supports 3.6, so first pin an older pip into your user directory:

```bash
python3 --version                                     # Python 3.6.x
python3 -m pip install --user --upgrade "pip<22"
python3 -m pip install --user matplotlib
python3 -c "import matplotlib; print(matplotlib.__version__)"    # prints a version, no error
```

`--user` installs into `~/.local`, so no root is needed, and the install is visible on every machine. Alternatively, copy the results folder to your laptop later and run `python3 scripts/analyze.py <folder>` there.

## 7. Use tmux for long runs

The full reproduction takes hours. If your SSH session drops, a run in a plain terminal dies with it. Run it inside **tmux** on the central machine:

```bash
tmux new -s qm          # start a session named qm (you are now inside it)
# ... start the run here ...
#     detach (leave it running):   press Ctrl-b, release, then press d
# after detaching you are back in your normal shell, outside tmux:
exit                    # log out of the machine; the run keeps going inside tmux
```

Later, **log in to the same central machine** (tmux sessions live on one machine) and reattach:

```bash
ssh linux-079.khoury.northeastern.edu   # your central machine
tmux ls                                 # lists sessions, e.g. "qm: 1 windows"
tmux attach -t qm
```

Inside tmux, scroll back with `Ctrl-b [`, then arrow keys or PgUp; `q` leaves scroll mode. Everything `reproduce.sh` prints is also saved to `<results folder>/reproduce_<quick|full>.log`.

## 8. Preflight check

```bash
bash scripts/preflight.sh
```

It checks, printing `PASS`, `WARN` or `FAIL` with a `fix:` hint under each problem:

| Check | Fails when |
|---|---|
| Tools | `ssh`, `timeout`, `gzip`, `pkill`, `pgrep`, `make`, `g++`, ... missing (wrong machine) |
| hosts.txt | CRLF line endings, not exactly 1 central line, fewer than 4 gateways, bad `BASE_PORT`; WARN if this machine is not the central host |
| Passwordless SSH | `ssh -o BatchMode=yes -o ConnectTimeout=5 <host> true` fails; the hint says whether it is the host key, the key login, the hostname or a dead machine |
| Shared folder | a host cannot read a token file written into this project folder (folder not under your home directory) |
| Build and tests | a binary is missing, or `./tests` does not print `ALL TESTS PASSED` |
| Leftover processes | a `gateway`, `central` or `loadgen` of yours is still running on a host |
| Ports | something already accepts connections on a port this setup needs (section 11) |
| Python | WARN only: `python3` or matplotlib missing (plots are optional) |
| Disk space | less than `MIN_FREE_MB` MB free next to the project folder (1000 for `full`, 200 for `quick`) |

Exit status 0 means no FAIL. Fix every FAIL and rerun until it says `preflight: all checks passed`.

## 9. Reproduce: quick check, then the full matrix

One command does everything: `make`, `./tests`, preflight, the whole experiment matrix (`scripts/run_all.sh`), and the analysis (`scripts/analyze.py`). It prints its time estimate first and, at the end, where `summary.csv` and the plots are.

**Quick check, about 15-30 minutes (14 min on the report's machines): 1 repetition, 10-second runs, into `results_quick/`.** Use it to verify that everything works:

```bash
tmux new -s qm
bash scripts/reproduce.sh quick
```

**Full reproduction (about 3.5 hours): 3 repetitions, 60-second runs, into `results/`.** This is the exact setup behind the report:

```bash
tmux new -s qm          # or: tmux attach -t qm
bash scripts/reproduce.sh full
```

If tmux says the session already exists, use `tmux attach -t qm`.

Both are **resumable**: each finished run writes a `DONE` marker and is skipped next time; an unfinished run is deleted and redone. After an interruption (Ctrl-C, lost connection, a failed run), run the same command again.

Output, for `full` (`quick` is the same under `results_quick/`):

```
results/summary.csv          one row per experiment: mean / min / max over the repetitions
results/runs.csv             one row per run
results/plots/*.png          the report's figures
results/<experiment>/rep<k>/ raw data of each run: config.txt, meta.txt, events.csv, loadgen.out,
                             loadgen.csv.gz, gw<i>.out, gw<i>.csv.gz, trace<i>.csv, DONE
results/logs/                one log per run
results/reproduce_full.log   everything reproduce.sh printed
```

Compare with the numbers behind the report in `final_results/summary.csv` and `final_results/plots/`. `analyze.py` also prints a table; its columns are explained in section 10.

What to expect from `quick`: the 10-second runs are noisier, and absolute latency and throughput depend on how busy the machines are, but the qualitative results must hold. Local mode lets the hot user through only `100 / N` times per window, central and gossip allow 100; the central crash causes thousands of false rejects per second while the gateway crash causes none; the partition shows over-admission during the split.

Optional environment variables (put them before the command, e.g. `BASE_PORT=23000 bash scripts/reproduce.sh quick`):

| Variable | Default | Meaning |
|---|---|---|
| `BASE_PORT` | `21300` | first port of the generated configs (section 11) |
| `HOSTS` | `<project>/hosts.txt` | another hosts file |
| `RESULTS` | `results_quick/` or `results/` | output folder |
| `SKIP_PREFLIGHT` | `0` | `1` = continue even if preflight FAILs |

## 10. Each report experiment and the command behind it

`reproduce.sh full` runs all of these. To rerun one experiment alone, use the commands below, from the project folder on the central machine. They use the same names as the full matrix, so `python3 scripts/analyze.py` then puts them into `results/summary.csv` and the plots. Keep the names, because the plots look runs up by name.

Every single run has the form:

```
bash scripts/run_experiment.sh <name> <mode> <N> <pattern> <gossip_ms> <duration_s> <rep> [fault]
```

and writes `results/<name>/rep<rep>/`. Defaults: 1000 users, 10 requests/s per user, limit 100 per user per 1-second window. In the table, "column" means the column of the table printed by `analyze.py` (and the matching `<column>_mean` field of `summary.csv`).

| Report result (README "Key results" and figures) | Experiment names | Where to read it | Report value |
|---|---|---|---|
| Hot user, all traffic to one gateway: allowed per window | `acc_{local,central,gossip}_hot_N4` | column `u0/win`; `plots/user0_per_window_hot.png` | 25 / 100 / 100 |
| p50 latency at 10k req/s (hot, N=4) | `acc_{local,central,gossip}_hot_N4` | column `p50us`; `plots/latency_by_mode.png` | 155 / 307 / 161 us |
| Over-admission, user spread across gateways (gossip 50 ms) | `acc_gossip_skewed_N2`, `acc_gossip_skewed_N4` | column `over` (requests above 100 per window = % of the limit); `plots/user0_per_window_skewed.png` | 3.9 (N=2), 8.9 (N=4) |
| Over-admission and bandwidth vs gossip interval | `sweep_gossip_skewed_N4_g{10,50,100,500}` | column `over`; `gossip_bytes_per_s_mean` in `summary.csv`; `plots/overadmission_vs_interval.png` | 1.4 / 7.8 / 17 / 79 % |
| p50 latency at 40k req/s (uniform, N=4) and latency vs load | `tp_{central,gossip}_N4_r{10,20,40,80,160}` | column `p50us` of `tp_*_N4_r40`; `plots/latency_vs_load.png` | 1,658 / 187 us |
| Throughput vs N | `tp_{central,gossip}_N{1,2,4}_r*` | column `thr/s`; `plots/throughput_vs_n.png` | every rate up to 160k req/s reached its target; ceiling not reached |
| Central server crash | `fault_crash_central` | column `falseR/s`; `plots/fault_crash_central.png` | 6,795 false rejects/s |
| Gateway crash with client failover | `fault_crash_gw` | columns `errors/s` and `over`; `plots/fault_crash_gw.png` | 0 errors, 9.8 |
| 2+2 partition and convergence after heal | `fault_partition` | column `conv_ms`; `plots/fault_partition.png` | 63 ms |
| Clock skew between gateways | (no run name, see below) | output of `./skew` | max 0.212 ms |

**Accuracy and latency** (hot and skewed users, all three modes, N = 2 and 4, gossip every 50 ms):

```bash
for mode in local central gossip; do
  for pattern in hot skewed; do
    for n in 2 4; do
      for rep in 1 2 3; do
        bash scripts/run_experiment.sh acc_${mode}_${pattern}_N$n $mode $n $pattern 50 60 $rep
      done
    done
  done
done
```

**Gossip interval sweep** (gossip, skewed, N = 4):

```bash
for g in 10 50 100 500; do
  for rep in 1 2 3; do
    bash scripts/run_experiment.sh sweep_gossip_skewed_N4_g$g gossip 4 skewed $g 60 $rep
  done
done
```

**Throughput and latency vs load** (uniform users; the per-user rate is raised until throughput stops rising by 5% or errors appear; per-request CSVs are off because they would be hundreds of MB):

```bash
for mode in central gossip; do
  for n in 1 2 4; do
    for rate in 10 20 40 80 160; do
      for rep in 1 2 3; do
        RATE=$rate WORKERS=64 GW_LOG=0 LG_CSV=0 \
          bash scripts/run_experiment.sh tp_${mode}_N${n}_r$rate $mode $n uniform 50 60 $rep
      done
    done
  done
done
```

(`run_all.sh` stops a mode/N series early once throughput plateaus; the loop above runs every rate.)

**Faults** (N = 4, skewed; each fault starts at 1/3 of the run):

```bash
for rep in 1 2 3; do
  bash scripts/run_experiment.sh fault_crash_gw      gossip  4 skewed 50 60 $rep crash_gw       # kill -9 gateway 1; loadgen fails over
  bash scripts/run_experiment.sh fault_crash_central central 4 skewed 50 60 $rep crash_central  # kill -9 the central server
  bash scripts/run_experiment.sh fault_partition     gossip  4 skewed 50 60 $rep partition      # split {0,1} | {2,3} from 1/3 to 2/3
done
```

**Then analyze:**

```bash
python3 scripts/analyze.py              # reads results/, writes results/summary.csv, runs.csv, plots/
python3 scripts/analyze.py results_quick
```

**Clock skew** (not part of the matrix): start 4 gateways, measure each one's clock offset from the central machine with `./skew`, then stop them:

```bash
mkdir -p results_skew
bash scripts/gen_config.sh 4 results_skew/config.txt
i=0
for h in $(awk '$2 == "gateway" { print $3 }' results_skew/config.txt); do
  ssh -n -o BatchMode=yes "$h" "cd '$PWD' && nohup ./gateway results_skew/config.txt $i local 100 > results_skew/gw$i.out 2>&1 &"
  i=$((i + 1))
done
sleep 2
./skew results_skew/config.txt 50       # offset and RTT per gateway; the report's maximum was 0.212 ms
for h in $(awk '$2 == "gateway" { print $3 }' results_skew/config.txt | sort -u); do
  ssh -n -o BatchMode=yes "$h" "pkill -INT -u \$USER -x gateway"
done
```

Any offsets well under 1 ms reproduce the claim (windows are 1000 ms long).

## 11. Ports and BASE_PORT

Every experiment config is generated by `scripts/gen_config.sh` from `hosts.txt` and `BASE_PORT` (default **21300**). For an N-gateway run:

| Process | Port | Default |
|---|---|---|
| gateway i (on the i-th gateway machine) | `BASE_PORT + i` | 21300-21303 |
| gateway i control port (`ctl`, fault injection) | `BASE_PORT + 100 + i` | 21400-21403 |
| central counter server (on the central machine) | `BASE_PORT + 50` | 21350 |

Other students on the same machines may use the same ports. To move every port, set `BASE_PORT` (1024-65000) for any script:

```bash
BASE_PORT=23000 bash scripts/preflight.sh
BASE_PORT=23000 bash scripts/reproduce.sh quick
# or for the whole shell session:
export BASE_PORT=23000
```

Use the same `BASE_PORT` for preflight and for the runs. The files in `configs/` are fixed examples for manual runs and are not used by the scripts.

## 12. Troubleshooting

**Port already in use** (preflight `FAIL ... in use`, or `gw<i>.out` says bind failed). First check that it is not your own leftover process (next item). If it is someone else's, choose another base port, e.g. `export BASE_PORT=23000`, and rerun preflight. To see who listens on a port, on that machine: `ss -ltnp | grep 21300`.

**Leftover processes** (after Ctrl-C, a crash, or a killed SSH session). Kill your `gateway`, `central` and `loadgen` processes on every host in `hosts.txt`, then check that none remain:

```bash
for h in $(awk '!/^#/ && NF { print $2 }' hosts.txt | sort -u); do
  echo "== $h"
  ssh -n -o BatchMode=yes -o ConnectTimeout=5 "$h" \
    "pkill -9 -u \$USER -x 'gateway|central|loadgen'; sleep 1; pgrep -u \$USER -l -x 'gateway|central|loadgen' || echo clean"
done
```

(`-u $USER` only touches your own processes; `-x` matches the exact program name.) Each run also kills leftovers from its own folder before starting.

**A run hangs or fails.**

1. The progress line `[k/N] <name> rep<r> ... FAILED (see results/logs/<name>_rep<r>.log)` names the log; the per-process output is in `results/<name>/rep<r>/` (`gw<i>.out`, `central_srv.out`, `loadgen.out`).
2. A single run lasts its duration plus about 20-30 s. If nothing has printed for much longer, press `Ctrl-C` (the script kills what it started), then run the leftover-process loop above.
3. Common causes: a gateway machine went down or is overloaded (`uptime` on it; replace it in `hosts.txt` and redo step 5a), SSH asks for something (rerun step 5b), or a port is taken (above).
4. Run `bash scripts/preflight.sh`, then rerun the same `reproduce.sh` command: finished runs are skipped and the unfinished one starts over.

**SSH errors in preflight:**

| Message | Fix |
|---|---|
| `host key not accepted yet` | `ssh -o StrictHostKeyChecking=accept-new <full hostname> true` |
| `stored host key differs` (machine reinstalled) | `ssh-keygen -R <full hostname>`, then the line above |
| `key login refused` (Permission denied) | redo step 4b, including the `chmod`s |
| `unknown hostname` | typo, or a short name: use `linux-0xx.khoury.northeastern.edu` |
| `no connection` / `Connection timed out` | machine down or off the network: pick another in step 5 |
| `does not see <folder>` | the project is not under your home directory; unzip it under `~` (step 2) |

**CRLF line endings.** If a file passed through Windows, bash fails with `$'\r': command not found`, or SSH reports `hostname contains invalid characters`. Preflight detects this. Fix:

```bash
sed -i 's/\r$//' hosts.txt scripts/*.sh scripts/*.py configs/*.txt
```

**`matplotlib` install fails** with a syntax error or "requires Python >= 3.7": upgrade pip first with the `"pip<22"` line in step 6 (the quotes are needed). The CSVs are written without matplotlib either way.

**Disk space.** The full raw results take about 0.5 GB in your home directory (the quick check about 30 MB), and Khoury home directories have a quota: `quota -s` shows yours. Remove old result folders with `rm -rf results_quick` once the quick check has passed.

**`make` errors.** Run `make clean && make` on a Khoury Linux machine (not the login server or a laptop). It needs only `g++` with C++11 and pthreads.

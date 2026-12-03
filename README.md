# QuotaMesh

Leaderless distributed rate limiting with gossip and CRDTs (C++11).

## The problem

Production APIs run behind many gateway servers, but a rate limit such as "100 requests per second per user" has to hold across all of them. If each gateway enforces its own share, a user whose traffic lands unevenly is limited wrongly, and a user who spreads requests across gateways can get more than the limit. A central counter makes the count exact, but every request then pays an extra network round trip, and when the counter goes down, all traffic is blocked. QuotaMesh lets every gateway decide locally and keeps the gateways in sync with gossip.

## Key results

4 gateways on the Khoury Linux cluster, 1,000 users, limit 100 requests per user per 1-second window, 60 s runs, mean of 3 repetitions ([`final_results/summary.csv`](final_results/summary.csv)).

| Scenario | Local (limit / N per gateway) | Central counter | Gossip (QuotaMesh) |
|---|---|---|---|
| Hot user, all traffic to one gateway: allowed per window (target 100) | 25 (wrong) | 100 | 100 |
| p50 latency at 10k req/s (hot user, N=4) | 155 us | 307 us | 161 us |
| p50 latency at 40k req/s (uniform, N=4) | - | 1,658 us | 187 us (8.9x lower) |
| Over-admission, user spread across all gateways, gossip every 50 ms | 0% | 0% | 7.8-8.9% |
| Central server crash | - | all traffic rejected after the crash (6,795 false rejects/s averaged over the run) | not affected |
| Gateway crash (clients fail over to the other gateways) | - | - | 0 errors; over-admission 9.8% vs 7.8-8.9% without a crash |
| 2+2 network partition | - | - | about 2x the limit during the split; converges 63 ms after heal (30-80 ms) |

All 147 automated experiment runs completed (57 accuracy, interval and fault runs plus 90 throughput runs).

## How it works

```mermaid
flowchart LR
    LG[Load generator] -->|check requests| GW
    subgraph GW[Gateways]
        G0[Gateway 0]
        G1[Gateway 1]
        G2[Gateway 2]
        G3[Gateway 3]
        G0 ---|gossip| G1
        G0 --- G2
        G0 --- G3
        G1 --- G2
        G1 --- G3
        G2 --- G3
    end
    GW -.->|baseline only| C[Central counter]
```

- **Three modes**, chosen per run: `local` (each gateway allows `limit / N` on its own), `central` (every check is forwarded to one counter server), and `gossip` (each gateway decides from its own replica of the counts).
- **G-Counter per (user, 1-second window).** Each gateway increments only its own slot. Merge takes the element-wise max, and the global count is the sum of the slots.
- **Push-pull gossip every T ms.** Each gateway picks a random peer and sends the counters that changed since its last exchange with that peer, and the peer replies with its own changes. A counter that changed only because of a merge from peer P is never sent back to P.
- **No network call on the request path.** A request is allowed if this gateway's view of the global count is below the limit, then the gateway increments its own slot. Gossip runs on a separate thread.
- **Fault injection lives in the RPC layer**, because the cluster gives no root access. A control port on each gateway can drop or delay gossip to and from any peer.

## Design trade-offs

- **Accuracy vs gossip interval.** A gateway's view of the other gateways is up to one gossip round old, so a user spread across gateways can briefly exceed the limit. Over-admission grows with the interval: 1.4% at 10 ms, 7.8% at 50 ms, 17% at 100 ms, 79% at 500 ms. Shorter intervals cost bandwidth: about 2.6 MB/s total at 10 ms against 0.6 MB/s at 500 ms.
- **Partitions trade accuracy for availability (CAP).** During a 2+2 split each half enforces the limit against only its own counts, so a user can get up to 2x the limit. No gateway stops serving. After the heal, the counts merge and agree within about 63 ms.
- **Why merges are safe.** Element-wise max is commutative, associative and idempotent. Gossip messages can arrive late, out of order, or twice, and every replica still ends with the same counts. Unit tests check this with randomized merge orders.
- **Fixed windows keyed by wall-clock time** keep the design simple, but they assume synchronized clocks. The measured maximum skew between gateways was 0.212 ms.

## Results

**A hot user sending all traffic to one gateway.** Local mode allows only 25 of the 100 requests the user is entitled to, while central and gossip both allow exactly 100.

![User 0 allowed per window, hot pattern](final_results/plots/user0_per_window_hot.png)

**Latency vs offered load (N=4).** The central counter's p50 jumps to about 1.7 ms at 40k req/s, while gossip stays under 200 us until 80k req/s.

![Latency vs offered load](final_results/plots/latency_vs_load.png)

**Over-admission vs gossip interval.** The error stays in single digits up to 50 ms and grows quickly beyond 100 ms.

![Over-admission vs gossip interval](final_results/plots/overadmission_vs_interval.png)

**Crashes.** Killing the central server blocks all traffic, while killing a gossip gateway does not change throughput or limiting.

<table>
  <tr>
    <td><img src="final_results/plots/fault_crash_central.png" alt="Central server crash" width="100%"></td>
    <td><img src="final_results/plots/fault_crash_gw.png" alt="Gateway crash in gossip mode" width="100%"></td>
  </tr>
  <tr>
    <td align="center">Central mode: central server killed at 20 s</td>
    <td align="center">Gossip mode: gateway 1 killed at 20 s</td>
  </tr>
</table>

More plots, including the partition run, are in [`final_results/plots/`](final_results/plots/).

## Repository layout

```
gateway.cpp            Gateway node: local / central / gossip modes, control port
central.cpp            Central counter server (baseline)
loadgen.cpp            Multithreaded load generator: uniform, skewed and hot patterns
ctl.cpp                Sends control commands (fault injection, status) to a gateway
skew.cpp               Measures each gateway's clock offset (NTP-style)
GCounter.*             G-Counter CRDT
CrdtStore.*            Per-(window, user) counters with per-peer change tracking
Gossip.*               Push-pull gossip agent, fault injection, gossip stats
LocalLimiter.*         Exact fixed-window counter (local mode and central server)
Messages.*             Wire format, network byte order
Socket.*, ServerSocket.*, ClientSocket.*   TCP helpers
Config.*, DecisionLog.*, Shutdown.*, TimeUtil.h   Config parsing, CSV logs, clean shutdown, clocks
tests.cpp              Unit tests
configs/               Sample configs: 1 and 4 gateways on localhost, 4 on the cluster
hosts.txt              Machines used by the experiment scripts
scripts/               gen_config.sh, run_experiment.sh, run_all.sh, analyze.py,
                       preflight.sh (setup checks), reproduce.sh (one-command reproduction)
INSTALL_KHOURY.md      Step-by-step setup and reproduction on the Khoury cluster
final_results/         summary.csv, runs.csv and plots from the 147-run matrix
```

## Build and run

**Requirements:** Linux, `g++` with C++11 and pthreads, `make`. Python 3 with matplotlib is needed only for plots.

```bash
make            # builds gateway, central, loadgen, ctl, skew, tests
./tests         # unit tests; ends with "ALL TESTS PASSED"
```

**Local 4-gateway gossip example.** [`configs/config_local4.txt`](configs/config_local4.txt) puts the gateways on 127.0.0.1, ports 21300-21303. Each gateway's control port is its port + 100.

```bash
for i in 0 1 2 3; do ./gateway configs/config_local4.txt $i gossip 100 --gossip-ms 50 & done
./loadgen configs/config_local4.txt 1000 10 10 skewed out.csv 100   # 1000 users, 10 req/s each, 10 s
./ctl 127.0.0.1 21400 status                                        # gateway 0's counters and gossip stats
pkill -INT gateway                                                  # gateways print totals and exit
```

`gateway <config> <id> <local|central|gossip> <limit> [log_csv] [--gossip-ms T] [--trace-user U] [--trace-csv PATH]`
`loadgen <config> <users> <rate_per_user> <seconds> <uniform|skewed|hot> <out_csv> [limit] [--workers W] [--no-csv] [--failover]`

Central mode also needs the server: `./central configs/config_local4.txt 100`, then start the gateways with mode `central`.

**Fault injection** (on any gateway's control port):

```bash
./ctl <host> <port+100> drop <peer_id>          # discard gossip to and from that peer
./ctl <host> <port+100> undrop <peer_id>
./ctl <host> <port+100> delay <peer_id> <ms>    # delay every gossip batch sent to that peer
./ctl <host> <port+100> status                  # counters, per-peer gossip stats, failure reasons
./ctl <host> <port+100> reset-stats
./ctl <host> <port+100> time                    # wall clock in microseconds (used by ./skew)
```

**Running on a cluster.** You need passwordless SSH to every machine and a home directory shared across them. List the machines in [`hosts.txt`](hosts.txt): one `central` line (the central server and load generator run there) and one `gateway` line per gateway machine. Run everything from the central machine:

```bash
# one run: name, mode, N, pattern, gossip_ms, duration_s, rep, [crash_gw | crash_central | partition]
bash scripts/run_experiment.sh demo gossip 4 skewed 50 60 1 partition

bash scripts/run_all.sh 60      # full matrix, 3 reps each (about 3 hours); rerun to resume
python3 scripts/analyze.py      # writes results/summary.csv, results/runs.csv, results/plots/
```

Each run writes to `results/<name>/rep<k>/`: the config, events, loadgen and gateway logs, gossip traces, and a `DONE` marker.

## Reproducing the results

[`INSTALL_KHOURY.md`](INSTALL_KHOURY.md) walks through everything from a fresh Khoury account: login, unzip, build, SSH keys and host keys, choosing machines in `hosts.txt`, matplotlib, tmux, troubleshooting, and the command behind each experiment in the report. In short, on the `central` machine of `hosts.txt`:

```bash
bash scripts/preflight.sh            # PASS/FAIL per check: SSH, shared folder, build, tests, ports, leftovers, disk
bash scripts/reproduce.sh quick      # make + tests + preflight + whole matrix (1 rep, 10 s) + analysis, about 15-30 minutes (14 min on the report's machines) -> results_quick/
bash scripts/reproduce.sh full       # same with 3 reps of 60 s, the report's setup, ~3.5 h -> results/
```

Both are resumable (rerun the same command after an interruption). All generated configs use ports from `BASE_PORT` (default 21300), so `BASE_PORT=23000 bash scripts/reproduce.sh quick` avoids port conflicts with other users.

## Limitations and future work

- **At most 4 gateways tested.** Behaviour at larger N, where a gossip round reaches a smaller fraction of the peers, is unmeasured.
- **Throughput tests stopped at 160k req/s**, the highest rate in the sweep, from a single load-generator machine. Loadgen reached every target, so the system's maximum throughput was not reached. Latency rises sharply at 40k req/s for the central counter and at 80k req/s for gossip.
- **Fixed 1-second windows** allow a burst of up to 2x the limit across a window boundary, and they depend on synchronized clocks.
- **Static membership.** Gateways cannot join or leave while running.
- **Future work:**
  - Partition-aware limits: shrink each side's share of the limit when peers are unreachable.
  - Delaying or shaping requests instead of rejecting them.
  - Adaptive gossip intervals: gossip faster for hot users.
  - Sliding windows.

---

Built as a course project for CS 6650 (Building Scalable Distributed Systems), Northeastern University.

Jay Parikh

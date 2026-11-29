# QuotaMesh

A gossip-based distributed rate limiter (CS 6650 course project).

## Hard constraints
- **C++11 only.** Must build with `g++ -std=c++11 -O2` on the Khoury Linux cluster.
- **No external libraries** except pthreads. Python 3 + matplotlib is allowed only for plotting scripts.
- **No root on the cluster**, so fault injection cannot use `tc`/iptables — it lives in our RPC layer.

## Existing code to reuse (from PA3)
- `Socket`, `ServerSocket`, `ClientSocket` — TCP connection handling.
- `Messages` — marshalling/unmarshalling in network byte order (`Marshal`/`Unmarshal`/`Size` pattern).
- The PA3-specific message classes (`CustomerRequest`, `RobotInfo`, `ReplicationRequest`, …) will be replaced by QuotaMesh messages; keep the same marshalling style.
- The current `Makefile` is the PA3 one (targets `server`, `client`) and must be rewritten.

## Components
- **Gateway node** — admits/rejects requests. Modes: `local` (per-node count only), `central` (asks central counter), `gossip` (G-Counter CRDT + gossip).
- **Central counter server** — single authoritative counter, baseline for comparison.
- **Load generator** — drives requests at gateways.
- **G-Counter CRDT store** — per-(user, window) counters; one slot per node; merge = element-wise max; value = sum.
- **Gossip agent** — periodically exchanges counter state with peers.
- **Control scripts** — start/stop nodes, run experiments, plot results.

## Rate-limit semantics
- Per-user limit `L` per **fixed 1-second window**, keyed by wall-clock time (window = floor(now_seconds)).
- Defaults: `L = 100`, 1000 users.

## Configuration
- Text config file: one line per node with `node_id role host port`, role = `gateway` | `central`. `#` starts a comment line. N = number of gateway entries.
- Static membership (no join/leave protocol).

## Fault injection
- Implemented in the RPC layer via runtime flags: **drop** or **delay** messages to a chosen peer.

## Logging
- Every component writes CSV with columns: `timestamp,node,user,decision,latency_us`.

## Build
- Single `Makefile`. Required targets: `gateway`, `central`, `loadgen`, `tests` (plus tools `ctl`, `skew`).
- Flags: `-std=c++11 -O2 -Wall`, link with `-pthread`.

## Experiments (Step 4)
- `hosts.txt` lists machines; `scripts/gen_config.sh` makes the config for a given N.
- `scripts/run_experiment.sh` runs one rep (SSH to gateways, faults, clean shutdown) into `results/<name>/rep<k>/`; `scripts/run_all.sh` runs the matrix; `scripts/analyze.py` writes `results/summary.csv` and `results/plots/`.
- Run everything from the central/loadgen machine (linux-079). Home directory is shared, so outputs land directly in `results/`.

## Code style
- Keep code simple and readable. The author must be able to explain every design choice in interviews — prefer the obvious approach over clever tricks, and note the reasoning for non-obvious choices in brief comments.

## Workflow rule
- Build in **small steps**. Compile after each change.
- **Do not move to the next step until the user confirms tests pass on Khoury.** Stop and wait for that confirmation.

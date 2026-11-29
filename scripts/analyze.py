#!/usr/bin/env python3
"""Analyze QuotaMesh experiment results.

    python3 scripts/analyze.py [results_dir]        (default: results/)

Reads every results/<name>/rep<k>/ written by run_experiment.sh and writes
    results/runs.csv      one row per run (per rep)
    results/summary.csv   one row per experiment: mean / min / max over reps
    results/plots/*.png   (if matplotlib is installed)

Only the Python standard library is needed for the CSVs; matplotlib for plots.
Definitions (all per experiment run, using the load generator's view):
  windows         1-second windows floor(timestamp_ms / 1000); the first and
                  last (partial) windows are dropped
  over-admission  for user 0 (the hot user): max(0, allowed_in_window - limit),
                  mean and p99 over windows. 0 = perfectly enforced
  false rejects   per user and window, answered requests only:
                  max(0, min(answered, limit) - allowed), i.e. requests a
                  perfect limiter would have allowed but we rejected
  errors          requests that got no answer (gateway dead); reported
                  separately, never counted as false rejects
  latency         p50 / p99 of answered requests, microseconds
  throughput      answered requests per second
  gossip bytes/s  bytes sent by all gateways' gossip agents / (stop - reset)
  convergence     after a partition heals: ms until all gateways' traced
                  value for user 0 (window of the heal) is identical; 10 ms
                  resolution (trace interval)
"""

import bisect
import csv
import glob
import gzip
import os
import re
import sys
from collections import defaultdict

# ---------------------------------------------------------------------------
# Reading files
# ---------------------------------------------------------------------------


def open_maybe_gz(path):
    """Open path, or path + '.gz'. Returns a text file object or None."""
    if os.path.exists(path):
        return open(path, newline="")
    if os.path.exists(path + ".gz"):
        return gzip.open(path + ".gz", "rt", newline="")
    return None


def read_kv(path):
    d = {}
    if os.path.exists(path):
        for line in open(path):
            if "=" in line:
                k, v = line.rstrip("\n").split("=", 1)
                d[k] = v
    return d


def read_events(run_dir):
    ev = {}
    f = open_maybe_gz(os.path.join(run_dir, "events.csv"))
    if f:
        for row in csv.DictReader(f):
            ev.setdefault(row["event"], int(row["timestamp_ms"]))
    return ev


def read_loadgen_out(run_dir):
    """Summary lines printed by loadgen."""
    out = {}
    path = os.path.join(run_dir, "loadgen.out")
    if not os.path.exists(path):
        return out
    text = open(path).read()
    m = re.search(r"^sent (\d+) requests \(([\d.e+]+) req/s, target ([\d.e+]+)\)", text, re.M)
    if m:
        out["sent"], out["sent_rate"], out["target_rate"] = int(m.group(1)), float(m.group(2)), float(m.group(3))
    m = re.search(r"^allowed (\d+), rejected (\d+), errors (\d+)", text, re.M)
    if m:
        out["allowed"], out["rejected"], out["errors"] = (int(x) for x in m.groups())
    m = re.search(r"^failed_over (\d+)", text, re.M)	# only with --failover
    if m:
        out["failed_over"] = int(m.group(1))
    m = re.search(r"^latency_us p50 (\d+) p99 (\d+)", text, re.M)
    if m:
        out["lat_p50"], out["lat_p99"] = int(m.group(1)), int(m.group(2))
    m = re.search(r"loadgen_cpu_percent=(\d+)%", text)
    if m:
        out["loadgen_cpu_percent"] = int(m.group(1))
    return out


def read_gateway_outs(run_dir):
    """Totals from the shutdown summaries of all gateways."""
    tot = defaultdict(int)
    for path in glob.glob(os.path.join(run_dir, "gw*.out")):
        text = open(path).read()
        m = re.search(r"gossip: exchanges ok (\d+), failed (\d+), dropped (\d+); "
                      r"sent (\d+) batches, (\d+) counters, (\d+) bytes", text)
        if m:
            for k, v in zip(["gossip_ok", "gossip_failed", "gossip_dropped", "gossip_batches",
                             "gossip_counters", "gossip_bytes"], m.groups()):
                tot[k] += int(v)
            tot["gateways_reporting"] += 1
        m = re.search(r"^gossip failures:(.*)$", text, re.M)
        if m:
            for k, v in re.findall(r"(\w+)=(\d+)", m.group(1)):
                tot["fail_" + k] += int(v)
    return tot


def read_traces(run_dir):
    """{node: {window: [(ts, value), ...] sorted}}"""
    traces = {}
    for path in glob.glob(os.path.join(run_dir, "trace*.csv")):
        f = open_maybe_gz(path)
        if f is None:
            continue
        per_w = defaultdict(list)
        node = None
        for row in csv.DictReader(f):
            node = int(row["node_id"])
            per_w[int(row["window_id"])].append((int(row["timestamp_ms"]), int(row["value"])))
        if node is not None:
            for w in per_w:
                per_w[w].sort()
            traces[node] = per_w
    return traces


# ---------------------------------------------------------------------------
# Metrics
# ---------------------------------------------------------------------------


def percentile(sorted_vals, p):
    if not sorted_vals:
        return None
    i = min(len(sorted_vals) - 1, int(len(sorted_vals) * p / 100.0))
    return sorted_vals[i]


def mean(vals):
    vals = [v for v in vals if v is not None]
    return sum(vals) / len(vals) if vals else None


def analyze_loadgen_csv(run_dir, limit):
    """Per-window series and request-level metrics from loadgen.csv."""
    f = open_maybe_gz(os.path.join(run_dir, "loadgen.csv"))
    if f is None:
        return None
    per_w = defaultdict(lambda: {"answered": 0, "allowed": 0, "rejected": 0, "errors": 0,
                                 "u0_allowed": 0, "u0_sent": 0, "false_rejects": 0})
    answered_uw = defaultdict(int)	# (window, user) -> requests answered (allowed or rejected)
    allowed_uw = defaultdict(int)	# (window, user) -> requests allowed
    latencies = []
    for row in csv.reader(f):
        if row[0] == "timestamp_ms":
            continue
        ts, user, allowed, lat = int(row[0]), int(row[2]), int(row[3]), int(row[4])
        w = ts // 1000
        s = per_w[w]
        if user == 0:
            s["u0_sent"] += 1
        if allowed == -1:
            s["errors"] += 1	# no answer: counted as an error, never as a false reject
            continue
        s["answered"] += 1
        answered_uw[(w, user)] += 1
        latencies.append(lat)
        if allowed == 1:
            s["allowed"] += 1
            allowed_uw[(w, user)] += 1
            if user == 0:
                s["u0_allowed"] += 1
        else:
            s["rejected"] += 1
    # False rejects per (user, window), over ANSWERED requests only: requests a
    # perfect limiter would have allowed but we rejected, i.e.
    # max(0, min(answered, limit) - allowed). Unanswered requests are errors.
    # (Counted per window rather than per request on purpose: loadgen stamps a
    # request when sent, the gateway when it decides, so a request near a
    # second boundary can land in different windows. Per-request "rejected
    # while count < limit" would turn a 1-request skew into ~200 false rejects.)
    for (w, user), answered in answered_uw.items():
        per_w[w]["false_rejects"] += max(0, min(answered, limit) - allowed_uw[(w, user)])
    if len(per_w) < 3:
        return None
    windows = sorted(per_w)
    full = windows[1:-1]	# drop partial first/last windows
    latencies.sort()
    n = len(full)
    over = sorted(max(0, per_w[w]["u0_allowed"] - limit) for w in full)
    return {
        "series": {w: per_w[w] for w in windows},
        "full_windows": full,
        "throughput": sum(per_w[w]["answered"] for w in full) / n,
        "lat_p50": percentile(latencies, 50),
        "lat_p99": percentile(latencies, 99),
        "u0_allowed_mean": sum(per_w[w]["u0_allowed"] for w in full) / n,
        "over_admit_mean": sum(over) / n,
        "over_admit_p99": percentile(over, 99),
        "over_admit_max": over[-1],
        "false_rejects_per_s": sum(per_w[w]["false_rejects"] for w in full) / n,
        "false_reject_frac": (sum(per_w[w]["false_rejects"] for w in full) /
                              max(1, sum(per_w[w]["answered"] + per_w[w]["errors"] for w in full))),
        "errors_per_s": sum(per_w[w]["errors"] for w in full) / n,
    }


def convergence_after(traces, t_heal):
    """ms after t_heal until every node's traced value for the heal window is
    identical, and the disagreement (max - min) at the moment of healing."""
    if not traces or t_heal is None:
        return None, None
    w = t_heal // 1000
    series = {n: traces[n].get(w, []) for n in traces}
    if any(not s for s in series.values()):
        return None, None

    def value_at(s, t):
        i = bisect.bisect_right(s, (t, float("inf"))) - 1
        return s[i][1] if i >= 0 else None

    gap_at_heal = None
    for t in range(t_heal, t_heal + 2001, 10):	# the window and the 1 s after it
        vals = [value_at(s, t) for s in series.values()]
        if None in vals:
            continue
        if gap_at_heal is None:
            gap_at_heal = max(vals) - min(vals)
        if max(vals) == min(vals):
            return t - t_heal, gap_at_heal
    return None, gap_at_heal


def analyze_run(run_dir):
    meta = read_kv(os.path.join(run_dir, "meta.txt"))
    if not meta or not os.path.exists(os.path.join(run_dir, "DONE")):
        return None
    limit = int(meta.get("limit", 100))
    ev = read_events(run_dir)
    lg_out = read_loadgen_out(run_dir)
    gw = read_gateway_outs(run_dir)
    lg = analyze_loadgen_csv(run_dir, limit)

    r = {k: meta.get(k) for k in ["name", "mode", "n", "pattern", "gossip_ms", "fault", "rate", "rep"]}
    r["dir"] = run_dir
    r["limit"] = limit
    if lg:
        for k in ["throughput", "lat_p50", "lat_p99", "u0_allowed_mean", "over_admit_mean",
                  "over_admit_p99", "over_admit_max", "false_rejects_per_s", "false_reject_frac",
                  "errors_per_s"]:
            r[k] = lg[k]
        if meta.get("pattern") == "uniform":	# no hot user: over-admission is meaningless
            for k in ["u0_allowed_mean", "over_admit_mean", "over_admit_p99", "over_admit_max"]:
                r[k] = None
    else:	# throughput runs: no per-request CSV, use loadgen's summary
        dur = float(meta.get("duration", 1))
        if "allowed" in lg_out:
            r["throughput"] = (lg_out["allowed"] + lg_out["rejected"]) / dur
            r["errors_per_s"] = lg_out["errors"] / dur
        r["lat_p50"], r["lat_p99"] = lg_out.get("lat_p50"), lg_out.get("lat_p99")
    r["target_rate"] = lg_out.get("target_rate")
    r["sent_rate"] = lg_out.get("sent_rate")
    r["loadgen_cpu_percent"] = lg_out.get("loadgen_cpu_percent")
    r["loadgen_limited"] = (1 if r["sent_rate"] and r["target_rate"] and
                            r["sent_rate"] < 0.95 * r["target_rate"] else 0)

    span_s = (ev["stop"] - ev["reset"]) / 1000.0 if "stop" in ev and "reset" in ev else None
    if gw.get("gateways_reporting") and span_s:
        r["gossip_bytes_per_s"] = gw["gossip_bytes"] / span_s
        r["gossip_counters_per_batch"] = gw["gossip_counters"] / max(1, gw["gossip_batches"])
        r["gossip_failed"] = gw["gossip_failed"]
        r["gossip_failure_reasons"] = " ".join("%s=%d" % (k[5:], v) for k, v in sorted(gw.items())
                                               if k.startswith("fail_") and v)
    if meta.get("fault") == "partition":
        conv, gap = convergence_after(read_traces(run_dir), ev.get("partition_end"))
        r["convergence_ms"] = conv
        r["disagreement_at_heal"] = gap
    r["_series"] = lg["series"] if lg else None
    r["_events"] = ev
    r["_loadgen_out"] = lg_out	# for plot annotations only
    return r


# ---------------------------------------------------------------------------
# Aggregation and output
# ---------------------------------------------------------------------------

METRICS = ["throughput", "sent_rate", "target_rate", "lat_p50", "lat_p99", "u0_allowed_mean",
           "over_admit_mean", "over_admit_p99", "over_admit_max", "false_rejects_per_s",
           "false_reject_frac", "errors_per_s", "gossip_bytes_per_s", "gossip_counters_per_batch",
           "gossip_failed", "convergence_ms", "disagreement_at_heal", "loadgen_cpu_percent",
           "loadgen_limited"]
KEYS = ["name", "mode", "n", "pattern", "gossip_ms", "fault", "rate"]


def summarize(runs):
    groups = defaultdict(list)
    for r in runs:
        groups[r["name"]].append(r)
    summary = []
    for name in sorted(groups):
        rs = groups[name]
        s = {k: rs[0].get(k) for k in KEYS}
        s["reps"] = len(rs)
        for m in METRICS:
            vals = [r.get(m) for r in rs if r.get(m) is not None]
            s[m + "_mean"] = mean(vals)
            s[m + "_min"] = min(vals) if vals else None
            s[m + "_max"] = max(vals) if vals else None
        s["gossip_failure_reasons"] = " | ".join(r.get("gossip_failure_reasons") or "-" for r in rs)
        summary.append(s)
    return summary


def write_csv(path, rows, cols):
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(cols)
        for r in rows:
            w.writerow(["" if r.get(c) is None else
                        ("%.4g" % r[c] if isinstance(r[c], float) else r[c]) for c in cols])


# ---------------------------------------------------------------------------
# Plots
# ---------------------------------------------------------------------------

COLORS = {"local": "#d95f02", "central": "#1b9e77", "gossip": "#7570b3"}


def make_plots(runs, summary, out_dir):
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib not installed: skipped plots. Install with\n"
              "    python3 -m pip install --user matplotlib\n"
              "or copy results/ to your laptop and run analyze.py there.")
        return
    os.makedirs(out_dir, exist_ok=True)
    by_name = {s["name"]: s for s in summary}
    made = []

    def err(s, m):	# asymmetric error bars from min/max over reps
        v = s.get(m + "_mean")
        if v is None:
            return None, (0, 0)
        return v, (v - s[m + "_min"], s[m + "_max"] - v)

    # Line style per mode, so overlapping lines stay distinguishable.
    STYLE = {"local": dict(ls="-", marker="o"),
             "central": dict(ls="--", marker="s"),
             "gossip": dict(ls=":", marker="^")}
    CAP_MARK = dict(marker="o", ms=13, mfc="none", mec="red", mew=1.5, ls="none")

    # 1. over-admission vs gossip interval, as % of the limit
    pts = sorted((int(s["gossip_ms"]), s) for s in summary if s["name"].startswith("sweep_"))
    if pts:
        limit = int(next((r["limit"] for r in runs if r["name"].startswith("sweep_")), 100))
        fig, ax = plt.subplots(figsize=(6, 4))
        for m, label, mk in [("over_admit_mean", "mean per window", "o"),
                             ("over_admit_p99", "p99 window", "s")]:
            xs, ys, lo, hi = [], [], [], []
            for g, s in pts:
                v, (a, b) = err(s, m)
                if v is not None:
                    xs.append(g); ys.append(100.0 * v / limit)
                    lo.append(100.0 * a / limit); hi.append(100.0 * b / limit)
            ax.errorbar(xs, ys, yerr=[lo, hi], marker=mk, capsize=3, label=label)
        ax.set_xscale("log")
        ax.set_xticks([g for g, _ in pts])
        ax.set_xticklabels([str(g) for g, _ in pts])
        ax.set_xlabel("gossip interval T (ms)")
        ax.set_ylabel("%% over limit (limit = %d)" % limit)
        ax.set_title("Gossip accuracy vs interval (skewed, N=4)")
        ax.grid(alpha=0.3)
        ax.legend()
        fig.tight_layout()
        fig.savefig(os.path.join(out_dir, "overadmission_vs_interval.png"), dpi=150)
        plt.close(fig)
        made.append("overadmission_vs_interval.png")

    # 2. latency p50/p99 per mode (N=4)
    from matplotlib.patches import Patch
    fig, axes = plt.subplots(1, 2, figsize=(9, 4), sharey=True)
    any_lat = False
    for ax, pattern in zip(axes, ["hot", "skewed"]):
        modes = [m for m in ["local", "central", "gossip"] if "acc_%s_%s_N4" % (m, pattern) in by_name]
        for j, metric in enumerate(["lat_p50", "lat_p99"]):
            xs = [i + (j - 0.5) * 0.38 for i in range(len(modes))]
            vals = []
            for x, m in zip(xs, modes):
                s = by_name["acc_%s_%s_N4" % (m, pattern)]
                v, (a, b) = err(s, metric)
                vals.append(v or 0)
                # Error bar (min/max over reps) only when this bar has > 1 rep.
                if v is not None and s["reps"] > 1:
                    ax.errorbar([x], [v], yerr=[[a], [b]], fmt="none", ecolor="black",
                                capsize=3, zorder=3)
            if modes:
                any_lat = True
                ax.bar(xs, vals, width=0.38,
                       color=[COLORS[m] for m in modes], alpha=1.0 if j == 0 else 0.45)
        ax.set_xticks(range(len(modes)))
        ax.set_xticklabels(modes)
        ax.set_title("%s pattern, N=4" % pattern)
        ax.grid(axis="y", alpha=0.3)
    axes[0].set_ylabel("latency (us)")
    axes[1].legend(handles=[Patch(facecolor="gray", alpha=1.0, label="p50 (solid)"),
                            Patch(facecolor="gray", alpha=0.45, label="p99 (light)")],
                   loc="upper right")
    fig.tight_layout()
    if any_lat:
        fig.savefig(os.path.join(out_dir, "latency_by_mode.png"), dpi=150)
        made.append("latency_by_mode.png")
    plt.close(fig)

    # 3. user-0 allowed per window per mode (rep 1, N=4)
    rep1 = {r["name"]: r for r in runs if r["rep"] == "1"}
    for pattern in ["hot", "skewed"]:
        fig, ax = plt.subplots(figsize=(8, 4))
        drawn = False
        limit = 100
        for m in ["local", "central", "gossip"]:
            r = rep1.get("acc_%s_%s_N4" % (m, pattern))
            if not r or not r["_series"]:
                continue
            limit = r["limit"]
            ws = sorted(r["_series"])[1:-1]
            ax.plot([w - ws[0] for w in ws], [r["_series"][w]["u0_allowed"] for w in ws],
                    color=COLORS[m], label=m, lw=1.6, ms=5, **STYLE[m])
            drawn = True
        if drawn:
            ax.axhline(limit, color="black", ls="-", lw=0.8, alpha=0.6, label="limit")
            ax.set_xlabel("time (s)")
            ax.set_ylabel("user 0 requests allowed per window")
            ax.set_title("User 0 allowed per 1-s window, %s pattern, N=4 (rep 1)" % pattern)
            ax.set_ylim(bottom=0)
            ax.grid(alpha=0.3)
            ax.legend()
            fig.tight_layout()
            fig.savefig(os.path.join(out_dir, "user0_per_window_%s.png" % pattern), dpi=150)
            made.append("user0_per_window_%s.png" % pattern)
        plt.close(fig)

    tp = [s for s in summary if s["name"].startswith("tp_")]

    # 4a. latency vs offered load (N=4, from the throughput sweep)
    curves = defaultdict(list)	# mode -> summary rows at N=4, sorted by offered load
    for s in tp:
        if int(s["n"]) == 4 and s.get("target_rate_mean") and s.get("lat_p50_mean") is not None:
            curves[s["mode"]].append(s)
    if curves:
        fig, ax = plt.subplots(figsize=(7, 4.5))
        capped_label = True
        for m in sorted(curves):
            rows = sorted(curves[m], key=lambda s: s["target_rate_mean"])
            xs = [s["target_rate_mean"] for s in rows]
            multi_rep = any(s["reps"] > 1 for s in rows)
            for metric, ls, mk, tag in [("lat_p50", "-", "o", "p50"), ("lat_p99", "--", "s", "p99")]:
                ys, lo, hi = [], [], []
                for s in rows:
                    v, (a, b) = err(s, metric)
                    ys.append(v); lo.append(a); hi.append(b)
                ax.errorbar(xs, ys, yerr=[lo, hi] if multi_rep else None, capsize=3 if multi_rep else 0,
                            color=COLORS.get(m), ls=ls, marker=mk, label="%s %s" % (m, tag))
                capped = [(x, y) for x, y, s in zip(xs, ys, rows) if s.get("loadgen_limited_max")]
                if capped:
                    ax.plot([c[0] for c in capped], [c[1] for c in capped],
                            label="loadgen hit its cap" if capped_label else None, **CAP_MARK)
                    capped_label = False
        ax.set_xscale("log")
        ax.set_xlabel("offered load (req/s, log scale)")
        ax.set_ylabel("latency (us)")
        ax.set_title("Latency vs offered load (uniform, N=4)")
        ax.set_ylim(bottom=0)
        ax.grid(alpha=0.3, which="both")
        ax.legend(fontsize=8)
        fig.tight_layout()
        fig.savefig(os.path.join(out_dir, "latency_vs_load.png"), dpi=150)
        plt.close(fig)
        made.append("latency_vs_load.png")

    # 4b. throughput vs N (best rate per mode and N)
    best = defaultdict(dict)	# mode -> N -> summary row with max mean throughput
    for s in tp:
        if s.get("throughput_mean") is not None:
            n = int(s["n"])
            cur = best[s["mode"]].get(n)
            if cur is None or s["throughput_mean"] > cur["throughput_mean"]:
                best[s["mode"]][n] = s
    if best:
        fig, ax = plt.subplots(figsize=(6, 4))
        capped_label = True
        for m, per_n in sorted(best.items()):
            ns = sorted(per_n)
            vals = [per_n[n]["throughput_mean"] for n in ns]
            lo = [per_n[n]["throughput_mean"] - per_n[n]["throughput_min"] for n in ns]
            hi = [per_n[n]["throughput_max"] - per_n[n]["throughput_mean"] for n in ns]
            ax.errorbar(ns, vals, yerr=[lo, hi], marker="o", capsize=3, color=COLORS.get(m),
                        label=m, **{k: v for k, v in STYLE.get(m, {}).items() if k == "ls"})
            # Ring the points where loadgen could not reach its target: there the
            # measured number is loadgen's limit, a lower bound on the system's.
            capped = [n for n in ns if per_n[n].get("loadgen_limited_max")]
            if capped:
                ax.plot(capped, [per_n[n]["throughput_mean"] for n in capped],
                        label="loadgen hit its cap (lower bound)" if capped_label else None, **CAP_MARK)
                capped_label = False
        ax.set_xticks(sorted({n for p in best.values() for n in p}))
        ax.set_xlabel("number of gateways N")
        ax.set_ylabel("max throughput (decisions/s)")
        ax.set_title("Throughput vs N (uniform load)")
        ax.set_ylim(bottom=0)
        ax.grid(alpha=0.3)
        ax.legend(fontsize=8)
        fig.tight_layout()
        fig.savefig(os.path.join(out_dir, "throughput_vs_n.png"), dpi=150)
        plt.close(fig)
        made.append("throughput_vs_n.png")

    # 5. faults: allowed per window over time (rep 1). Step lines: each 1-s
    # window's value is held from the window's start to its end, so a drop
    # lines up with the fault marker instead of being smeared across a slope.
    for fault in ["crash_gw", "crash_central", "partition"]:
        r = rep1.get("fault_" + fault)
        if not r or not r["_series"]:
            continue
        ser, ev = r["_series"], r["_events"]
        ws = sorted(ser)[1:-1]
        t0 = ws[0]
        xs = [w - t0 for w in ws] + [ws[-1] + 1 - t0]	# extra point closes the last step

        def steps(key):
            vals = [ser[w][key] for w in ws]
            return vals + vals[-1:]

        fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(8, 6), sharex=True)
        ax1.plot(xs, steps("allowed"), drawstyle="steps-post", label="allowed (all users)", color="#1b9e77")
        ax1.plot(xs, steps("rejected"), drawstyle="steps-post", label="rejected", color="#d95f02")
        ax1.plot(xs, steps("errors"), drawstyle="steps-post", label="errors (no answer)", color="#e7298a")
        ax1.set_ylabel("requests per window")
        ax1.legend(fontsize=8, loc="center left")
        ax1.grid(alpha=0.3)
        ax2.plot(xs, steps("u0_allowed"), drawstyle="steps-post", color="#7570b3", label="user 0 allowed")
        ax2.axhline(int(r.get("limit") or 100), color="black", ls="--", lw=1, label="limit")
        ax2.set_ylabel("user 0 allowed per window")
        ax2.set_xlabel("time (s)")
        ax2.set_ylim(bottom=0)
        ax2.grid(alpha=0.3)
        ax2.legend(fontsize=8)
        ax1.set_ylim(bottom=0)
        for name in ["crash_gw", "crash_central", "partition_start", "partition_end"]:
            if name in ev:
                for ax in (ax1, ax2):
                    ax.axvline(ev[name] / 1000.0 - t0, color="gray", ls=":", lw=1.5)
                ax1.annotate(name, (ev[name] / 1000.0 - t0, ax1.get_ylim()[1]), fontsize=7,
                             rotation=90, va="top", ha="right")
        if fault == "crash_gw":
            lo = r.get("_loadgen_out") or {}
            fo = lo.get("failed_over")
            text = "failed over: %s\nerrors (no answer): %s" % (
                "%d" % fo if fo is not None else "n/a (run without --failover)",
                "%d" % lo["errors"] if "errors" in lo else "n/a")
            ax1.text(0.99, 0.5, text, transform=ax1.transAxes, ha="right", va="center", fontsize=8,
                     bbox=dict(boxstyle="round", facecolor="white", edgecolor="gray", alpha=0.9))
        ax1.set_title("Fault: %s (%s mode, N=4, skewed, rep 1)" % (fault, r["mode"]))
        fig.tight_layout()
        fig.savefig(os.path.join(out_dir, "fault_%s.png" % fault), dpi=150)
        plt.close(fig)
        made.append("fault_%s.png" % fault)

    print("plots in %s: %s" % (out_dir, ", ".join(made) if made else "(none: no matching runs)"))


def main():
    results = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "results")
    results = os.path.normpath(results)
    run_dirs = sorted(glob.glob(os.path.join(results, "*", "rep*")))
    runs, skipped = [], 0
    for d in run_dirs:
        r = analyze_run(d)
        if r:
            runs.append(r)
        else:
            skipped += 1
    if not runs:
        print("no finished runs under %s" % results)
        return 1
    print("analyzed %d runs (%d unfinished skipped) from %s" % (len(runs), skipped, results))

    run_cols = KEYS + ["rep"] + METRICS + ["gossip_failure_reasons", "dir"]
    write_csv(os.path.join(results, "runs.csv"), runs, run_cols)
    summary = summarize(runs)
    sum_cols = KEYS + ["reps"] + [m + s for m in METRICS for s in ["_mean", "_min", "_max"]] + \
        ["gossip_failure_reasons"]
    write_csv(os.path.join(results, "summary.csv"), summary, sum_cols)
    print("wrote %s and %s" % (os.path.join(results, "runs.csv"), os.path.join(results, "summary.csv")))

    # A short table on stdout.
    print("\n%-34s %5s %9s %8s %8s %8s %8s %8s %8s %8s" % (
        "experiment", "reps", "thr/s", "p50us", "p99us", "u0/win", "over", "falseR/s", "errors/s",
        "conv_ms"))
    for s in summary:
        def f(m, fmt="%.0f"):
            v = s.get(m + "_mean")
            return fmt % v if v is not None else "-"
        print("%-34s %5d %9s %8s %8s %8s %8s %8s %8s %8s" % (
            s["name"], s["reps"], f("throughput"), f("lat_p50"), f("lat_p99"),
            f("u0_allowed_mean", "%.1f"), f("over_admit_mean", "%.1f"),
            f("false_rejects_per_s", "%.1f"), f("errors_per_s", "%.1f"), f("convergence_ms")))

    make_plots(runs, summary, os.path.join(results, "plots"))
    return 0


if __name__ == "__main__":
    sys.exit(main())

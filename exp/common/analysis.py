"""Summarize seed-level measurements and plot them with Matplotlib."""

import argparse
from collections import defaultdict
import csv
import json
from datetime import datetime, timezone
from pathlib import Path
from statistics import mean
import traceback

import matplotlib
matplotlib.use("Agg")
from matplotlib import pyplot as plt
from matplotlib.colors import ListedColormap
from uuid import uuid4

from common.runner import write_csv


def read_csv(path):
    with path.open(newline="", encoding="utf-8") as stream:
        return list(csv.DictReader(stream))


def aggregate(rows, group_key):
    groups = defaultdict(list)
    for row in rows:
        groups[row[group_key]].append(row)
    results = []
    for name, runs in groups.items():
        for metric in runs[0]:
            if metric in {"seed", "trace_sha256", "profile", "strategy", "burst_recovery"}:
                continue
            values = [float(row[metric]) for row in runs if row[metric] != ""]
            results.append({"group": name, "metric": metric, "runs": len(runs), "n": len(values),
                            "mean": mean(values) if values else None,
                            "min": min(values, default=None), "max": max(values, default=None)})
        if name == "burst":
            for status in ("recovered", "not_recovered"):
                count = sum(row["burst_recovery"] == status for row in runs)
                results.append({"group": name, "metric": status, "runs": len(runs), "n": count,
                                "mean": None, "min": None, "max": None})
    return results


def number(row, key):
    return float(row[key]) if row.get(key) not in (None, "") else float("nan")


def save(figure, output, name):
    figure.savefig(output / f"{name}.png", dpi=220, bbox_inches="tight")
    plt.close(figure)


def panels(rows, key, grouping, metrics, output, name, title):
    fig, axes = plt.subplots((len(metrics) + 1) // 2, 2, figsize=(12, 9), squeeze=False, layout="constrained")
    fig.suptitle(title)
    groups = list(dict.fromkeys(row[grouping] for row in rows))
    keys = list(dict.fromkeys(row[key] for row in rows))
    width = .75 / len(groups)
    by_key = {(row[key], row[grouping]): row for row in rows}
    for ax, (metric, label) in zip(axes.flat, metrics):
        ax.set_title(label)
        for index, group in enumerate(groups):
            values = [number(by_key.get((x, group), {}), metric) for x in keys]
            ax.bar([i + width * (index - (len(groups) - 1) / 2) for i in range(len(keys))],
                   values, width, label=group)
        ax.set_xticks(range(len(keys)), keys)
        ax.grid(axis="y", alpha=.2)
    for ax in list(axes.flat)[len(metrics):]:
        ax.set_visible(False)
    axes[0, 0].legend()
    save(fig, output, name)


def dispatch_plots(run, rows, output):
    for seed in {row["seed"] for row in rows}:
        if len({row["trace_sha256"] for row in rows if row["seed"] == seed}) != 1:
            raise ValueError(f"Seed {seed} has mismatched traces")
    panels(rows, "seed", "strategy", [
        ("routine_mean_s", "Mean P3/P4 completion (simulation s)"),
        ("routine_max_s", "Max P3/P4 completion (simulation s)"),
        ("emergency_mean_s", "Mean emergency response (simulation s)"),
        ("emergency_max_s", "Max emergency response (simulation s)"),
        ("completed", "Completed tasks (count)"), ("unfinished", "Unfinished tasks (count)"),
    ], output, "dispatch", "Experiment 1 · Paired dispatch by seed")
    if "cross_role" not in rows[0]:
        return
    panels(rows, "seed", "strategy", [("cross_role", "Cross-role assignments (count)"),
            ("reserve_routine_s", "N06–08 on routine tasks (nurse-seconds)")],
           output, "role-allocation", "Experiment 1 · Role allocation")
    staff = defaultdict(list)
    for row in rows:
        path = run / f"{row['seed']}-{row['profile']}-{row['strategy']}" / "nurses.csv"
        for nurse in read_csv(path):
            staff[nurse["id"], row["strategy"]].append(nurse)
    grouped = [dict(nurse=nurse, strategy=strategy,
                    utilization=mean(number(row, "utilization") for row in records),
                    assignments=mean(number(row, "assignments") for row in records))
               for (nurse, strategy), records in staff.items()]
    panels(grouped, "nurse", "strategy", [("utilization", "Busy-time fraction"),
           ("assignments", "Assignments per run (count)")], output, "nurses", "Experiment 1 · Mean by nurse")


def workload_plots(run, rows, config, output):
    profiles = defaultdict(list)
    led = []
    window = config.get("burst_window")
    util = defaultdict(list)
    for row in rows:
        label = f"{row['profile']} · {row['seed']}"
        path = run / f"{row['seed']}-{row['profile']}-{row['strategy']}" / "timeseries.csv"
        samples = read_csv(path)
        profiles[row["profile"]].append(samples)
        if samples[0].get("congestion"):
            led.append((label, samples))
        for kind in ("nurse", "doctor", "er", "or", "bed", "trolley"):
            util[kind, row["profile"]].append(number(row, f"{kind}_utilization"))
    fig, ax = plt.subplots(figsize=(11, 5), layout="constrained")
    if window:
        ax.axvspan(*window, alpha=.15, color="slateblue", label="Burst window")
    for name, series in profiles.items():
        seconds = [number(row, "second") for row in series[0]]
        average = [mean(number(row, "patient_queue") for row in sample) for sample in zip(*series, strict=True)]
        ax.plot(seconds, average, label=name)
    limits = next(iter(profiles.values()))[0][0]
    for key, color, default in (("yellow", "#a36f00", 5), ("red", "#ad3535", 10)):
        ax.axhline(float(limits.get(key) or default), color=color, linestyle="--", label=f"{key.title()} threshold")
    ax.set(title="Experiment 2 · Patient queues averaged across seeds", xlabel="Simulation time (s)", ylabel="Queue entries")
    ax.legend()
    save(fig, output, "queues")
    panels(rows, "profile", "seed", [("wait_mean_s", "Mean waiting (simulation s)"),
           ("wait_max_s", "Max waiting (simulation s)"), ("emergency_mean_s", "Mean emergency response (simulation s)"),
           ("emergency_max_s", "Max emergency response (simulation s)"), ("visits_per_minute", "Visits per simulation minute"),
           ("patient_queue_final", "Final queue (count)")], output, "workload", "Experiment 2 · Workload by seed")
    grouped = [dict(resource=kind, profile=profile, utilization=mean(values))
               for (kind, profile), values in util.items()]
    panels(grouped, "resource", "profile", [("utilization", "Busy or reserved capacity fraction")],
           output, "resources", "Experiment 2 · Mean utilization across seeds")
    fig, ax = plt.subplots(figsize=(8, 4), layout="constrained")
    burst = [row for row in rows if row["profile"] == "burst"]
    for row in burst:
        if row["burst_recovery"] == "recovered":
            ax.bar(row["seed"], number(row, "burst_recovery_s"), color="teal")
        else:
            ax.text(row["seed"], 0, "Not recovered", rotation=30)
    ax.set(title="Experiment 2 · Burst recovery", xlabel="Seed", ylabel="After burst (simulation s)")
    save(fig, output, "recovery")
    if led:
        fig, ax = plt.subplots(figsize=(11, 5), layout="constrained")
        levels = {"GREEN": 0, "YELLOW": 1, "RED": 2}
        colors = ListedColormap(["#24895e", "#e7a822", "#c14649"])
        matrix = [[levels[row["congestion"]] for row in samples] for _, samples in led]
        image = ax.imshow(matrix, aspect="auto", interpolation="nearest", cmap=colors, vmin=-.5, vmax=2.5)
        ax.set_yticks(range(len(led)), [name for name, _ in led])
        ax.set(title="Experiment 2 · Recorded LED states per run", xlabel="Simulation time (s)")
        colorbar = fig.colorbar(image, ax=ax, ticks=[0, 1, 2])
        colorbar.ax.set_yticklabels(levels)
        save(fig, output, "congestion")


def main(experiment):
    parser = argparse.ArgumentParser()
    parser.add_argument("run", type=Path)
    args = parser.parse_args()
    token = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + uuid4().hex[:6]
    output = args.run / f"analysis-{token}"
    output.mkdir()
    from common.services import ROOT
    log_dir = ROOT / "verification" / "log" / "exp" / f"{experiment}-{args.run.resolve().name}"
    log_dir.mkdir(parents=True, exist_ok=True)
    with (log_dir / f"analyzer-{token}.log").open("x") as log:
        try:
            rows = read_csv(args.run / "summary.csv")
            config = json.loads((args.run / "config.json").read_text())
            write_csv(output / "aggregate.csv", aggregate(rows, "strategy" if experiment == "exp1" else "profile"))
            if experiment == "exp1":
                dispatch_plots(args.run, rows, output)
            else:
                workload_plots(args.run, rows, config, output)
            print(f"PASS {output} (Matplotlib {matplotlib.__version__}) exit=0", file=log)
        except Exception:
            print("FAIL exit=1", file=log)
            traceback.print_exc(file=log)
            raise
    print(output)

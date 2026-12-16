"""Generate paired arrival traces, run the real scheduler, and collect measurements."""

import argparse
import csv
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import platform
from random import Random
from statistics import mean
import subprocess
import sys
import traceback
import time
from uuid import uuid4

from common.services import ROOT, services

USAGE = ("nurse", "doctor", "er", "or", "bed", "trolley")


def write_csv(path, rows, fields=None):
    with path.open("x", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fields or list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def workload(seed, schedule):
    rng = Random(seed)
    times = [second for start, end, spacing in schedule for second in range(start, end, spacing)]
    if times != sorted(set(times)):
        raise ValueError("Arrival windows must be ordered and must not overlap")
    rows = []
    for index, second in enumerate(times, 1):
        ambulance = index % 6 == 0
        severity = rng.randrange(40)
        level = 1 if severity < (28 if ambulance else 1) else 2 + severity % 4
        rows.append(dict(second=second, level=level, ambulance=int(ambulance),
                         needs_bed=int(ambulance or rng.randrange(4) == 0), delay_ms=rng.randrange(5) * 500))
    return rows


def observe(snapshot, tasks, origin):
    for task in snapshot["tasks"]:
        first = tasks.setdefault(task["id"], {"priority_at_creation": task["priority"]})
        first.update(task)
    queues = snapshot["clinic_schedule"]["queues"]
    waiting = dict(general=len(queues["general"]), er=len(queues["er"]), or_wait=len(queues["or"]),
                   triage=sum(p["status"] == "triage" for p in snapshot["patients"]),
                   observation=len(snapshot["observation_queue"]),
                   queued_tasks=sum(t["status"] in ("queued", "suspended", "parking_cart")
                                    for t in snapshot["tasks"]))
    performance, statistics = snapshot["performance"], snapshot["statistics"]
    congestion = snapshot.get("congestion", {})
    total = sum(value for name, value in waiting.items() if name != "queued_tasks")
    if congestion and congestion["queue"] != total:
        raise RuntimeError(f"Congestion queue {congestion['queue']} differs from measurement {total}")
    return {
        "second": (snapshot["clock_ms"] - origin) // 1000,
        **waiting,
        "patient_queue": total,
        **{key: congestion.get(key) for key in ("critical_waiting", "changed_ms", "yellow", "red")},
        "congestion": congestion.get("state"),
        "admitted": snapshot["simulation"]["spawned"],
        "active_patients": sum(p["status"] != "discharged" for p in snapshot["patients"]),
        "visits_done": performance["visits_done"],
        "preempted": statistics["preempted"], "resumed": performance["resumed"],
        **{f"{name}_utilization": ratio for name, ratio in zip(USAGE, performance["utilization"])},
    }


def duration(rows, end, predicate):
    return [(row[end] - row["created_ms"]) / 1000 for row in rows if predicate(row) and row[end] >= 0]


def burst_recovery(samples, burst_end):
    if burst_end is None:
        return "not_applicable", None
    threshold = max(row["patient_queue"] for row in samples if row["second"] < burst_end[0])
    after = [row for row in samples if row["second"] >= burst_end[1]]
    for index in range(len(after) - 9):
        if all(row["patient_queue"] <= threshold for row in after[index:index + 10]):
            return "recovered", after[index]["second"] - burst_end[1]
    return "not_recovered", None


def run_case(path, log, seed, strategy, schedule, config, burst):
    path.mkdir()
    trace = workload(seed, schedule)
    arrivals = {row["second"]: row for row in trace}
    trace_file = path / "arrival-trace.csv"
    write_csv(trace_file, trace, ["second", "level", "ambulance", "needs_bed", "delay_ms"])
    horizon = config["seconds"]
    if not all(0 <= second < horizon for second in arrivals):
        raise ValueError("Arrival lies outside the observation period")
    tasks, series, events = {}, [], {}
    rejected = 0
    wall_start = time.monotonic()
    with services(log, strategy=strategy, experiment=True, timing=config.get("timing", "fixed"),
                  role_aware=config.get("role_aware", False)) as client:
        client.http("/api/demo/simulation", dict(action="aging", aging_interval=config.get("aging_interval", 60)))
        client.http("/api/demo/simulation", dict(action="start", seed=seed,
                                                 initial=config["initial"], speed=1, interval=30))
        state = client.core("STATE")
        origin = state["clock_ms"]
        for second in range(horizon + 1):
            if second in arrivals:
                row = arrivals[second]
                try:
                    state = client.core("EXPERIMENT", "arrival", row["level"], row["ambulance"],
                                        row["needs_bed"], row["delay_ms"])
                except RuntimeError as error:
                    if not str(error).endswith("returned capacity"):
                        raise
                    rejected += 1
                    print(f"{second}s: arrival rejected at capacity: {row}", file=log, flush=True)
            series.append(observe(state, tasks, origin))
            for event in state["events"]:
                events[event["id"]] = {"observed_second": second, **event} if event["id"] not in events else events[event["id"]]
            if second < horizon:
                state = client.core("EXPERIMENT", "step", 4)
        if state["simulation"]["clock_ms"] != horizon * 1000:
            raise RuntimeError("Experiment clock did not reach configured horizon")
        if not client.http("/api/state/dashboard")["online"]:
            raise RuntimeError("FastAPI lost Core connection")

    with (path / "final-state.json").open("x", encoding="utf-8") as stream:
        json.dump(state, stream, ensure_ascii=False)
    write_csv(path / "timeseries.csv", series)
    write_csv(path / "congestion-transitions.csv",
              [row for i, row in enumerate(series) if i == 0 or row["congestion"] != series[i-1]["congestion"]])
    write_csv(path / "events.csv", [events[i] for i in sorted(events)])
    task_fields = ["id", "kind", "patient", "nurse", "priority_at_creation", "priority", "status",
                   "created_ms", "assigned_ms", "accepted_ms", "arrived_ms", "finished_ms", "preempted_task"]
    write_csv(path / "tasks.csv", [{key: task[key] for key in task_fields} for task in tasks.values()], task_fields)
    routine = duration(tasks.values(), "finished_ms", lambda t: t["priority_at_creation"] >= 3 and t["status"] == "done")
    emergency = duration(tasks.values(), "arrived_ms", lambda t: t["priority_at_creation"] <= 1)
    statistics, performance = state["statistics"], state["performance"]
    recovery, recovery_seconds = burst_recovery(series, burst)
    completed = sum(t["status"] == "done" for t in tasks.values())
    unfinished = sum(t["status"] != "done" for t in tasks.values())
    nurse_metrics = state["nurse_metrics"]
    leds = state["congestion"]["duration_ms"]
    write_csv(path / "nurses.csv", [{**nurse, "utilization": nurse["busy_ms"] / (horizon * 1000)}
                                    for nurse in nurse_metrics["staff"]])
    return {
        "simulation_seconds": horizon, "wall_seconds": time.monotonic() - wall_start,
        "cross_role": nurse_metrics["cross_role"], "reserve_routine_s": nurse_metrics["reserve_routine_ms"] / 1000,
        "green_s": leds[0] / 1000, "yellow_s": leds[1] / 1000, "red_s": leds[2] / 1000,
        "max_critical_waiting": max(row["critical_waiting"] for row in series),
        "trace_sha256": hashlib.sha256(trace_file.read_bytes()).hexdigest(),
        "planned_arrivals": len(trace), "rejected_arrivals": rejected,
        "routine_completed": len(routine), "routine_mean_s": mean(routine) if routine else None,
        "routine_max_s": max(routine, default=None),
        "emergency_arrived": len(emergency), "emergency_mean_s": mean(emergency) if emergency else None,
        "emergency_max_s": max(emergency, default=None),
        "wait_count": statistics["wait_count"],
        "wait_mean_s": statistics["wait_ms"] / statistics["wait_count"] / 1000 if statistics["wait_count"] else None,
        "wait_max_s": performance["max_wait_ms"] / 1000 if statistics["wait_count"] else None,
        "completed": completed, "unfinished": unfinished,
        "patient_queue_mean": mean(row["patient_queue"] for row in series),
        "patient_queue_max": max(row["patient_queue"] for row in series),
        "patient_queue_final": series[-1]["patient_queue"],
        "queued_tasks_max": max(row["queued_tasks"] for row in series),
        "visits_per_minute": series[-1]["visits_done"] * 60 / horizon,
        "discharged": series[-1]["admitted"] - series[-1]["active_patients"],
        "preempted": series[-1]["preempted"], "resumed": series[-1]["resumed"],
        "burst_recovery": recovery, "burst_recovery_s": recovery_seconds,
        **{f"{name}_utilization": series[-1][f"{name}_utilization"] for name in USAGE},
    }


def main(experiment):
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", type=Path, default=ROOT / "exp" / experiment / "config.json")
    parser.add_argument("--pilot", action="store_true")
    parser.add_argument("--strategy", choices=("original", "fixed-order", "eat", "ect"),
                        help="Override the selected strategy for exp2")
    args = parser.parse_args()
    if args.strategy and experiment != "exp2":
        parser.error("--strategy applies to exp2")
    config = json.loads(args.config.read_text())
    config.setdefault("aging_interval", 60)
    phase = "pilot" if args.pilot else "formal"
    run_id = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + phase + "-" + uuid4().hex[:6]
    output = ROOT / "exp" / "results" / experiment / run_id
    output.mkdir(parents=True)
    (output / "config.json").write_text(json.dumps(config, indent=2) + "\n")
    log_dir = ROOT / "verification" / "log" / "exp" / f"{experiment}-{run_id}"
    log_dir.mkdir(parents=True)
    log_path = log_dir / "runner.log"
    (output / "source.diff").write_bytes(subprocess.check_output(["git", "diff", "HEAD"], cwd=ROOT))
    source_files = sorted([*ROOT.glob("rpi/*.[ch]"), *ROOT.glob("server/*.py"),
                           *ROOT.glob("exp/common/*.py"), *ROOT.glob(f"exp/{experiment}/*.py")])
    (output / "source-sha256.json").write_text(json.dumps(
        {str(source.relative_to(ROOT)): hashlib.sha256(source.read_bytes()).hexdigest() for source in source_files},
        indent=2) + "\n")
    scenarios = config["schedules"]
    seeds = config["pilot_seeds"] if args.pilot else config["seeds"]
    strategies = config["strategies"] if experiment == "exp1" else [args.strategy or config["strategy"]]
    metadata = {
        "commit": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "source_diff_sha256": hashlib.sha256(subprocess.check_output(["git", "diff", "HEAD"], cwd=ROOT)).hexdigest(),
        "core_sha256": hashlib.sha256((ROOT / "rpi" / "er-core").read_bytes()).hexdigest(),
        "compiler": subprocess.check_output(["cc", "--version"], text=True).splitlines()[0],
        "os": platform.freedesktop_os_release()["PRETTY_NAME"], "kernel": platform.release(),
        "python": platform.python_version(), "phase": phase, "strategies": strategies, "seeds": seeds,
        "log": str(log_path.relative_to(ROOT)),
    }
    (output / "run.json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(output.relative_to(ROOT), flush=True)
    results = []
    with log_path.open("x") as log:
        try:
            for seed in seeds:
                for profile, schedule in scenarios.items():
                    for strategy in strategies:
                        name = f"{seed}-{profile}-{strategy}"
                        print(f"RUN {name}", file=log, flush=True)
                        result = run_case(output / name, log, seed, strategy, schedule, config,
                                          config.get("burst_window") if profile == "burst" else None)
                        results.append({"seed": seed, "profile": profile, "strategy": strategy, **result})
                        print(f"PASS {name}", file=log, flush=True)
            write_csv(output / "summary.csv", results)
            print("PASS exit=0", file=log, flush=True)
        except Exception:
            print("FAIL exit=1", file=log)
            traceback.print_exc(file=log)
            raise

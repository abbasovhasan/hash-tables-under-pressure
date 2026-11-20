#!/usr/bin/env python3
"""Apply the frozen T14 protocol and record every attempted trial."""

import argparse
import csv
from datetime import datetime, timezone
import hashlib
import itertools
import json
import os
from pathlib import Path
import platform
import random
import resource
import subprocess
import time

from get_wikispeedia import TABLE_HASHES, verify


ROOT = Path(__file__).resolve().parents[1]
PROTOCOL = ROOT / "experiment/protocol.json"
CONFIG_FIELDS = ("seed", "load_percent", "strategy", "hash")
PROBES = ("mean_comparisons", "comparisons_q25", "comparisons_median",
          "comparisons_q75", "comparisons_p95")
TIMING = ("ns_median", "ns_q25", "ns_q75", "ns_repeats")
LOOKUP_FIELDS = (
    "domain", "index", "outcome", "n", "capacity", "actual_load", "query_count",
    "mean_build_comparisons", "occupied_home_slots", "max_keys_at_home",
) + PROBES + TIMING
GRAPH_FIELDS = (
    "outcome", "path_count", "vertex_capacity", "edge_capacity", "actual_vertex_load",
    "actual_edge_load", "vertex_lookups", "vertex_comparisons", "edge_lookups",
    "edge_comparisons",
) + PROBES + TIMING


def utc_now():
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def run_checked(command):
    return subprocess.run(command, cwd=ROOT, check=True, text=True, capture_output=True).stdout.strip()


def file_hash(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def source_hash():
    paths = sorted((ROOT / "src").glob("*")) + [ROOT / "Makefile", Path(__file__).resolve()]
    manifest = "\n".join(f"{path.relative_to(ROOT)} {file_hash(path)}" for path in paths)
    return hashlib.sha256(manifest.encode()).hexdigest()


def describe_cpu():
    cpuinfo = Path("/proc/cpuinfo")
    if cpuinfo.is_file():
        for line in cpuinfo.read_text().splitlines():
            if line.startswith("model name") and ":" in line:
                return line.split(":", 1)[1].strip()
    return platform.processor() or platform.machine()


def revision():
    completed = subprocess.run(["git", "rev-parse", "--verify", "HEAD"], cwd=ROOT,
                               capture_output=True, text=True, check=False)
    return completed.stdout.strip() if completed.returncode == 0 else None


def run_capped(command, wall_seconds, cap_bytes):
    def cap_address_space():
        resource.setrlimit(resource.RLIMIT_AS, (cap_bytes, cap_bytes))

    return subprocess.run(command, cwd=ROOT, text=True, capture_output=True,
                          timeout=wall_seconds, preexec_fn=cap_address_space, check=False)


def parse_results(output, timing_repeats):
    expected_lookups = set(itertools.product(("real", "random"), ("vertex", "edge"), ("hit", "miss")))
    expected_graph = {"accepted", "unknown_title", "missing_edge"}
    lookup_rows = []
    graph_rows = []

    for kind, *row in csv.reader(output.splitlines()):
        if len(row[-1].split("|")) != timing_repeats:
            raise ValueError("Wrong number of timing samples")
        if kind == "lookup" and len(row) == len(LOOKUP_FIELDS):
            expected_lookups.remove(tuple(row[:3]))
            lookup_rows.append(row)
        elif kind == "graph" and len(row) == len(GRAPH_FIELDS):
            expected_graph.remove(row[0])
            graph_rows.append(row)
        else:
            raise ValueError("Malformed benchmark output")
    if expected_lookups or expected_graph:
        raise ValueError("Missing trial rows")
    return lookup_rows, graph_rows


def configurations(protocol, phase):
    rng = random.Random(protocol["execution_order_seed"])
    blocks = list(itertools.product(phase["seeds"], protocol["load_percent"]))
    rng.shuffle(blocks)
    for seed, load in blocks:
        variants = list(itertools.product(protocol["strategies"], protocol["hashes"]))
        rng.shuffle(variants)
        for strategy, hash_fn in variants:
            yield seed, load, strategy, hash_fn


def collect(output, executable, dataset, protocol, phase):
    caps = (protocol["time_cap_seconds"], protocol["address_space_cap_mib"] * 1024**2)
    configs = list(configurations(protocol, phase))
    failures = 0
    start = time.perf_counter()

    with (output / "runs.csv").open("w", newline="") as ledger, \
            (output / "lookup_trials.csv").open("w", newline="") as lookups, \
            (output / "graph_trials.csv").open("w", newline="") as graph:
        run_writer = csv.writer(ledger)
        lookup_writer = csv.writer(lookups)
        graph_writer = csv.writer(graph)
        run_writer.writerow(CONFIG_FIELDS + ("status", "elapsed_s", "exit_code", "detail"))
        lookup_writer.writerow(CONFIG_FIELDS + LOOKUP_FIELDS)
        graph_writer.writerow(CONFIG_FIELDS + GRAPH_FIELDS)

        for index, (seed, load, strategy, hash_fn) in enumerate(configs, start=1):
            command = [executable, "trial", dataset, strategy, hash_fn, str(load), str(seed),
                       str(phase["queries_per_class"]), str(phase["timing_repeats"]),
                       str(phase["paths_per_outcome"])]
            began = time.perf_counter()
            status = "ok"
            detail = ""
            exit_code = ""
            try:
                completed = run_capped(command, *caps)
                exit_code = completed.returncode
                if exit_code == 0:
                    lookup_rows, graph_rows = parse_results(completed.stdout, phase["timing_repeats"])
                    lookup_writer.writerows(([seed, load, strategy, hash_fn, *row] for row in lookup_rows))
                    graph_writer.writerows(([seed, load, strategy, hash_fn, *row] for row in graph_rows))
                else:
                    detail = completed.stderr.strip()[:800]
                    status = "allocation_failed" if "bad_alloc" in detail else "error"
            except subprocess.TimeoutExpired:
                status = "timeout"
                detail = f"Exceeded {caps[0]} seconds wall time"
            except (ValueError, IndexError, KeyError, OSError) as error:
                status = "error"
                detail = str(error)

            elapsed = time.perf_counter() - began
            run_writer.writerow((seed, load, strategy, hash_fn, status, f"{elapsed:.6f}", exit_code, detail))
            for stream in (ledger, lookups, graph):
                stream.flush()
            if status != "ok":
                failures += 1
                print(f"Trial {seed}/{load}/{strategy}/{hash_fn}: {status} ({detail})", flush=True)
            if index % 20 == 0 or index == len(configs):
                print(f"{index}/{len(configs)} trials finished", flush=True)
    return len(configs), failures, time.perf_counter() - start


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=("pilot", "main"))
    parser.add_argument("--dataset", type=Path, default=ROOT / "data/wikispeedia")
    parser.add_argument("--output", type=Path, required=True, help="New output directory")
    args = parser.parse_args()
    dataset = args.dataset.resolve()
    output = args.output.resolve()

    for name, expected in TABLE_HASHES.items():
        verify((dataset / name).read_bytes(), expected, dataset / name)
    if output.exists():
        raise SystemExit(f"Choose a new output directory. {output} already exists.")

    protocol = json.loads(PROTOCOL.read_text())
    phase = protocol[args.phase]
    compiler = protocol["compiler"]
    compile_command = ["make", "-B", "all", "test", f"CXX={compiler}",
                       f"CXXFLAGS={protocol['compiler_flags']}"]
    build_log = run_checked(compile_command)
    executable = ROOT / "build/t14"
    verification = run_capped(
        [executable, "verify", dataset], protocol["time_cap_seconds"],
        protocol["address_space_cap_mib"] * 1024**2
    )
    if verification.returncode != 0:
        raise SystemExit(verification.stderr.strip())
    print(verification.stdout.strip(), flush=True)

    metadata = {
        "phase": args.phase,
        "started_at_utc": utc_now(),
        "protocol_sha256": file_hash(PROTOCOL),
        "protocol_notes_sha256": file_hash(PROTOCOL.with_name("PROTOCOL.md")),
        "benchmark_source_sha256": source_hash(),
        "executable_sha256": file_hash(executable),
        "git_revision_at_run": revision(),
        "dataset_sha256": TABLE_HASHES,
        "platform": platform.platform(),
        "cpu": describe_cpu(),
        "available_logical_cpus": len(os.sched_getaffinity(0)),
        "compiler": run_checked([compiler, "--version"]).splitlines()[0],
        "compile_command": compile_command,
        "python": platform.python_version(),
        "build_log": build_log,
        "verification": verification.stdout.strip(),
    }

    output.mkdir(parents=True)
    (output / "environment.json").write_text(json.dumps(metadata, indent=2) + "\n")
    count, failures, elapsed = collect(output, executable, dataset, protocol, phase)
    metadata.update(trials=count, incomplete_trials=failures, wall_seconds=round(elapsed, 3),
                    finished_at_utc=utc_now())
    (output / "environment.json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(f"{count - failures}/{count} complete in {elapsed:.2f} seconds", flush=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Summarize completed T14 trials and evaluate the checkpoint predictions."""

import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import itertools
import json
from pathlib import Path
from statistics import fmean, median

from run_experiment import CONFIG_FIELDS, PROTOCOL


LOOKUP_KEY = ("domain", "index", "outcome", "load_percent", "strategy", "hash")
GRAPH_KEY = ("outcome", "load_percent", "strategy", "hash")


def read_csv(path):
    with path.open(newline="") as source:
        return list(csv.DictReader(source))


def write_csv(path, rows):
    with path.open("w", newline="") as destination:
        writer = csv.DictWriter(destination, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def quantile(values, fraction):
    values = sorted(values)
    position = (len(values) - 1) * fraction
    lo = int(position)
    hi = min(lo + 1, len(values) - 1)
    return values[lo] + (position - lo) * (values[hi] - values[lo])


def numeric(row, column):
    return float(row[column])


def measures(rows):
    seed_means = [numeric(row, "mean_comparisons") for row in rows]
    seed_times = [numeric(row, "ns_median") for row in rows]
    return {
        "complete_seeds": len(rows),
        "mean_comparisons": fmean(seed_means),
        "seed_mean_q25": quantile(seed_means, 0.25),
        "seed_mean_q75": quantile(seed_means, 0.75),
        "median_per_seed_probe_median": median(numeric(row, "comparisons_median") for row in rows),
        "median_per_seed_probe_p95": median(numeric(row, "comparisons_p95") for row in rows),
        "ns_seed_median": median(seed_times),
        "ns_seed_q25": quantile(seed_times, 0.25),
        "ns_seed_q75": quantile(seed_times, 0.75),
        "median_within_seed_timing_iqr_ns": median(
            numeric(row, "ns_q75") - numeric(row, "ns_q25") for row in rows
        ),
    }


def theory(strategy, outcome, n, capacity):
    alpha = n / capacity
    if strategy == "chaining":
        return 1 + (n - 1) / (2 * capacity) if outcome == "hit" else alpha
    slack = 1 - alpha
    return (1 + 1 / slack) / 2 if outcome == "hit" else (1 / slack**2 - 1) / 2


def group_by_seed(rows, columns):
    groups = defaultdict(dict)
    for row in rows:
        name = tuple(row[column] for column in columns)
        if row["seed"] in groups[name]:
            raise ValueError(f"Duplicate seed in {name}")
        groups[name][row["seed"]] = row
    return groups


def summarize_lookups(groups):
    summaries = []
    for key, seeds in sorted(groups.items()):
        rows = list(seeds.values())
        row = rows[0]
        n, capacity = int(row["n"]), int(row["capacity"])
        prediction = theory(row["strategy"], row["outcome"], n, capacity)
        observed = measures(rows)
        summaries.append(dict(zip(LOOKUP_KEY, key)) | {
            "n": n, "capacity": capacity, "actual_load": n / capacity,
            "queries_per_seed": int(row["query_count"]),
            "ideal_comparisons": prediction,
            "relative_model_error": (observed["mean_comparisons"] - prediction) / prediction,
            "mean_build_comparisons": fmean(numeric(item, "mean_build_comparisons") for item in rows),
            "mean_fraction_distinct_homes": fmean(numeric(item, "occupied_home_slots") / n for item in rows),
            "median_max_keys_at_home": median(numeric(item, "max_keys_at_home") for item in rows),
        } | observed)
    return summaries


def summarize_graph(groups):
    summaries = []
    for key, seeds in sorted(groups.items()):
        rows = list(seeds.values())
        vertex_calls = sum(int(row["vertex_lookups"]) for row in rows)
        edge_calls = sum(int(row["edge_lookups"]) for row in rows)
        summaries.append(dict(zip(GRAPH_KEY, key)) | {
            "paths_per_seed": int(rows[0]["path_count"]),
            "comparisons_per_title_lookup": sum(int(row["vertex_comparisons"]) for row in rows) / vertex_calls,
            "comparisons_per_link_lookup": (
                sum(int(row["edge_comparisons"]) for row in rows) / edge_calls if edge_calls else None
            ),
        } | measures(rows))
    return summaries


def matched(left, right):
    return [(left[seed], right[seed]) for seed in sorted(left.keys() & right.keys())]


def summarize_penalty(groups):
    rows = []
    for key, full_key in sorted(groups.items()):
        if key[-1] != "fnv":
            continue
        pairs = matched(full_key, groups.get((*key[:-1], "prefix"), {}))
        if not pairs:
            continue
        full = fmean(numeric(a, "mean_comparisons") for a, _ in pairs)
        weak = fmean(numeric(b, "mean_comparisons") for _, b in pairs)
        differences = [numeric(b, "mean_comparisons") - numeric(a, "mean_comparisons") for a, b in pairs]
        rows.append(dict(zip(LOOKUP_KEY[:-1], key[:-1])) | {
            "matched_seeds": len(pairs),
            "full_key_mean": full, "prefix_mean": weak,
            "added_comparisons": weak - full, "prefix_over_full": weak / full if full else None,
            "paired_difference_q25": quantile(differences, 0.25),
            "paired_difference_q75": quantile(differences, 0.75),
        })
    return rows


def summarize_timing(groups):
    rows = []
    for key, chaining in sorted(groups.items()):
        if key[-2] != "chaining":
            continue
        pairs = matched(chaining, groups.get((*key[:-2], "linear", key[-1]), {}))
        if not pairs:
            continue
        ratios = [numeric(b, "ns_median") / numeric(a, "ns_median") for a, b in pairs]
        low, high = quantile(ratios, 0.25), quantile(ratios, 0.75)
        rows.append(dict(zip((*LOOKUP_KEY[:-2], "hash"), (*key[:-2], key[-1]))) | {
            "matched_seeds": len(ratios),
            "linear_over_chaining_median": median(ratios),
            "ratio_q25": low, "ratio_q75": high,
            "seeds_linear_faster": sum(ratio < 1 for ratio in ratios),
            "seeds_chaining_faster": sum(ratio > 1 for ratio in ratios),
            "iqr_position_relative_to_parity": "above" if low > 1 else ("below" if high < 1 else "spans"),
        })
    return rows


def degradation(groups, protocol):
    rows = []
    for domain, kind, hash_fn in itertools.product(("real", "random"), ("vertex", "edge"), protocol["hashes"]):
        row = {"domain": domain, "index": kind, "hash": hash_fn, "previous_load_percent": None,
               "first_load_percent": None, "mean_miss_at_crossing": None,
               "seeds_at_or_above_threshold": None, "seeds_at_crossing": None,
               "missing_loads": ""}
        prior = None
        missing = []
        for load in protocol["load_percent"]:
            seeds = groups.get((domain, kind, "miss", str(load), "linear", hash_fn), {})
            if not seeds:
                missing.append(str(load))
                continue
            costs = [numeric(item, "mean_comparisons") for item in seeds.values()]
            threshold = protocol["degradation_miss_comparisons"]
            if row["first_load_percent"] is None and fmean(costs) >= threshold:
                row.update(previous_load_percent=prior, first_load_percent=load,
                           mean_miss_at_crossing=fmean(costs),
                           seeds_at_or_above_threshold=sum(cost >= threshold for cost in costs),
                           seeds_at_crossing=len(costs))
            prior = load
        row["missing_loads"] = "|".join(missing)
        rows.append(row)
    return rows


def evaluate_hypotheses(groups, lookup_summaries, penalties, protocol):
    rises = {}
    for kind in ("vertex", "edge"):
        low, high = (str(protocol["load_percent"][i]) for i in (0, -1))
        cells = {
            (strategy, load): groups.get(("real", kind, "miss", load, strategy, "fnv"), {})
            for strategy in protocol["strategies"] for load in (low, high)
        }
        seeds = set.intersection(*(set(cell) for cell in cells.values()))
        if seeds:
            rises[kind] = {
                strategy: fmean(numeric(cells[strategy, high][seed], "mean_comparisons") -
                                numeric(cells[strategy, low][seed], "mean_comparisons") for seed in seeds)
                for strategy in protocol["strategies"]
            }
    eligible = [row for row in lookup_summaries
                if row["hash"] == "fnv" and row["domain"] == "random"
                and int(row["load_percent"]) >= 50
                and row["complete_seeds"] == len(protocol["main"]["seeds"])]
    within = sum(abs(row["relative_model_error"]) <= protocol["comparison_tolerance_fraction"]
                 for row in eligible)

    def hit_penalty(domain, kind, strategy):
        return next((row["added_comparisons"] for row in penalties if
                     (row["domain"], row["index"], row["outcome"], row["load_percent"], row["strategy"])
                     == (domain, kind, "hit", "80", strategy)), None)

    at_eighty = {
        strategy: {f"{domain}_{kind}": hit_penalty(domain, kind, strategy)
                   for domain, kind in (("real", "vertex"), ("real", "edge"), ("random", "edge"))}
        for strategy in protocol["strategies"]
    }
    complete_penalties = all(value is not None for cell in at_eighty.values() for value in cell.values())
    return {
        "H1": {
            "supported": (all(cell["linear"] > cell["chaining"] for cell in rises.values())
                          if len(rises) == 2 else None),
            "increase_in_miss_comparisons": rises,
        },
        "H2": {"supported": within >= 24 if len(eligible) == 32 else None,
               "within_twenty_percent": within, "eligible_cells": len(eligible)},
        "H3": {"supported": (all(cell["real_edge"] > cell["real_vertex"] > 0 for cell in at_eighty.values())
                             if complete_penalties else None)},
        "H4": {"supported": (all(cell["real_edge"] > cell["random_edge"] for cell in at_eighty.values())
                             if complete_penalties else None)},
        "hit_penalties_at_eighty": at_eighty,
    }


def validate_trial_tables(ledger, lookup_rows, graph_rows, protocol):
    def config(row):
        return tuple(row[field] for field in CONFIG_FIELDS)

    planned = {
        tuple(map(str, parts))
        for parts in itertools.product(protocol["main"]["seeds"], protocol["load_percent"],
                                       protocol["strategies"], protocol["hashes"])
    }
    if len(ledger) != len(planned) or {config(row) for row in ledger} != planned:
        raise ValueError("The ledger does not cover the frozen main grid")
    complete = {config(row) for row in ledger if row["status"] == "ok"}
    for rows, count in ((lookup_rows, 8), (graph_rows, 3)):
        if Counter(config(row) for row in rows) != {trial: count for trial in complete}:
            raise ValueError("Trial rows disagree with the run ledger")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path, help="Directory created by run_experiment.py main")
    args = parser.parse_args()
    directory = args.results
    metadata = json.loads((directory / "environment.json").read_text())
    frozen = PROTOCOL.read_bytes()
    if metadata["phase"] != "main" or metadata["protocol_sha256"] != hashlib.sha256(frozen).hexdigest():
        raise SystemExit("Choose a completed main run of the frozen protocol")
    protocol = json.loads(frozen)

    ledger = read_csv(directory / "runs.csv")
    lookup_rows = read_csv(directory / "lookup_trials.csv")
    graph_rows = read_csv(directory / "graph_trials.csv")
    validate_trial_tables(ledger, lookup_rows, graph_rows, protocol)
    lookup_groups = group_by_seed(lookup_rows, LOOKUP_KEY)
    graph_groups = group_by_seed(graph_rows, GRAPH_KEY)
    lookups = summarize_lookups(lookup_groups)
    penalties = summarize_penalty(lookup_groups)

    write_csv(directory / "lookup_summary.csv", lookups)
    write_csv(directory / "graph_summary.csv", summarize_graph(graph_groups))
    write_csv(directory / "hash_penalty.csv", penalties)
    write_csv(directory / "paired_timing.csv", summarize_timing(lookup_groups))
    write_csv(directory / "degradation.csv", degradation(lookup_groups, protocol))
    findings = {"trials_by_status": dict(Counter(row["status"] for row in ledger)),
                "wall_seconds": metadata["wall_seconds"],
                "hypotheses": evaluate_hypotheses(lookup_groups, lookups, penalties, protocol)}
    (directory / "findings.json").write_text(json.dumps(findings, indent=2) + "\n")
    print(json.dumps(findings, indent=2))


if __name__ == "__main__":
    main()

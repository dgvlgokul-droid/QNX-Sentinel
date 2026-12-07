#!/usr/bin/env python3
"""Evaluate and aggregate multi-repetition QNX Sentinel campaigns."""

import argparse
import csv
import json
import re
import statistics
from pathlib import Path

from sentinel_eval import DEFAULT_DEADLINES_MS, evaluate_pair, load_trace_bundle


def agg_stats(values):
    if not values:
        return None
    return {
        "n": len(values),
        "min": min(values),
        "median": statistics.median(values),
        "mean": statistics.mean(values),
        "stdev": statistics.stdev(values) if len(values) > 1 else 0.0,
        "max": max(values),
    }


def discover_pairs(results_dir, prefix):
    rdir = Path(results_dir)
    pattern = re.compile(rf"^inj_{re.escape(prefix)}_(\d+)\.csv$")
    pairs = []
    for inj_path in sorted(rdir.glob(f"inj_{prefix}_*.csv")):
        m = pattern.match(inj_path.name)
        if not m:
            continue
        rep_id = m.group(1)
        mon_path = rdir / f"mon_{prefix}_{rep_id}.csv"
        if not mon_path.exists():
            raise FileNotFoundError(f"Missing monitor log for {inj_path}: {mon_path}")
        pairs.append((f"{prefix}_{rep_id}", inj_path, mon_path))
    return pairs


def aggregate_condition(condition, runs):
    if not runs:
        return None

    deadlines = {}
    for ms in DEFAULT_DEADLINES_MS:
        key = f"{ms}ms"
        deadlines[key] = {
            "injector_timely": agg_stats(
                [r["deadline_coverage"][key]["injector_timely"] for r in runs]
            ),
            "service": agg_stats(
                [r["deadline_coverage"][key]["service"] for r in runs]
            ),
            "end_to_end": agg_stats(
                [r["deadline_coverage"][key]["end_to_end"] for r in runs]
            ),
        }

    ep_ids = [ep["episode_id"] for ep in runs[0]["episodes"]]
    episodes_agg = []
    for idx, eid in enumerate(ep_ids):
        ep_slice = [r["episodes"][idx] for r in runs]
        episodes_agg.append({
            "episode_id": eid,
            "evidence_frames": ep_slice[0]["evidence_frames"],
            "examined_frames": agg_stats([e["examined_frames"] for e in ep_slice]),
            "dropped_frames": agg_stats([e["dropped_frames"] for e in ep_slice]),
            "frac_cov": agg_stats([e["frac_cov"] for e in ep_slice]),
            "any_cov_runs": sum(1 for e in ep_slice if e["any_cov"]),
            "all_cov_runs": sum(1 for e in ep_slice if e["all_cov"]),
            "detected_runs": sum(1 for e in ep_slice if e["detected"]),
            "alerted_frames": agg_stats([e["alerted_frames"] for e in ep_slice]),
        })

    return {
        "condition": condition,
        "repetitions": len(runs),
        "all_accounting_pass": all(r["accounting_pass"] for r in runs),
        "attempted": agg_stats([r["injector_attempted"] for r in runs]),
        "unattempted": agg_stats([r["injector_unattempted"] for r in runs]),
        "enqueued": agg_stats([r["injector_enqueued"] for r in runs]),
        "dropped": agg_stats([r["injector_dropped"] for r in runs]),
        "examined": agg_stats([r["monitor_examined"] for r in runs]),
        "drop_fraction": agg_stats([r["drop_fraction"] for r in runs]),
        "uncovered_fraction": agg_stats([r["uncovered_fraction"] for r in runs]),
        "attack_true_positives": agg_stats([r["attack_true_positives"] for r in runs]),
        "attack_missed": agg_stats([r["attack_missed"] for r in runs]),
        "benign_false_positives": agg_stats([r["benign_false_positives"] for r in runs]),
        "injector_lateness_median_ns": agg_stats(
            [r["injector_lateness_ns"]["median"] for r in runs]
        ),
        "injector_lateness_p99_ns": agg_stats(
            [r["injector_lateness_ns"]["p99"] for r in runs]
        ),
        "service_latency_median_ns": agg_stats(
            [r["service_latency_ns"]["median"] for r in runs]
        ),
        "service_latency_p99_ns": agg_stats(
            [r["service_latency_ns"]["p99"] for r in runs]
        ),
        "end_to_end_latency_median_ns": agg_stats(
            [r["end_to_end_latency_ns"]["median"] for r in runs]
        ),
        "end_to_end_latency_p99_ns": agg_stats(
            [r["end_to_end_latency_ns"]["p99"] for r in runs]
        ),
        "deadline_coverage": deadlines,
        "episodes": episodes_agg,
    }


def main():
    parser = argparse.ArgumentParser(description="Aggregate multi-repetition campaign results.")
    parser.add_argument("--trace-dir", default="host/traces")
    parser.add_argument("--results-dir", default="host/results")
    parser.add_argument("--out-json", default="host/results/campaign_summary.json")
    parser.add_argument("--out-runs-csv", default="host/results/campaign_runs.csv")
    parser.add_argument("--out-episodes-csv", default="host/results/campaign_episodes.csv")
    args = parser.parse_args()

    bundle = load_trace_bundle(args.trace_dir)
    base_pairs = discover_pairs(args.results_dir, "base")
    stall_pairs = discover_pairs(args.results_dir, "stall")

    if not base_pairs and not stall_pairs:
        raise SystemExit(f"No repetition files found in {args.results_dir}")

    all_runs = []
    base_runs = []
    stall_runs = []

    for run_id, inj_p, mon_p in base_pairs:
        res = evaluate_pair(bundle, inj_p, mon_p, condition="baseline", strict=True)
        res["run_id"] = run_id
        base_runs.append(res)
        all_runs.append(res)

    for run_id, inj_p, mon_p in stall_pairs:
        res = evaluate_pair(bundle, inj_p, mon_p, condition="stall", strict=True)
        res["run_id"] = run_id
        stall_runs.append(res)
        all_runs.append(res)

    summary = {
        "trace_frames": bundle["frame_count"],
        "conditions": {
            "baseline": aggregate_condition("baseline", base_runs),
            "stall": aggregate_condition("stall", stall_runs),
        },
        "runs": all_runs,
    }

    Path(args.out_json).write_text(json.dumps(summary, indent=2) + "\n")

    run_rows = []
    ep_rows = []
    for r in all_runs:
        row = {
            "run_id": r["run_id"],
            "condition": r["condition"],
            "attempted": r["injector_attempted"],
            "unattempted": r["injector_unattempted"],
            "enqueued": r["injector_enqueued"],
            "dropped": r["injector_dropped"],
            "examined": r["monitor_examined"],
            "drop_fraction": r["drop_fraction"],
            "attack_tp": r["attack_true_positives"],
            "attack_missed": r["attack_missed"],
            "false_positives": r["benign_false_positives"],
            "inj_lateness_median_ns": r["injector_lateness_ns"]["median"],
            "inj_lateness_p99_ns": r["injector_lateness_ns"]["p99"],
            "service_lat_median_ns": r["service_latency_ns"]["median"],
            "service_lat_p99_ns": r["service_latency_ns"]["p99"],
            "e2e_lat_median_ns": r["end_to_end_latency_ns"]["median"],
            "e2e_lat_p99_ns": r["end_to_end_latency_ns"]["p99"],
        }
        for ms in DEFAULT_DEADLINES_MS:
            k = f"{ms}ms"
            row[f"inj_timely_{k}"] = r["deadline_coverage"][k]["injector_timely"]
            row[f"service_cov_{k}"] = r["deadline_coverage"][k]["service"]
            row[f"e2e_cov_{k}"] = r["deadline_coverage"][k]["end_to_end"]
        run_rows.append(row)

        for ep in r["episodes"]:
            ep_rows.append({
                "run_id": r["run_id"],
                "condition": r["condition"],
                "episode_id": ep["episode_id"],
                "evidence_frames": ep["evidence_frames"],
                "attempted_frames": ep["attempted_frames"],
                "dropped_frames": ep["dropped_frames"],
                "examined_frames": ep["examined_frames"],
                "frac_cov": ep["frac_cov"],
                "any_cov": ep["any_cov"],
                "all_cov": ep["all_cov"],
                "detected": ep["detected"],
                "alerted_frames": ep["alerted_frames"],
            })

    with Path(args.out_runs_csv).open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(run_rows[0].keys()))
        writer.writeheader()
        writer.writerows(run_rows)

    with Path(args.out_episodes_csv).open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(ep_rows[0].keys()))
        writer.writeheader()
        writer.writerows(ep_rows)

    print("===== QNX SENTINEL CAMPAIGN SUMMARY =====")
    for name, agg in summary["conditions"].items():
        if agg is None:
            continue
        print(f"\n[{name.upper()}] n={agg['repetitions']} accounting_all_pass={agg['all_accounting_pass']}")
        print(
            f"  Dropped: min={agg['dropped']['min']}, median={agg['dropped']['median']}, "
            f"max={agg['dropped']['max']} (drop_frac median={agg['drop_fraction']['median']:.2%})"
        )
        print(
            f"  Attack TP: min={agg['attack_true_positives']['min']}, "
            f"median={agg['attack_true_positives']['median']}, "
            f"max={agg['attack_true_positives']['max']} | "
            f"Missed median={agg['attack_missed']['median']} | "
            f"FP max={agg['benign_false_positives']['max']}"
        )
        print("  Deadline coverage (median across runs):")
        for k, d in agg["deadline_coverage"].items():
            print(
                f"    {k:>4}: inj_timely={d['injector_timely']['median']:.2%} "
                f"service={d['service']['median']:.2%} "
                f"end_to_end={d['end_to_end']['median']:.2%}"
            )
        for ep in agg["episodes"]:
            print(
                f"  Episode {ep['episode_id']}: "
                f"frac_cov=[{ep['frac_cov']['min']:.2%}, {ep['frac_cov']['max']:.2%}] "
                f"any_cov={ep['any_cov_runs']}/{agg['repetitions']} "
                f"all_cov={ep['all_cov_runs']}/{agg['repetitions']} "
                f"detected={ep['detected_runs']}/{agg['repetitions']}"
            )

    print("\nSaved:")
    print(" ", args.out_json)
    print(" ", args.out_runs_csv)
    print(" ", args.out_episodes_csv)


if __name__ == "__main__":
    main()

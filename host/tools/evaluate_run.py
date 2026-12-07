#!/usr/bin/env python3
"""Evaluate a single QNX Sentinel injector/monitor run pair."""

import argparse
import csv
import json
from pathlib import Path

from sentinel_eval import evaluate_pair, load_trace_bundle


def main():
    parser = argparse.ArgumentParser(description="Evaluate a single QNX Sentinel run.")
    parser.add_argument("--trace-dir", default="host/traces")
    parser.add_argument("--inj", default="host/results/inj_log.csv")
    parser.add_argument("--mon", default="host/results/mon_log.csv")
    parser.add_argument("--condition", default="baseline")
    parser.add_argument("--out-json", default=None, help="Optional JSON summary output path")
    parser.add_argument(
        "--out-episodes-csv", default=None, help="Optional episode CSV output path"
    )
    parser.add_argument(
        "--allow-partial",
        action="store_true",
        help="Allow incomplete injector/monitor logs (unattempted/dropped count as uncovered)",
    )
    args = parser.parse_args()

    bundle = load_trace_bundle(args.trace_dir)
    summary = evaluate_pair(
        bundle,
        args.inj,
        args.mon,
        condition=args.condition,
        strict=not args.allow_partial,
    )

    if args.out_json:
        Path(args.out_json).write_text(json.dumps(summary, indent=2) + "\n")

    if args.out_episodes_csv:
        ep_rows = []
        for ep in summary["episodes"]:
            ep_rows.append({
                "episode_id": ep["episode_id"],
                "evidence_frames": ep["evidence_frames"],
                "attempted_frames": ep["attempted_frames"],
                "unattempted_frames": ep["unattempted_frames"],
                "dropped_frames": ep["dropped_frames"],
                "examined_frames": ep["examined_frames"],
                "frac_cov": ep["frac_cov"],
                "any_cov": ep["any_cov"],
                "all_cov": ep["all_cov"],
                "detected": ep["detected"],
                "alerted_frames": ep["alerted_frames"],
            })
        with Path(args.out_episodes_csv).open("w", newline="") as f:
            writer = csv.DictWriter(f, fieldnames=list(ep_rows[0].keys()))
            writer.writeheader()
            writer.writerows(ep_rows)

    print(f"===== QNX SENTINEL EVALUATION ({args.condition.upper()}) =====")
    print("Trace frames:", summary["trace_frames"])
    print("Injector attempts:", summary["injector_attempted"])
    print("Unattempted:", summary["injector_unattempted"])
    print("Enqueued:", summary["injector_enqueued"])
    print("Dropped:", summary["injector_dropped"])
    print("Monitor examined:", summary["monitor_examined"])
    print("Observed examined fraction: {:.2%}".format(summary["observed_examined_fraction"]))
    print(
        "Injector timely coverage (period={} ns): {:.2%}".format(
            summary["injector_timely_period_ns"],
            summary["injector_timely_period_coverage"],
        )
    )

    print("\n===== DETECTION =====")
    print("Attack frames:", summary["attack_frames"])
    print("True positives:", summary["attack_true_positives"])
    print("Missed attacks (total):", summary["attack_missed"])
    print("  Dropped attack frames:", summary["attack_dropped"])
    print("  Unattempted attack frames:", summary["attack_unattempted"])
    print("  Unalerted examined attacks:", summary["attack_missed_examined"])
    print("False positives:", summary["benign_false_positives"])

    print("\n===== LATENCY DISTRIBUTIONS (ns, conditional on observed) =====")
    print("Injector lateness:", summary["injector_lateness_ns"])
    print("Service latency:  ", summary["service_latency_ns"])
    print("End-to-end latency:", summary["end_to_end_latency_ns"])

    print("\n===== DEADLINE COVERAGE (dropped & unattempted = uncovered) =====")
    print("Deadline | Injector timely | Service coverage | End-to-end coverage")
    for label, vals in summary["deadline_coverage"].items():
        print(
            f"{label:>6}   | "
            f"{vals['injector_timely']:>14.2%}  | "
            f"{vals['service']:>15.2%}  | "
            f"{vals['end_to_end']:>18.2%}"
        )

    print("\n===== EPISODE RESULTS =====")
    for ep in summary["episodes"]:
        print(
            f"Episode {ep['episode_id']}: "
            f"evidence={ep['evidence_frames']}, "
            f"examined={ep['examined_frames']}, "
            f"dropped={ep['dropped_frames']}, "
            f"unattempted={ep['unattempted_frames']}, "
            f"frac_cov={ep['frac_cov']:.2%}, "
            f"any_cov={ep['any_cov']}, "
            f"all_cov={ep['all_cov']}, "
            f"detected={ep['detected']}, "
            f"alerted_frames={ep['alerted_frames']}"
        )

    print("\n===== FINAL VALIDATION =====")
    print("Accounting pass:", summary["accounting_pass"])
    if args.out_json:
        print("Saved JSON:", args.out_json)
    if args.out_episodes_csv:
        print("Saved CSV:", args.out_episodes_csv)


if __name__ == "__main__":
    main()

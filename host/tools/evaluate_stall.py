#!/usr/bin/env python3
"""Evaluate a controlled-stall QNX Sentinel run."""

import argparse
import json
from pathlib import Path

from sentinel_eval import evaluate_pair, load_trace_bundle


def main():
    parser = argparse.ArgumentParser(description="Evaluate a controlled-stall run.")
    parser.add_argument("--trace-dir", default="host/traces")
    parser.add_argument("--inj", default="host/results/inj_stall.csv")
    parser.add_argument("--mon", default="host/results/mon_stall.csv")
    parser.add_argument("--out-json", default=None, help="Optional JSON output path")
    args = parser.parse_args()

    bundle = load_trace_bundle(args.trace_dir)
    summary = evaluate_pair(bundle, args.inj, args.mon, condition="stall", strict=True)

    if args.out_json:
        Path(args.out_json).write_text(json.dumps(summary, indent=2) + "\n")

    print("===== GLOBAL ACCOUNTING =====")
    print("Trace frames:", summary["trace_frames"])
    print("Attempts:", summary["injector_attempted"])
    print("Unattempted:", summary["injector_unattempted"])
    print("Enqueued:", summary["injector_enqueued"])
    print("Dropped:", summary["injector_dropped"])
    print("Examined:", summary["monitor_examined"])
    rng = summary["dropped_sequence_range"]
    print("Dropped sequence range:", tuple(rng) if rng else "None")
    print("Dropped attack frames:", summary["attack_dropped"])
    print("Dropped attack sequences:", summary["dropped_attack_sequences"])
    print("True positives:", summary["attack_true_positives"])
    print("Missed attacks:", summary["attack_missed"])
    print("False positives:", summary["benign_false_positives"])

    print("\n===== EPISODE COVERAGE =====")
    for ep in summary["episodes"]:
        print(
            f"Episode {ep['episode_id']}: "
            f"evidence={ep['evidence_frames']}, "
            f"examined={ep['examined_frames']}, "
            f"dropped={ep['dropped_frames']}, "
            f"frac_cov={ep['frac_cov']:.2%}, "
            f"any_cov={ep['any_cov']}, "
            f"all_cov={ep['all_cov']}, "
            f"detected={ep['detected']}, "
            f"alerted_frames={ep['alerted_frames']}"
        )

    print("\n===== DEADLINE COVERAGE =====")
    print("Dropped and unattempted frames count as uncovered.")
    print("Deadline | Injector timely | Service coverage | End-to-end coverage")
    for label, vals in summary["deadline_coverage"].items():
        print(
            f"{label:>6}   | "
            f"{vals['injector_timely']:>14.2%}  | "
            f"{vals['service']:>15.2%}  | "
            f"{vals['end_to_end']:>18.2%}"
        )

    print("\nVALIDATION: PASS")
    if args.out_json:
        print("Saved JSON:", args.out_json)


if __name__ == "__main__":
    main()

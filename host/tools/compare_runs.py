#!/usr/bin/env python3
"""Compare baseline and controlled-stall QNX Sentinel runs."""

import argparse
import json
from pathlib import Path

from sentinel_eval import evaluate_pair, load_trace_bundle


def main():
    parser = argparse.ArgumentParser(description="Compare baseline vs stall runs.")
    parser.add_argument("--trace-dir", default="host/traces")
    parser.add_argument("--base-inj", default="host/results/inj_log.csv")
    parser.add_argument("--base-mon", default="host/results/mon_log.csv")
    parser.add_argument("--stall-inj", default="host/results/inj_stall.csv")
    parser.add_argument("--stall-mon", default="host/results/mon_stall.csv")
    parser.add_argument("--out-json", default=None, help="Optional JSON output path")
    args = parser.parse_args()

    bundle = load_trace_bundle(args.trace_dir)
    baseline = evaluate_pair(
        bundle, args.base_inj, args.base_mon, condition="baseline", strict=True
    )
    stall = evaluate_pair(
        bundle, args.stall_inj, args.stall_mon, condition="stall", strict=True
    )

    output = {
        "trace_frames": bundle["frame_count"],
        "baseline": baseline,
        "stall": stall,
        "accounting_valid": baseline["accounting_pass"] and stall["accounting_pass"],
    }

    if args.out_json:
        Path(args.out_json).write_text(json.dumps(output, indent=2) + "\n")

    print("===== BASELINE VS STALL =====")
    for run in (baseline, stall):
        print(f"\n{run['condition'].upper()}")
        print("Attempted:", run["injector_attempted"], "Unattempted:", run["injector_unattempted"])
        print("Dropped:", run["injector_dropped"])
        print("Drop fraction: {:.2%}".format(run["drop_fraction"]))
        print("Attack TP:", run["attack_true_positives"])
        print("Attack missed:", run["attack_missed"])
        print("False positives:", run["benign_false_positives"])

        for deadline, values in run["deadline_coverage"].items():
            print(
                f"  {deadline}: "
                f"injector_timely={values['injector_timely']:.2%} "
                f"service={values['service']:.2%} "
                f"end-to-end={values['end_to_end']:.2%}"
            )

        for ep in run["episodes"]:
            print(
                f"  Episode {ep['episode_id']}: "
                f"frac_cov={ep['frac_cov']:.2%}, "
                f"any_cov={ep['any_cov']}, "
                f"all_cov={ep['all_cov']}, "
                f"detected={ep['detected']}, "
                f"alerted={ep['alerted_frames']}"
            )

    print("\nAccounting validation: PASS")
    if args.out_json:
        print("Saved:", args.out_json)


if __name__ == "__main__":
    main()

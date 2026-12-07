#!/usr/bin/env python3

import argparse
import csv
import json
import random
import struct
from pathlib import Path

HEADER = struct.Struct("<8sIIIIQQQ")
RECORD = struct.Struct("<QHBB8sI")

MAGIC = b"SNTTRC1\0"
VERSION = 1
BITRATE = 500_000
ATTACK_ID = 0x7F0
BENIGN_IDS = (0x100, 0x101, 0x102, 0x103)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out-dir", default="host/traces")
    parser.add_argument("--count", type=int, default=6000)
    parser.add_argument("--period-us", type=int, default=1000)
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()

    if args.count < 100 or args.period_us <= 0:
        raise SystemExit("count must be >= 100 and period-us must be positive")

    out = Path(args.out_dir)
    out.mkdir(parents=True, exist_ok=True)

    period_ns = args.period_us * 1000
    duration_ns = args.count * period_ns
    rng = random.Random(args.seed)

    episode_length = min(50, max(5, args.count // 100))
    starts = [
        args.count // 5,
        args.count // 2,
        (args.count * 4) // 5,
    ]

    episodes = []
    for episode_id, start in enumerate(starts, 1):
        start = min(start, args.count - episode_length)
        episodes.append({
            "episode_id": episode_id,
            "attack_type": "unexpected_can_id",
            "start": start,
            "end": start + episode_length - 1,
        })

    def episode_for(seq):
        for episode in episodes:
            if episode["start"] <= seq <= episode["end"]:
                return episode
        return None

    trace_path = out / "trace.bin"
    truth_path = out / "truth.csv"
    episodes_path = out / "episodes.csv"
    attempts_path = out / "attacker_attempts.csv"
    manifest_path = out / "manifest.json"

    with trace_path.open("wb") as binary, \
         truth_path.open("w", newline="") as truth_file, \
         attempts_path.open("w", newline="") as attempts_file:

        header = HEADER.pack(
            MAGIC, VERSION, HEADER.size, RECORD.size,
            0, args.count, BITRATE, duration_ns
        )
        binary.write(header)

        truth = csv.writer(truth_file)
        truth.writerow([
            "trace_seq", "scheduled_ns", "can_id",
            "ground_truth", "episode_id"
        ])

        attempts = csv.writer(attempts_file)
        attempts.writerow([
            "attempt_id", "attack_type", "scheduled_ns",
            "status", "trace_seq"
        ])

        attack_attempt_id = 0

        for seq in range(args.count):
            scheduled_ns = seq * period_ns
            episode = episode_for(seq)

            if episode:
                can_id = ATTACK_ID
                label = "attack"
                episode_id = episode["episode_id"]

                attack_attempt_id += 1
                attempts.writerow([
                    attack_attempt_id,
                    "unexpected_can_id",
                    scheduled_ns,
                    "transmitted",
                    seq,
                ])
            else:
                can_id = BENIGN_IDS[seq % len(BENIGN_IDS)]
                label = "benign"
                episode_id = ""

            payload = bytes(rng.randrange(256) for _ in range(8))

            binary.write(RECORD.pack(
                scheduled_ns,
                can_id,
                8,
                0,
                payload,
                0,
            ))

            truth.writerow([
                seq, scheduled_ns, f"0x{can_id:03X}",
                label, episode_id
            ])

    with episodes_path.open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow([
            "episode_id", "attack_type",
            "start_trace_seq", "end_trace_seq"
        ])
        for episode in episodes:
            writer.writerow([
                episode["episode_id"],
                episode["attack_type"],
                episode["start"],
                episode["end"],
            ])

    manifest = {
        "format": "QNX Sentinel synthetic trace",
        "format_version": VERSION,
        "seed": args.seed,
        "frame_count": args.count,
        "period_ns": period_ns,
        "duration_ns": duration_ns,
        "bitrate": BITRATE,
        "trace_header_bytes": HEADER.size,
        "trace_record_bytes": RECORD.size,
        "attack_identifier": f"0x{ATTACK_ID:03X}",
        "attack_model": "transmitted synthetic frames with unexpected CAN ID",
        "arbitration_losses_modelled": False,
        "detection_labels_stored_in_trace": False,
    }

    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")

    print(f"Generated {args.count} trace records")
    print(f"Trace size: {trace_path.stat().st_size} bytes")
    print(f"Record size: {RECORD.size} bytes")
    print(f"Attack episodes: {len(episodes)}")
    print(f"Attack attempts: {attack_attempt_id}")
    print(f"Output directory: {out.resolve()}")


if __name__ == "__main__":
    main()

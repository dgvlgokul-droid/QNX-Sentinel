#!/usr/bin/env python3
"""Shared trace and run-log validation and coverage calculation for QNX Sentinel."""

import csv
import json
import math
import statistics
from pathlib import Path

ALLOWED_CAN_IDS = {0x100, 0x101, 0x102, 0x103}
DEFAULT_DEADLINES_MS = (1, 2, 5, 10)


class ValidationError(RuntimeError):
    """Raised when trace, injector, monitor, or accounting invariants fail."""


def require(condition, message):
    if not condition:
        raise ValidationError("VALIDATION FAILED: " + message)


def read_csv(path):
    with Path(path).open(newline="") as f:
        return list(csv.DictReader(f))


def percentile(values, p):
    if not values:
        return None
    ordered = sorted(values)
    index = max(0, math.ceil(p * len(ordered)) - 1)
    return ordered[index]


def summarize_distribution(values):
    if not values:
        return {
            "count": 0,
            "min": None,
            "median": None,
            "p95": None,
            "p99": None,
            "max": None,
        }
    return {
        "count": len(values),
        "min": min(values),
        "median": statistics.median(values),
        "p95": percentile(values, 0.95),
        "p99": percentile(values, 0.99),
        "max": max(values),
    }


def load_trace_bundle(trace_dir="host/traces"):
    tdir = Path(trace_dir)
    manifest = json.loads((tdir / "manifest.json").read_text())
    truth = read_csv(tdir / "truth.csv")
    episodes = read_csv(tdir / "episodes.csv")

    expected_count = int(manifest["frame_count"])
    require(expected_count > 0, "Manifest frame_count must be positive")
    require(len(truth) == expected_count, "Ground-truth count mismatch")

    truth_by_seq = {}
    prev_sched = -1
    for row in truth:
        seq = int(row["trace_seq"])
        sched = int(row["scheduled_ns"])
        require(seq not in truth_by_seq, f"Duplicate truth sequence {seq}")
        require(0 <= seq < expected_count, f"Out-of-range truth sequence {seq}")
        require(sched >= 0, f"Negative scheduled_ns at {seq}")
        truth_by_seq[seq] = row

    require(
        set(truth_by_seq.keys()) == set(range(expected_count)),
        "Ground-truth sequences are not contiguous 0..N-1",
    )

    for seq in range(expected_count):
        sched = int(truth_by_seq[seq]["scheduled_ns"])
        if seq == 0:
            require(sched == 0, "First truth frame scheduled_ns must be 0")
        require(sched >= prev_sched, f"Non-monotonic scheduled_ns at {seq}")
        prev_sched = sched

    parsed_episodes = []
    for ep in episodes:
        eid = int(ep["episode_id"])
        start = int(ep["start_trace_seq"])
        end = int(ep["end_trace_seq"])
        require(0 <= start <= end < expected_count, f"Invalid episode bounds {eid}")
        parsed_episodes.append({
            "episode_id": eid,
            "attack_type": ep.get("attack_type", "unknown"),
            "start_trace_seq": start,
            "end_trace_seq": end,
        })

    attack_seqs = {
        seq for seq, row in truth_by_seq.items()
        if row["ground_truth"] == "attack"
    }

    return {
        "manifest": manifest,
        "frame_count": expected_count,
        "truth_by_seq": truth_by_seq,
        "episodes": parsed_episodes,
        "attack_seqs": attack_seqs,
    }


def evaluate_pair(
    trace_bundle,
    inj_path,
    mon_path,
    condition="run",
    deadlines_ms=DEFAULT_DEADLINES_MS,
    strict=True,
):
    N = trace_bundle["frame_count"]
    truth_by_seq = trace_bundle["truth_by_seq"]
    attack_seqs = trace_bundle["attack_seqs"]

    injector = read_csv(inj_path)
    monitor = read_csv(mon_path)

    if strict:
        require(len(injector) == N, f"Injector attempt count {len(injector)} != {N}")
    else:
        require(len(injector) <= N, f"Injector attempt count {len(injector)} > {N}")

    inj_by_seq = {}
    inj_lateness = {}
    enqueued_seqs = set()
    prev_offer = -1

    for idx, row in enumerate(injector):
        seq = int(row["trace_seq"])
        offer_seq = int(row["offer_seq"])
        scheduled = int(row["scheduled_ns"])
        offered = int(row["offer_ns"])
        late = int(row["lateness_ns"])
        inserted = int(row["enqueued"])

        require(seq not in inj_by_seq, f"Duplicate injector trace_seq {seq}")
        require(0 <= seq < N, f"Out-of-range injector trace_seq {seq}")
        require(offer_seq == idx, f"Non-contiguous offer_seq at row {idx}")
        require(
            scheduled == int(truth_by_seq[seq]["scheduled_ns"]),
            f"Scheduled time mismatch at trace_seq {seq}",
        )
        require(offered >= scheduled, f"Early offer at trace_seq {seq}")
        require(late == offered - scheduled, f"Lateness mismatch at trace_seq {seq}")
        require(offered >= prev_offer, f"Non-monotonic offer_ns at trace_seq {seq}")
        require(inserted in (0, 1), f"Invalid enqueued flag at trace_seq {seq}")

        prev_offer = offered
        inj_by_seq[seq] = row
        inj_lateness[seq] = late
        if inserted == 1:
            enqueued_seqs.add(seq)

    mon_by_seq = {}
    for row in monitor:
        seq = int(row["trace_seq"])
        require(seq not in mon_by_seq, f"Duplicate monitor trace_seq {seq}")
        require(seq in inj_by_seq, f"Monitor trace_seq {seq} missing from injector")
        require(seq in enqueued_seqs, f"Monitor trace_seq {seq} was not enqueued")
        mon_by_seq[seq] = row

    examined_seqs = set(mon_by_seq.keys())
    if strict:
        require(
            examined_seqs == enqueued_seqs,
            "Monitor sequences do not match successfully enqueued frames",
        )

    service_lat = {}
    e2e_lat = {}
    true_positives = 0
    missed_examined = 0
    false_positives = 0

    for seq, mrow in mon_by_seq.items():
        irow = inj_by_seq[seq]
        trow = truth_by_seq[seq]

        offer_seq = int(mrow["offer_seq"])
        offer_time = int(mrow["t_offer_ns"])
        examine_time = int(mrow["t_examine_ns"])
        latency = int(mrow["service_latency_ns"])
        can_id = int(mrow["can_id"], 16)
        alert = int(mrow["alert"])

        scheduled = int(irow["scheduled_ns"])
        inj_offer = int(irow["offer_ns"])

        require(offer_seq == int(irow["offer_seq"]), f"Offer sequence mismatch at {seq}")
        require(offer_time == inj_offer, f"Offer timestamp mismatch at {seq}")
        require(examine_time >= offer_time, f"Negative service latency at {seq}")
        require(latency == examine_time - offer_time, f"Service latency mismatch at {seq}")

        expected_id = int(trow["can_id"], 16)
        require(can_id == expected_id, f"CAN ID mismatch at {seq}")

        expected_alert = int(can_id not in ALLOWED_CAN_IDS)
        require(alert == expected_alert, f"Detection-rule mismatch at {seq}")

        service_lat[seq] = latency
        e2e_lat[seq] = examine_time - scheduled

        if trow["ground_truth"] == "attack":
            if alert == 1:
                true_positives += 1
            else:
                missed_examined += 1
        elif alert == 1:
            false_positives += 1

    attempted_seqs = set(inj_by_seq.keys())
    dropped_seqs = attempted_seqs - enqueued_seqs
    unattempted_seqs = set(range(N)) - attempted_seqs

    attempted = len(attempted_seqs)
    unattempted = len(unattempted_seqs)
    enqueued = len(enqueued_seqs)
    dropped = len(dropped_seqs)
    examined = len(examined_seqs)

    accounting_pass = (
        attempted == enqueued + dropped
        and enqueued == examined
        and attempted + unattempted == N
    )
    if strict:
        require(accounting_pass, "Accounting identity failed")

    # Deadline coverages: unattempted and dropped frames count as uncovered (denominator = N).
    deadline_coverage = {}
    for ms in deadlines_ms:
        d_ns = ms * 1_000_000
        inj_cov = sum(1 for s in range(N) if inj_lateness.get(s, math.inf) <= d_ns) / N
        svc_cov = sum(1 for s in range(N) if service_lat.get(s, math.inf) <= d_ns) / N
        e2e_cov = sum(1 for s in range(N) if e2e_lat.get(s, math.inf) <= d_ns) / N
        deadline_coverage[f"{ms}ms"] = {
            "deadline_ns": d_ns,
            "injector_timely": inj_cov,
            "service": svc_cov,
            "end_to_end": e2e_cov,
        }

    period_ns = int(trace_bundle["manifest"]["period_ns"])
    injector_timely_period = (
        sum(1 for s in range(N) if inj_lateness.get(s, math.inf) <= period_ns) / N
    )

    attack_dropped = len((attack_seqs & attempted_seqs) - enqueued_seqs)
    attack_unattempted = len(attack_seqs - attempted_seqs)
    attack_missed = len(attack_seqs) - true_positives

    episode_results = []
    for ep in trace_bundle["episodes"]:
        start = ep["start_trace_seq"]
        end = ep["end_trace_seq"]
        seqs = set(range(start, end + 1))
        total = len(seqs)

        ep_attempted = seqs & attempted_seqs
        ep_unattempted = seqs - attempted_seqs
        ep_enqueued = seqs & enqueued_seqs
        ep_dropped = ep_attempted - enqueued_seqs
        ep_examined = seqs & examined_seqs
        ep_alerts = sum(1 for s in ep_examined if int(mon_by_seq[s]["alert"]) == 1)

        ep_deadlines = {}
        for ms in deadlines_ms:
            d_ns = ms * 1_000_000
            ep_deadlines[f"{ms}ms"] = {
                "injector_timely": sum(
                    1 for s in seqs if inj_lateness.get(s, math.inf) <= d_ns
                ) / total,
                "service": sum(
                    1 for s in seqs if service_lat.get(s, math.inf) <= d_ns
                ) / total,
                "end_to_end": sum(
                    1 for s in seqs if e2e_lat.get(s, math.inf) <= d_ns
                ) / total,
            }

        episode_results.append({
            "episode_id": ep["episode_id"],
            "attack_type": ep["attack_type"],
            "start_trace_seq": start,
            "end_trace_seq": end,
            "evidence_frames": total,
            "attempted_frames": len(ep_attempted),
            "unattempted_frames": len(ep_unattempted),
            "enqueued_frames": len(ep_enqueued),
            "dropped_frames": len(ep_dropped),
            "examined_frames": len(ep_examined),
            "frac_cov": len(ep_examined) / total,
            "any_cov": bool(ep_examined),
            "all_cov": len(ep_examined) == total,
            "detected": ep_alerts > 0,
            "alerted_frames": ep_alerts,
            "deadline_coverage": ep_deadlines,
        })

    return {
        "condition": condition,
        "injector_log": str(inj_path),
        "monitor_log": str(mon_path),
        "trace_frames": N,
        "injector_attempted": attempted,
        "injector_unattempted": unattempted,
        "injector_enqueued": enqueued,
        "injector_dropped": dropped,
        "monitor_examined": examined,
        "uncovered_frames": N - examined,
        "drop_fraction": dropped / N,
        "uncovered_fraction": (N - examined) / N,
        "observed_examined_fraction": examined / N,
        "injector_timely_period_ns": period_ns,
        "injector_timely_period_coverage": injector_timely_period,
        "attack_frames": len(attack_seqs),
        "attack_true_positives": true_positives,
        "attack_missed": attack_missed,
        "attack_dropped": attack_dropped,
        "attack_unattempted": attack_unattempted,
        "attack_missed_examined": missed_examined,
        "benign_false_positives": false_positives,
        "dropped_sequence_range": (
            [min(dropped_seqs), max(dropped_seqs)] if dropped_seqs else None
        ),
        "dropped_attack_sequences": sorted(dropped_seqs & attack_seqs),
        "injector_lateness_ns": summarize_distribution(list(inj_lateness.values())),
        "service_latency_ns": summarize_distribution(list(service_lat.values())),
        "end_to_end_latency_ns": summarize_distribution(list(e2e_lat.values())),
        "deadline_coverage": deadline_coverage,
        "episodes": episode_results,
        "accounting_pass": accounting_pass,
    }

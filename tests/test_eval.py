#!/usr/bin/env python3
"""Unit tests for sentinel_eval coverage, accounting, and validation rules."""

import csv
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host/tools"))
from sentinel_eval import ValidationError, evaluate_pair, load_trace_bundle


def write_synthetic_bundle(base: Path, count=10):
    tdir = base / "traces"
    tdir.mkdir(parents=True, exist_ok=True)
    manifest = {"frame_count": count, "period_ns": 1_000_000}
    (tdir / "manifest.json").write_text(json.dumps(manifest))

    with (tdir / "truth.csv").open("w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["trace_seq", "scheduled_ns", "can_id", "ground_truth", "episode_id"])
        for seq in range(count):
            is_atk = 5 <= seq <= 7
            w.writerow([
                seq,
                seq * 1_000_000,
                "0x7F0" if is_atk else "0x100",
                "attack" if is_atk else "benign",
                1 if is_atk else "",
            ])

    with (tdir / "episodes.csv").open("w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["episode_id", "attack_type", "start_trace_seq", "end_trace_seq"])
        w.writerow([1, "unexpected_can_id", 5, 7])

    return load_trace_bundle(tdir)


class SentinelEvalTests(unittest.TestCase):
    def test_dropped_and_unattempted_count_as_uncovered(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            bundle = write_synthetic_bundle(base, count=10)

            inj_path = base / "inj.csv"
            mon_path = base / "mon.csv"

            # Attempt 0..7 (8 and 9 unattempted, including episode frame 7!).
            # Drop frame 6 (episode frame) and frame 2.
            # Make frame 1 have injector lateness 1_500_000 ns (> 1ms deadline).
            with inj_path.open("w", newline="") as fi, mon_path.open("w", newline="") as fm:
                wi = csv.writer(fi)
                wm = csv.writer(fm)
                wi.writerow(["trace_seq", "offer_seq", "scheduled_ns", "offer_ns", "lateness_ns", "enqueued"])
                wm.writerow(["trace_seq", "offer_seq", "t_offer_ns", "t_examine_ns", "service_latency_ns", "can_id", "alert"])

                # Attempt 0..6 (7, 8, 9 unattempted, including episode frame 7!).
                # Drop frame 6 (episode frame) and frame 2.
                for seq in range(7):
                    sched = seq * 1_000_000
                    # seq 1 is 1.2ms late (offer=2.2ms), seq 2 is 0.3ms late (offer=2.3ms >= 2.2ms).
                    if seq == 1:
                        late = 1_200_000
                    elif seq == 2:
                        late = 300_000
                    else:
                        late = 200_000
                    offer = sched + late
                    enq = 0 if seq in (2, 6) else 1
                    wi.writerow([seq, seq, sched, offer, late, enq])
                    if enq:
                        svc = 400_000
                        exam = offer + svc
                        cid = "0x7F0" if 5 <= seq <= 7 else "0x100"
                        alert = 1 if cid == "0x7F0" else 0
                        wm.writerow([seq, seq, offer, exam, svc, cid, alert])

            res = evaluate_pair(bundle, inj_path, mon_path, strict=False)
            self.assertEqual(res["trace_frames"], 10)
            self.assertEqual(res["injector_attempted"], 7)
            self.assertEqual(res["injector_unattempted"], 3)
            self.assertEqual(res["injector_enqueued"], 5)
            self.assertEqual(res["injector_dropped"], 2)
            self.assertEqual(res["monitor_examined"], 5)
            self.assertEqual(res["uncovered_frames"], 5)

            # 1ms deadline:
            # injector_timely: seq 0,2,3,4,5,6 (6/10 = 0.6; seq 1 is 1.2ms late; 7,8,9 unattempted)
            self.assertAlmostEqual(res["deadline_coverage"]["1ms"]["injector_timely"], 0.6)
            # service: examined={0,1,3,4,5} -> 5 examined, all svc=0.4ms <= 1ms -> 5/10 = 0.5
            self.assertAlmostEqual(res["deadline_coverage"]["1ms"]["service"], 0.5)
            # e2e: seq 1 has e2e=1.6ms > 1ms -> 4/10 = 0.4
            self.assertAlmostEqual(res["deadline_coverage"]["1ms"]["end_to_end"], 0.4)

            # Episode {5,6,7}: 5 examined, 6 dropped, 7 unattempted -> 1/3 examined
            ep = res["episodes"][0]
            self.assertEqual(ep["evidence_frames"], 3)
            self.assertEqual(ep["attempted_frames"], 2)
            self.assertEqual(ep["unattempted_frames"], 1)
            self.assertEqual(ep["dropped_frames"], 1)
            self.assertEqual(ep["examined_frames"], 1)
            self.assertAlmostEqual(ep["frac_cov"], 1 / 3)
            self.assertTrue(ep["any_cov"])
            self.assertFalse(ep["all_cov"])
            self.assertTrue(ep["detected"])
            self.assertEqual(res["attack_true_positives"], 1)
            self.assertEqual(res["attack_missed"], 2)
            self.assertEqual(res["attack_dropped"], 1)
            self.assertEqual(res["attack_unattempted"], 1)

            with self.assertRaises(ValidationError):
                evaluate_pair(bundle, inj_path, mon_path, strict=True)

    def test_rejects_alert_rule_mismatch(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            bundle = write_synthetic_bundle(base, count=10)
            inj_path = base / "inj.csv"
            mon_path = base / "mon.csv"
            with inj_path.open("w", newline="") as fi, mon_path.open("w", newline="") as fm:
                wi = csv.writer(fi)
                wm = csv.writer(fm)
                wi.writerow(["trace_seq", "offer_seq", "scheduled_ns", "offer_ns", "lateness_ns", "enqueued"])
                wm.writerow(["trace_seq", "offer_seq", "t_offer_ns", "t_examine_ns", "service_latency_ns", "can_id", "alert"])
                for seq in range(10):
                    sched = seq * 1_000_000
                    offer = sched + 100_000
                    wi.writerow([seq, seq, sched, offer, 100_000, 1])
                    cid = "0x7F0" if 5 <= seq <= 7 else "0x100"
                    wm.writerow([seq, seq, offer, offer + 100_000, 100_000, cid, 0])
            with self.assertRaises(ValidationError):
                evaluate_pair(bundle, inj_path, mon_path, strict=True)


if __name__ == "__main__":
    unittest.main()

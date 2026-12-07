# QNX Sentinel — Hackathon Demo Script (< 3 Minutes)

**Target duration:** ~2 minutes 40 seconds
**Setup before recording:**
- Terminal 1 (Host): `/home/gokul/qnx-sentinel` with `source ~/qnx800/qnxsdp-env.sh` (QNX SDP 8.0.6 toolchain)
- QNX 8.0.0 x86-64 QEMU guest running and reachable at `192.168.122.200`

---

### [0:00 – 0:30] Problem & Scope (30 s)
**Narration:**
> "CAN intrusion detection systems are usually evaluated on offline accuracy—assuming every frame arrives and gets checked. In real-time embedded systems, CPU stalls or logging load can overflow receive buffers and silently drop attack evidence.
>
> QNX Sentinel is a software-in-the-loop testbed built with QNX SDP 8.0.6 and running on QNX 8.0.0 in QEMU that measures **how much scheduled CAN traffic and attack traffic a monitor actually examines within deadline** under controlled overload. Note that this is a synthetic shared-memory testbed on QNX QEMU—we make no physical CAN or real-vehicle claims."

---

### [0:30 – 1:05] Architecture & Race-Free QNX Build (35 s)
**Action (show `Makefile` build + `protocol_layout` on QNX):**
```bash
make clean && make
ssh -i ~/.ssh/qnx_sentinel_ed25519 root@192.168.122.200 /data/protocol_layout
```
**Narration:**
> "Our `sentinel_node` binary compiles cleanly with QNX `qcc` under `-Wall -Wextra -Werror -Wpedantic`.
> The injector and monitor communicate across a lock-free C11 SPSC shared-memory ring (`/sentinel_rx`, 4096 x 32-byte slots) gated by a POSIX named semaphore (`/sentinel_rx_ready`) and `sem_timedwait_monotonic` so the monitor never reads uninitialized atomics. A bounded `CLOCK_MONOTONIC` watchdog and `/proc`-verified `recover` command prevent hangs or blind unlinks on failure."

---

### [1:05 – 1:45] Live Baseline vs Controlled Stall Demo on QNX (40 s)
**Action (run 1-repetition baseline + 4.5 s stall live on QNX guest into `build/demo_run`):**
```bash
bash host/tools/run_repetitions.sh --reps 1 --start 88 --out-dir build/demo_run
```
*(While the 6-second baseline and 6-second stall runs execute on the QNX guest, narrate):*
**Narration:**
> "Each run replays 6,000 synthetic CAN frames at 1 ms spacing—12 seconds of trace total across baseline and stall—including three 50-frame attack bursts (`0x7F0`).
> In the baseline run, the monitor keeps up: 6,000 enqueued, zero drops, 150/150 true positives.
> In the stall run, the monitor stalls for 4.5 seconds starting at 0.5 seconds. Because the 4096-slot ring fills up, the injector drops ~400 frames—including all 50 frames of Attack Episode 3."

---

### [1:45 – 2:25] Campaign Results & Coverage Definitions (40 s)
**Action (show preserved 5+5 ABI v2 campaign summary):**
```bash
python3 host/tools/evaluate_campaign.py --results-dir host/results_v2 --out-json build/demo_summary.json --out-runs-csv build/demo_runs.csv --out-episodes-csv build/demo_eps.csv
```
**Narration:**
> "Across five ABI v2 baseline runs and five stall runs, every run passes producer-consumer accounting (`attempted == enqueued + dropped` and `enqueued == consumed`).
> Crucially, we separate service latency from end-to-end latency and count dropped frames as uncovered. Under the 4.5-second stall, median 10 ms service and end-to-end coverage drop from 100% down to ~24%, and Attack Episode 3 suffers 0% coverage and 0/5 detections—proving how buffer exhaustion creates deterministic blind spots even with a simple 100%-accurate rule."

---

### [2:25 – 2:40] Close (15 s)
**Narration:**
> "All trace generators, C11/QNX source, protocol/evaluator unit tests, and 5+5 campaign summaries are reproducible in the repository. Thank you."

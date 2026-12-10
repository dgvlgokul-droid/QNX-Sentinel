# QNX Sentinel — Hackathon Demo Script (< 3 Minutes)

**Target duration:** ~2 minutes 40 seconds
**Setup before recording:**
- Terminal 1 (Host): `/home/gokul/qnx-sentinel` with `source ~/qnx800/qnxsdp-env.sh` (QNX SDP 8.0.6 toolchain)
- QNX 8.0.0 x86-64 QEMU guest running (`virbr0` DHCP; discover its current IP after any VM/host restart and export `GUEST_TARGET`):
  ```bash
  GUEST_TARGET="root@$(cd ~/qnx-vms/qnx-sentinel-x86_64 && mkqnximage --getip)"
  ```

---

### [0:00 – 0:30] Problem & Scope (30 s)
**Narration:**
> "CAN intrusion detection systems are usually evaluated on offline accuracy—assuming every frame arrives and gets checked. In real-time embedded systems, CPU stalls or logging load can overflow receive buffers and silently drop attack evidence.
>
> QNX Sentinel is a software-in-the-loop testbed built with QNX SDP 8.0.6 and running on QNX 8.0.0 in QEMU under WSL2/KVM that measures **how much scheduled CAN traffic and attack traffic a monitor examines within deadline** during baseline operation versus a controlled 4.5-second monitor stall and resulting ring-buffer pressure. Dedicated alert storms and runtime logging-load experiments are future work, and we make no physical CAN, real-vehicle, or bare-metal hard real-time claims."

---

### [0:30 – 1:05] Architecture & Semaphore-Gated QNX Build (35 s)
**Action (show `Makefile` build + `protocol_layout` on QNX):**
```bash
make clean && make
ssh -i ~/.ssh/qnx_sentinel_ed25519 "${GUEST_TARGET}" /data/protocol_layout
```
**Narration:**
> "Our `sentinel_node` binary compiles cleanly with QNX `qcc` under `-Wall -Wextra -Werror -Wpedantic`.
> The injector and monitor communicate across a lock-free C11 SPSC shared-memory ring (`/sentinel_rx`, 4096 x 32-byte slots) gated by a POSIX named semaphore (`/sentinel_rx_ready`) and `sem_timedwait_monotonic`, so the monitor maps the ring only after the injector has initialized and published it. We also built a bounded `CLOCK_MONOTONIC` watchdog and a `/proc`-checked `recover` command, and exercised nine failure scenarios on QNX — killing the injector mid-run, aborting the monitor, startup timeouts — each behaving as designed."

---

### [1:05 – 1:45] Live Single-Run Demo (`base_88` / `stall_88`) on QNX (40 s)
**Action (run a single-repetition baseline + 4.5 s stall demonstration into `build/demo_run`, passing `SENTINEL_TARGET` for the current DHCP IP):**
```bash
SENTINEL_TARGET="${GUEST_TARGET}" bash host/tools/run_repetitions.sh --reps 1 --start 88 --out-dir build/demo_run
```
*(While the 6-second baseline and 6-second stall runs execute on the QNX guest, narrate):*
**Narration:**
> "This live single-run demo (`base_88` and `stall_88`) replays 6,000 synthetic CAN frames at 1 ms spacing—12 seconds of trace total—including three 50-frame attack bursts (`0x7F0`).
> In the baseline run, the monitor keeps up: 6,000 enqueued, zero drops, 150/150 true positives.
> In the stall run, we deliberately pause the monitor process for 4.5 seconds starting at 0.5 seconds — a controlled interruption, not CPU overload. Because the 4096-slot ring fills up, the injector drops ~407 frames—including all 50 frames of Attack Episode 3—while Episodes 1 and 2 are examined only after the stall ends."

---

### [1:45 – 2:25] Main Research Evidence: Five-Run Campaign Results (40 s)
**Action (show the authoritative five-run ABI v2 campaign summary in `host/results_v2/`):**
```bash
python3 host/tools/evaluate_campaign.py --results-dir host/results_v2 --out-json build/demo_summary.json --out-runs-csv build/demo_runs.csv --out-episodes-csv build/demo_eps.csv
```
**Narration:**
> "Timing at the 1–2 ms scale varies from run to run — timer and scheduling effects whose cause we have not isolated — so our main research evidence comes from the preserved five-run ABI v2 campaign (`base_10`–`base_14` and `stall_10`–`stall_14`), where every run passes producer-consumer accounting (`attempted == enqueued + dropped` and `enqueued == consumed`).
> Crucially, we separate service latency from end-to-end latency and count dropped frames as uncovered. Under the 4.5-second stall, median 10 ms service and end-to-end coverage drop from 100% down to ~24%; Episodes 1 and 2 are eventually detected post-stall but with 0% timely coverage within 1–10 ms, and Attack Episode 3 suffers 0% examined coverage and 0/5 detections. That matches the ring arithmetic: at 1,000 frames per second a 4,096-slot ring fills about 4.1 seconds into the pause, just before Episode 3 arrives — eventual detection is not timely detection."

---

### [2:25 – 2:40] Close (15 s)
**Narration:**
> "All trace generators, C11/QNX source, protocol/evaluator unit tests, and 5+5 campaign summaries are in the repository. Thank you."

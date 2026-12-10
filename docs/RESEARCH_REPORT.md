# QNX Sentinel — Methodology & Experimental Results Report

## 1. Research Question & Scope

**Research question:** How much scheduled CAN traffic and attack traffic does a monitor examine within a specified deadline during baseline operation versus a controlled monitor stall and resulting ring-buffer pressure? Dedicated **alert storms** and **runtime logging-load** experiments remain **future work**.

**Experimental scope and limitations:**
All experiments are compiled with the **QNX SDP 8.0.6** toolchain (`qcc`) and execute as a **software-in-the-loop (SIL) simulation** on a **QNX 8.0.0 x86-64 guest inside QEMU (`--enable-kvm`, `--cpu host`, 2 vCPUs, 1 GB RAM)** on Ubuntu 24.04 (WSL2).
- Traffic is replayed from a synthetic binary trace (`SNTTRC1`) over POSIX shared memory rather than physical CAN hardware. No physical CAN bus arbitration losses, hardware interrupt jitter, or real-vehicle timings are claimed.
- **Virtualization & measured timing variability:** Because the QNX guest runs inside QEMU/KVM on Ubuntu 24.04 under WSL2, measured `1–2 ms` latencies and deadline compliance exhibit run-to-run variation (for instance, ABI v2 baseline `1 ms` service coverage ranged from `82.37%` to `90.03%`, and single-run `base_88` measured `80.03%`; `pidin info` also reported `3109 MHz` during the Dec 7 campaign and `3377 MHz` after the Dec 8 host restart). Possible contributors include QNX timer resolution (QNX 8.0 aligns system-timer expiry to a system tick, 1 ms by default, and the monitor polls with 200 µs idle sleeps) and host scheduling in the WSL2/QEMU environment. No single cause was isolated experimentally, and the guest's tick setting was not recorded during the campaigns. This project does **not** claim bare-metal hard real-time performance.
- **Detector scope:** The monitor uses a four-ID allowlist (`0x100`–`0x103`) to produce known attack evidence for coverage measurement. Detecting the synthetic `0x7F0` frames is true by construction, so the true-positive and false-positive counts are not a measure of intrusion-detection accuracy.
- **Runtime-validation status:** The watchdog, the failure-injection options (`--fail-before-pub`, `--fail-after-pub`, `--abort-after`, `--init-delay-ns`) and the `recover` command were each exercised once on the QNX guest on 7 Dec 2026 (17:12–17:14 UTC) with the final binary, in nine scenarios that all behaved as designed: startup in either order, a delayed injector, initialization and handshake timeouts, injector failure before and after publication, monitor abort, an injector killed mid-run (watchdog), and `recover` refusing while the monitor was alive. Commands and complete output are in [FAILURE_PATH_TESTS.md](FAILURE_PATH_TESTS.md). These are single functional runs, not a stress test.
- **Evaluated factors vs future work:** The current experimental campaigns evaluate **baseline operation** and a **controlled 4.5-second monitor stall**. High-rate **alert storms** and **runtime logging-load variations** (such as synchronous per-frame disk/console I/O rather than the current in-memory buffering written at `monitor_end`) remain **future work**.
- **Evidence hierarchy:** The five-run ABI v2 campaign (`base_10..14`, `stall_10..14` in `host/results_v2/`) is the primary research evidence. Single-run outputs such as `base_88`/`stall_88` (`build/demo_run/`) and the initial single-run ABI v1 files (`host/results/comparison.json`, `host/results/episode_results.csv`, `host/results/legacy_abi_v1_run_summary.json`) are demonstration or legacy artifacts and do not replace the five-run campaign.

---

## 2. Methodology

### 2.1 Synthetic Workload (`trace.bin`, seed 42)
- **Frames (`N`):** `6,000` frames at `1,000 µs` (`1 ms`) scheduled period (`6.0 s` duration, nominal `500 kbps` metadata).
- **Benign traffic:** `5,850` frames cycling through `0x100`, `0x101`, `0x102`, `0x103` (8-byte random payloads).
- **Attack traffic:** `150` frames (`0x7F0`, unexpected CAN ID) across 3 episodes of `50` contiguous frames each:
  - Episode 1: `trace_seq` `1200..1249` (`1.200 s – 1.249 s`)
  - Episode 2: `trace_seq` `3000..3049` (`3.000 s – 3.049 s`)
  - Episode 3: `trace_seq` `4800..4849` (`4.800 s – 4.849 s`)

### 2.2 Experimental Conditions
1. **Baseline (`base_10..14`, `n=5`, ABI v2):** Monitor polls the 4,096-slot SPSC ring without artificial overload (in-memory log rows are written to disk after the trace completes).
2. **Controlled Stall (`stall_10..14`, `n=5`, ABI v2):** Monitor injects a `4.5 s` (`4,500,000,000 ns`) `nanosleep` stall starting at `0.5 s` (`500,000,000 ns`) after `run_start_mono_ns`. Because the ring holds `4,096` frames and frames arrive every `1 ms`, the ring saturates after ~4.1 s of the stall (`0.5 s + 4.1 s = 4.6 s`), dropping incoming frames until the monitor resumes draining at `~5.0 s`. These parameters were held constant in every retained stall run. The predicted fill point (`4.596 s`) matches the first observed drop (`4.595–4.597 s` across `stall_10..14`), which places Episode 3 inside the loss window. The stall is a sleep: it models temporary unavailability of the consumer, not CPU overload or resource contention.
3. **Scope note on future overload factors:** Alert storms (continuous or high-rate attack bursts) and runtime disk/logging contention are not isolated in these two conditions and remain future work.

### 2.3 Coverage & Accounting Definitions
- **Accounting identities:** `attempted == enqueued + dropped`, `enqueued == examined`, `attempted + unattempted == N`.
- **Uncovered frames:** Both dropped and unattempted frames count as uncovered (all coverage denominators are `N = 6,000` globally, or `50` per episode).
- **Injector timely-attempt coverage at `D`:** fraction of `N` offered with `0 <= offer_ns - scheduled_ns <= D`.
- **Service coverage at `D`:** fraction of `N` examined with `0 <= t_examine_ns - t_offer_ns <= D`.
- **End-to-end coverage at `D`:** fraction of `N` examined with `0 <= t_examine_ns - scheduled_ns <= D`.
- **Latency distributions** (`injector_lateness_ns`, `service_latency_ns`, `end_to_end_latency_ns`) are kept separate and conditioned on observed frames.
- **Eventual episode coverage vs deadline coverage:** Episode `frac_cov` (`examined / 50`), `any_cov`, `all_cov`, and `detected` measure *eventual* examination and alerting before the run ends—regardless of how long a frame waited in the ring buffer. By contrast, episode *deadline coverage* checks whether those episode frames were examined within a strict time budget (`D = 1, 2, 5, 10 ms`) after offer (`service`) or scheduled arrival (`end_to_end`). A frame buffered across a multi-second stall and examined post-stall contributes to eventual `frac_cov` and `detected`, yet scores `0.00%` for `1–10 ms` deadline coverage.

---

## 3. Provenance (ABI v2 Campaign)

Full machine-readable provenance is recorded in [../host/results_v2/provenance.json](../host/results_v2/provenance.json) and [../host/results_v2/run_exit_codes.csv](../host/results_v2/run_exit_codes.csv).

- **Toolchain:** `QNX SDP 8.0.6` (`qcc -Vgcc_ntox86_64`)
- **QNX Guest:** `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` (`2` AMD x86-64 vCPUs @ `3109 MHz`, `1023 MB` RAM)
- **QEMU CLI:** `qemu-system-x86_64 -smp 2 --enable-kvm --cpu host -m 1G` (`virtio-net-pci`, `virtio-rng-pci`)
- **ABI / Layout:** `SENTINEL_ABI_VERSION = 2`, 104-byte header, 32-byte frame, 4,096-slot ring
- **Execution:** The ten runs were executed on 7 Dec 2026 (17:22–17:23 UTC) by one inline shell loop issued from the AI-assisted development session, not by `host/tools/run_repetitions.sh`. For each run the loop opened one SSH session, started the monitor, waited 0.1 s, started the injector, and wrote both exit codes to `run_exit_codes.csv`. Immediately beforehand, the guest's `/data/sentinel_node` had the same `cksum` as `build/sentinel_node`. `run_repetitions.sh` was used afterwards for the `base_88`/`stall_88` demonstration. Two earlier `--start 99` test runs of that script were deleted and are not part of any dataset.
- **Build reproducibility:** Clean rebuilds (`make clean && make`) from this source produced the identical `build/sentinel_node` hash below.
- **SHA-256 Hashes:**
  - `qnx/common/sentinel_protocol.h`: `6504627120c8462dc4cff390b0b3c5686ec270bc3c3740ba7b953bb3d19a5eef`
  - `qnx/common/sentinel_trace.h`: `e99b78e8eed59e336505dbb7d7b43c6c9b8eb7367fffbb046b13dbb084dbd225`
  - `qnx/common/sentinel_node.c`: `35aee46b379b77c14a1f5566324bb99f503f1e8afb1a1ce108f953873df99d55`
  - `build/sentinel_node`: `c07e54c9f830f138acc0d66e03a98ae1f66833ff9f6059caded2b9b873e3f10f`
  - `host/traces/trace.bin`: `44dd88ee8eb95ffafac651d7a5d02ec1f5680ab5b340630a95897ad9216d20a3`

---

## 4. ABI v2 Experimental Results (`base_10..14` & `stall_10..14`)

The five-run ABI v2 campaign (`host/results_v2/`) constitutes the main research evidence (distinct from single-run `base_88`/`stall_88` demonstration outputs in `build/demo_run/`). All 10 runs exited with `inj_rc = 0` and `mon_rc = 0`, and passed the evaluator's accounting checks (`accounting_all_pass = True`). An independent re-parse of the raw logs also confirmed FIFO order, monotonic timestamps, agreement with the injector and monitor counters, and a reconstructed ring occupancy that never exceeds 4,096.

### 4.1 Per-Run Summary (ABI v2)

| Run ID | Condition | Attempted | Enqueued | Dropped | Examined | TP | Missed | FP | 1 ms Inj | 1 ms Svc | 1 ms E2E | Ep 1 / 2 / 3 `frac_cov` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `base_10` | baseline | 6000 | 6000 | 0 | 6000 | 150 | 0 | 0 | 96.02% | 89.38% | 67.65% | 1.00 / 1.00 / 1.00 |
| `base_11` | baseline | 6000 | 6000 | 0 | 6000 | 150 | 0 | 0 | 97.38% | 85.78% | 57.43% | 1.00 / 1.00 / 1.00 |
| `base_12` | baseline | 6000 | 6000 | 0 | 6000 | 150 | 0 | 0 | 95.98% | 90.03% | 70.62% | 1.00 / 1.00 / 1.00 |
| `base_13` | baseline | 6000 | 6000 | 0 | 6000 | 150 | 0 | 0 | 98.50% | 85.65% | 54.23% | 1.00 / 1.00 / 1.00 |
| `base_14` | baseline | 6000 | 6000 | 0 | 6000 | 150 | 0 | 0 | 99.67% | 82.37% | 48.37% | 1.00 / 1.00 / 1.00 |
| `stall_10` | stall | 6000 | 5592 | 408 | 5592 | 100 | 50 | 0 | 98.02% | 20.23% | 12.82% | 1.00 / 1.00 / 0.00 |
| `stall_11` | stall | 6000 | 5586 | 414 | 5586 | 100 | 50 | 0 | 99.50% | 19.83% | 11.72% | 1.00 / 1.00 / 0.00 |
| `stall_12` | stall | 6000 | 5593 | 407 | 5593 | 100 | 50 | 0 | 97.25% | 21.55% | 15.80% | 1.00 / 1.00 / 0.00 |
| `stall_13` | stall | 6000 | 5593 | 407 | 5593 | 100 | 50 | 0 | 99.45% | 19.83% | 11.85% | 1.00 / 1.00 / 0.00 |
| `stall_14` | stall | 6000 | 5594 | 406 | 5594 | 100 | 50 | 0 | 98.82% | 20.53% | 12.48% | 1.00 / 1.00 / 0.00 |

### 4.2 Comparison: ABI v1 (`base_01..05`, `stall_01..05`) vs ABI v2 (`base_10..14`, `stall_10..14`)

Source data: [../host/results_v2/comparison_v1_vs_v2.json](../host/results_v2/comparison_v1_vs_v2.json)

**ABI v1 composition and comparability.** `base_01`/`stall_01` are copies of the earlier initial single runs (`inj_log`/`mon_log` and `inj_stall`/`mon_stall`), not separate campaign runs. Only runs `02–05` were executed by the v1 campaign script, and it was not recorded whether the initial runs used the same binary. The v1 script also started the injector before the monitor, in separate SSH sessions, whereas the v2 campaign starts the monitor first. The comparison below is therefore descriptive: differences in the `1 ms` metrics cannot be attributed to the ABI change alone. Excluding the copied run, the v1 medians are: stall drops `407` (`406..408`); baseline `1 ms` service and end-to-end coverage `81.58%` / `50.26%`.

| Metric (Median; v1 = 4 campaign runs + 1 earlier run, v2 = 5 runs) | ABI v1 Baseline | ABI v2 Baseline | ABI v1 Stall | ABI v2 Stall |
|---|---:|---:|---:|---:|
| Dropped frames (`min..max`) | 0 (`0..0`) | 0 (`0..0`) | 407 (`406..413`) | 407 (`406..414`) |
| Drop fraction | 0.00% | 0.00% | 6.78% | 6.78% |
| Attack TP / Missed / FP | 150 / 0 / 0 | 150 / 0 / 0 | 100 / 50 / 0 | 100 / 50 / 0 |
| Injector timely @ `1 ms` | 99.80% | 97.38% | 99.57% | 98.82% |
| Service coverage @ `1 ms` | 81.63% | 85.78% | 19.47% | 20.23% |
| End-to-end coverage @ `1 ms` | 49.93% | 57.43% | 12.53% | 12.48% |
| Service coverage @ `2 ms` | 100.00% | 99.95% | 23.90% | 23.88% |
| End-to-end coverage @ `2 ms` | 99.87% | 98.45% | 23.72% | 23.72% |
| Service & E2E coverage @ `5 ms` | 100.00% | 100.00% | 23.98% / 23.97% | 23.98% / 23.97% |
| Service & E2E coverage @ `10 ms` | 100.00% | 100.00% | 24.05% / 24.05% | 24.05% / 24.05% |
| Episode 1 & 2 `detected` | 5/5 & 5/5 | 5/5 & 5/5 | 5/5 & 5/5 | 5/5 & 5/5 |
| Episode 3 `frac_cov` / `detected` | 100.00% / 5/5 | 100.00% / 5/5 | 0.00% / 0/5 | 0.00% / 0/5 |

### 4.3 Episode-Level Deadline Analysis (ABI v2 Stall Campaign, `stall_10..14`)

Examining per-episode deadline metrics in [../host/results_v2/campaign_summary.json](../host/results_v2/campaign_summary.json) reveals the distinction between eventual detection and timely detection across all five stall runs:

| Episode (`trace_seq`) | Eventual `frac_cov` | Dropped Frames | `detected` (`n=5`) | `1–10 ms` Service Coverage | `1–10 ms` End-to-End Coverage | Behavior Under `4.5 s` Stall (`0.5–5.0 s`) |
|---|---:|---:|---:|---:|---:|---|
| Episode 1 (`1200..1249`) | 100.00% (`50/50`) | `0` | `5/5` (`50` alerts/run) | **0.00%** | **0.00%** | Arrived during stall (`1.20–1.25 s`), buffered in ring, examined only after monitor resumed at `~5.0 s`. |
| Episode 2 (`3000..3049`) | 100.00% (`50/50`) | `0` | `5/5` (`50` alerts/run) | **0.00%** | **0.00%** | Arrived during stall (`3.00–3.05 s`), buffered in ring, examined only after monitor resumed at `~5.0 s`. |
| Episode 3 (`4800..4849`) | **0.00%** (`0/50`) | `50` | `0/5` (`0` alerts/run) | **0.00%** | **0.00%** | Arrived after the 4,096-slot ring saturated (`4.80–4.85 s`); all 50 frames were dropped by the injector. |

*(For comparison, in the baseline runs `base_10..14`, Episodes 1–3 achieved `100.00%` eventual coverage, `5/5` detection, `78%–94%` per-episode service coverage at `1 ms`, and `100.00%` service and end-to-end coverage at `2 ms`, `5 ms`, and `10 ms`.)*

**Key findings:**
1. **Deadline collapse exceeds drop rate:** While only `6.78%` (`407/6000`) of frames are dropped during the `4.5 s` stall, `75.95%` of scheduled frames miss the `10 ms` service and end-to-end deadlines (`24.05%` coverage) because frames queued inside the 4,096-slot ring wait up to ~4.5 s before examination.
2. **Delayed vs lost attack evidence:** Eventual `frac_cov` alone overstates real-time protection under stall—Episodes 1 and 2 are eventually detected (`100%` examined post-stall) with `0.00%` timely deadline coverage (`1–10 ms`), whereas Episode 3 (`4800..4849`) occurs while the ring is full and is completely lost (`0.00%` `frac_cov`, `any_cov = False`, `all_cov = False`, `0/5` detection).
3. **ABI v1 vs ABI v2 consistency:** ABI v2 shows the same software-in-the-loop ring-saturation behavior as ABI v1. Both have `407` median drops: ABI v1 `[406..413]`, or `[406..408]` excluding the copied run; ABI v2 `[406..414]`. Both have `100` TP, `50` missed and `24.05%` coverage at 10 ms. ABI v2 replaces the polling-based startup with a semaphore-gated handshake and adds a bounded watchdog and a `recover` command. Their failure paths were each exercised once on QNX with the final binary ([FAILURE_PATH_TESTS.md](FAILURE_PATH_TESTS.md)). No ABI v1 startup race was recorded, so the comparison does not show that ABI v2 fixed an observed fault.

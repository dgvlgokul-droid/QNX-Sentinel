# QNX Sentinel — Methodology & Experimental Results Report

## 1. Research Question & Scope

**Research question:** How much scheduled CAN traffic and attack traffic does a monitor actually examine within a specified deadline when the monitor experiences stalls, buffer pressure, alert storms, and logging load?

**Experimental scope and limitations:**
All experiments are compiled with the **QNX SDP 8.0.6** toolchain (`qcc`) and execute as a **software-in-the-loop (SIL) simulation** on a **QNX 8.0.0 x86-64 guest inside QEMU (`--enable-kvm`, 2 vCPUs, 1 GB RAM)** on Ubuntu 24.04 (WSL2). Traffic is replayed from a synthetic binary trace (`SNTTRC1`) over POSIX shared memory rather than physical CAN hardware. No physical CAN bus arbitration losses, hardware interrupt jitter, or real-vehicle timings are claimed.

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
1. **Baseline (`base_10..14`, `n=5`, ABI v2):** Monitor polls the 4,096-slot SPSC ring without artificial overload.
2. **Controlled Stall (`stall_10..14`, `n=5`, ABI v2):** Monitor injects a `4.5 s` (`4,500,000,000 ns`) `nanosleep` stall starting at `0.5 s` (`500,000,000 ns`) after `run_start_mono_ns`. Because the ring holds `4,096` frames and frames arrive every `1 ms`, the ring saturates after ~4.1 s of the stall (`0.5 s + 4.1 s = 4.6 s`), dropping incoming frames until the monitor resumes draining at `~5.0 s`.

### 2.3 Coverage & Accounting Definitions
- **Accounting identities:** `attempted == enqueued + dropped`, `enqueued == examined`, `attempted + unattempted == N`.
- **Uncovered frames:** Both dropped and unattempted frames count as uncovered (all coverage denominators are `N = 6,000` globally, or `50` per episode).
- **Injector timely-attempt coverage at `D`:** fraction of `N` offered with `0 <= offer_ns - scheduled_ns <= D`.
- **Service coverage at `D`:** fraction of `N` examined with `0 <= t_examine_ns - t_offer_ns <= D`.
- **End-to-end coverage at `D`:** fraction of `N` examined with `0 <= t_examine_ns - scheduled_ns <= D`.
- **Latency distributions** (`injector_lateness_ns`, `service_latency_ns`, `end_to_end_latency_ns`) are kept separate and conditioned on observed frames.
- **Episode metrics:** `frac_cov` (`examined / 50`), `any_cov`, `all_cov`, and `detected` (`alerted_frames > 0`).

---

## 3. Provenance (ABI v2 Campaign)

Full machine-readable provenance is recorded in [../host/results_v2/provenance.json](../host/results_v2/provenance.json) and [../host/results_v2/run_exit_codes.csv](../host/results_v2/run_exit_codes.csv).

- **Toolchain:** `QNX SDP 8.0.6` (`qcc -Vgcc_ntox86_64`)
- **QNX Guest:** `QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64` (`2` AMD x86-64 vCPUs @ `3109 MHz`, `1023 MB` RAM)
- **QEMU CLI:** `qemu-system-x86_64 -smp 2 --enable-kvm --cpu host -m 1G` (`virtio-net-pci`, `virtio-rng-pci`)
- **ABI / Layout:** `SENTINEL_ABI_VERSION = 2`, 104-byte header, 32-byte frame, 4,096-slot ring
- **SHA-256 Hashes:**
  - `qnx/common/sentinel_protocol.h`: `6504627120c8462dc4cff390b0b3c5686ec270bc3c3740ba7b953bb3d19a5eef`
  - `qnx/common/sentinel_trace.h`: `e99b78e8eed59e336505dbb7d7b43c6c9b8eb7367fffbb046b13dbb084dbd225`
  - `qnx/common/sentinel_node.c`: `35aee46b379b77c14a1f5566324bb99f503f1e8afb1a1ce108f953873df99d55`
  - `build/sentinel_node`: `c07e54c9f830f138acc0d66e03a98ae1f66833ff9f6059caded2b9b873e3f10f`
  - `host/traces/trace.bin`: `44dd88ee8eb95ffafac651d7a5d02ec1f5680ab5b340630a95897ad9216d20a3`

---

## 4. ABI v2 Experimental Results (`base_10..14` & `stall_10..14`)

All 10 runs exited with `inj_rc = 0` and `mon_rc = 0`, and passed every accounting and timestamp invariant (`accounting_all_pass = True`).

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

| Metric (Median across `n=5` runs) | ABI v1 Baseline | ABI v2 Baseline | ABI v1 Stall | ABI v2 Stall |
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

**Key findings:**
1. **Deadline collapse exceeds drop rate:** While only `6.78%` (`407/6000`) of frames are dropped during the `4.5 s` stall, `75.95%` of scheduled frames miss the `10 ms` service and end-to-end deadlines (`24.05%` coverage) because frames queued inside the 4,096-slot ring wait up to ~4.5 s before examination.
2. **Localized total blind spot:** Attack Episode 3 (`4800..4849`) occurs while the ring is full, yielding `0.00%` `frac_cov`, `any_cov = False`, `all_cov = False`, and `0/5` detection across every stall run in both ABI v1 and ABI v2.
3. **ABI v1 vs ABI v2 consistency:** ABI v2 reproduces the exact physical queue-saturation dynamics (`407` median drops, `100` TP, `50` missed, `24.05%` 10 ms coverage) while eliminating startup polling races and adding bounded error/watchdog guarantees.

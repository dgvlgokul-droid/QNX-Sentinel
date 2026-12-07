# QNX Sentinel

QNX Sentinel is a software-in-the-loop (SIL) CAN security monitoring testbed built with **QNX SDP 8.0.6** (`qcc`) and executed on a **QNX 8.0.0 x86-64 guest running under QEMU** that quantifies detection coverage, deadline compliance, and blind spots under controlled processing stalls and ring-buffer pressure.

> **Simulation Boundary:** All experiments replay synthetic Classical CAN traces over POSIX shared memory inside a 2-vCPU QEMU x86-64 virtual machine (`--enable-kvm`). This project does **not** claim physical CAN bus hardware, hardware controller arbitration, or real-vehicle validation.

## Research Question

> *How much scheduled CAN traffic and attack traffic does the monitor actually examine within a specified deadline when the monitor experiences stalls, buffer pressure, alert storms, and logging load?*

## Architecture

```
+-------------------------------------------------------------------+
| Linux Host (Ubuntu 24.04 / WSL2)                                  |
|  gen_trace.py ---> trace.bin + truth.csv + episodes.csv           |
|  run_repetitions.sh ---> SSH/SCP orchestration & log collection   |
|  sentinel_eval.py / evaluate_*.py ---> validation & coverage      |
+-------------------------------------------------------------------+
            | SCP trace & binaries             ^ SCP CSV logs
            v                                  |
+-------------------------------------------------------------------+
| QNX 8.0.0 x86-64 Guest in QEMU (192.168.122.200)                  |
|                                                                   |
|  sentinel_node injector ---1. sem_post()---> /sentinel_rx_ready   |
|         |                                           |             |
|         | 3. try_push()               2. sem_timedwait_monotonic  |
|         v                                           v             |
|  /sentinel_rx (SHM: 104 B hdr + 4096 x 32 B SPSC ring)            |
|         |                                           |             |
|         | 4. try_pop() + allowlist + stall/watchdog v             |
|         +----------------------------------> sentinel_node monitor|
|         v                                           v             |
|    inj_*.csv                                   mon_*.csv          |
+-------------------------------------------------------------------+
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the detailed Mermaid architecture and handshake sequence diagrams.

### Key Components
- [qnx/common/sentinel_protocol.h](qnx/common/sentinel_protocol.h): ABI v2 shared-memory protocol (`104`-byte header, `32`-byte frames, `4096`-slot lock-free C11 SPSC ring, lifecycle states `EMPTY/INITIALIZING/READY/RUNNING/STOPPING/FINISHED/ERROR`, and `monitor_done` ack codes `0=pending, 1=done, 2=failed`).
- [qnx/common/sentinel_trace.h](qnx/common/sentinel_trace.h): `SNTTRC1` binary trace ABI (`48`-byte header, `24`-byte records).
- [qnx/common/sentinel_node.c](qnx/common/sentinel_node.c): QNX injector (`CLOCK_MONOTONIC` pacer + one-shot `/sentinel_rx_ready` semaphore publication), monitor (`sem_timedwait_monotonic` startup gate, allowlist detector, controlled stall injection, bounded `CLOCK_MONOTONIC` watchdog), and `recover` (`/proc`-verified stale-object cleanup).
- [host/tools/](host/tools): `gen_trace.py`, `sentinel_eval.py`, `evaluate_run.py`, `evaluate_stall.py`, `compare_runs.py`, `evaluate_campaign.py`, and `run_repetitions.sh`.

## Coverage Definitions

All coverage fractions use total scheduled trace frames `N` (or total episode frames) as the denominator; **dropped and unattempted frames count as uncovered**:
- **Injector timely-attempt coverage (`D`):** fraction of `N` attempted with `0 <= offer_ns - scheduled_ns <= D`.
- **Service coverage (`D`):** fraction of `N` examined with `0 <= t_examine_ns - t_offer_ns <= D`.
- **End-to-end coverage (`D`):** fraction of `N` examined with `0 <= t_examine_ns - scheduled_ns <= D`.
- **Episode coverage:** `frac_cov`, `any_cov`, `all_cov`, and `detected`.

Service latency and end-to-end latency are reported separately from coverage.

## Setup & Build

```bash
# 1. Source QNX SDP 8.0.6 toolchain environment and compile with strict warnings
source ~/qnx800/qnxsdp-env.sh
make clean && make

# 2. Run host-side evaluator unit tests
python3 -m unittest discover -s tests -p "test_*.py" -v

# 3. Generate synthetic trace (if regenerating)
python3 host/tools/gen_trace.py --out-dir host/traces --count 6000 --period-us 1000 --seed 42
```

## Deploy & Run on QNX Guest

```bash
# 1. Deploy binaries and trace to the QNX 8.0.0 QEMU guest
scp -i ~/.ssh/qnx_sentinel_ed25519 build/sentinel_node build/protocol_layout host/traces/trace.bin root@192.168.122.200:/data/

# 2. Verify protocol ABI & atomic lock-freedom on QNX
ssh -i ~/.ssh/qnx_sentinel_ed25519 root@192.168.122.200 /data/protocol_layout

# 3. Run a reproducible 5-baseline + 5-stall campaign into a new directory
bash host/tools/run_repetitions.sh --reps 5 --start 20 --out-dir host/results_run
```

If a process crashes and leaves `/dev/shmem/sentinel_rx` or `/dev/sem/sentinel_rx_ready`, inspect and clean up safely without blind unlinks:
```bash
ssh -i ~/.ssh/qnx_sentinel_ed25519 root@192.168.122.200 /data/sentinel_node recover
```

## Evaluation

```bash
# Single run evaluation
python3 host/tools/evaluate_run.py --inj host/results_v2/inj_base_10.csv --mon host/results_v2/mon_base_10.csv

# Controlled-stall run evaluation
python3 host/tools/evaluate_stall.py --inj host/results_v2/inj_stall_10.csv --mon host/results_v2/mon_stall_10.csv

# Campaign aggregation across all repetitions
python3 host/tools/evaluate_campaign.py --results-dir host/results_v2
```

## Curated Results & Documentation

- **Methodology & Results Report:** [docs/RESEARCH_REPORT.md](docs/RESEARCH_REPORT.md)
- **Architecture & Sequence Diagrams:** [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- **Hackathon Demo Script (< 3 min):** [docs/DEMO_SCRIPT.md](docs/DEMO_SCRIPT.md)
- **ABI v1 Curated Summaries (`base_01..05`, `stall_01..05`):** [host/results/campaign_summary.json](host/results/campaign_summary.json) (authoritative corrected ABI v1 campaign result)
- **ABI v2 Curated Summaries (`base_10..14`, `stall_10..14`):** [host/results_v2/campaign_summary.json](host/results_v2/campaign_summary.json) (authoritative corrected ABI v2 campaign result), [host/results_v2/provenance.json](host/results_v2/provenance.json), [host/results_v2/comparison_v1_vs_v2.json](host/results_v2/comparison_v1_vs_v2.json)
- **Legacy ABI v1 Single-Run Result:** [host/results/legacy_abi_v1_run_summary.json](host/results/legacy_abi_v1_run_summary.json) (preserved initial pre-fix single-run output; superseded by the authoritative corrected campaign summaries above)

## License

This project is licensed under the MIT License — see [LICENSE](LICENSE). Note that QNX SDP 8.0.6 toolchain headers/libraries and the QNX 8.0.0 runtime guest are external third-party software and are not included in this repository.

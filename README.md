# QNX Sentinel

QNX Sentinel is a software-in-the-loop (SIL) CAN security monitoring testbed built with **QNX SDP 8.0.6** (`qcc`) and executed on a **QNX 8.0.0 x86-64 guest running under QEMU** that quantifies detection coverage, deadline compliance, and blind spots under controlled processing stalls and ring-buffer pressure.

> **Simulation Boundary & Experimental Scope:** All experiments replay synthetic Classical CAN traces over POSIX shared memory inside a 2-vCPU QEMU x86-64 virtual machine (`--enable-kvm`) hosted on Ubuntu 24.04 (WSL2). Because execution runs on virtualized x86-64 vCPUs subject to QEMU/KVM and WSL2 host scheduling variability, this project does **not** claim bare-metal hard real-time performance, physical CAN bus hardware, hardware controller arbitration, or real-vehicle validation. Current campaigns evaluate **baseline operation** and a **controlled 4.5-second monitor stall**; dedicated **alert storms** and **runtime logging-load** experiments remain future work.

## Research Question

> *How much scheduled CAN traffic and attack traffic does the monitor examine within a specified deadline during baseline operation versus a controlled monitor stall and resulting ring-buffer pressure?*

Dedicated **alert storms** and **runtime logging-load** experiments are not evaluated in the current campaigns and remain **future work**.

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
| QNX 8.0.0 x86-64 Guest in QEMU (virbr0 DHCP)                        |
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

The QNX guest obtains its address via DHCP (`OPT_IP='dhcp'` on `virbr0` for MAC `52:54:00:d3:e8:cb`), so its IP is not permanently fixed and must be discovered after each VM or host restart (for example via `mkqnximage --getip` or `/var/lib/libvirt/dnsmasq/virbr0.status`). Set `GUEST_TARGET` for manual `scp`/`ssh` commands, and set `SENTINEL_TARGET` when invoking `host/tools/run_repetitions.sh` if the guest DHCP IP differs from its default (`root@192.168.122.200`):

```bash
# 1. Discover the current guest DHCP IP and export target variables
GUEST_IP="$(cd ~/qnx-vms/qnx-sentinel-x86_64 && mkqnximage --getip)"
GUEST_TARGET="root@${GUEST_IP}"

# 2. Deploy binaries and trace to the QNX 8.0.0 QEMU guest
scp -i ~/.ssh/qnx_sentinel_ed25519 build/sentinel_node build/protocol_layout host/traces/trace.bin "${GUEST_TARGET}:/data/"

# 3. Verify protocol ABI & atomic lock-freedom on QNX
ssh -i ~/.ssh/qnx_sentinel_ed25519 "${GUEST_TARGET}" /data/protocol_layout

# 4. Run a reproducible 5-baseline + 5-stall campaign into a new directory
#    (SENTINEL_TARGET overrides run_repetitions.sh's default target when DHCP IP changes)
SENTINEL_TARGET="${GUEST_TARGET}" bash host/tools/run_repetitions.sh --reps 5 --start 20 --out-dir host/results_run
```

If a process crashes and leaves `/dev/shmem/sentinel_rx` or `/dev/sem/sentinel_rx_ready`, inspect and clean up safely without blind unlinks:
```bash
ssh -i ~/.ssh/qnx_sentinel_ed25519 "${GUEST_TARGET}" /data/sentinel_node recover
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
- **Main Research Evidence — ABI v2 Curated Summaries (`base_10..14`, `stall_10..14`, `n=5`):** [host/results_v2/campaign_summary.json](host/results_v2/campaign_summary.json), [host/results_v2/campaign_runs.csv](host/results_v2/campaign_runs.csv), [host/results_v2/campaign_episodes.csv](host/results_v2/campaign_episodes.csv), [host/results_v2/provenance.json](host/results_v2/provenance.json), [host/results_v2/run_exit_codes.csv](host/results_v2/run_exit_codes.csv), [host/results_v2/comparison_v1_vs_v2.json](host/results_v2/comparison_v1_vs_v2.json)
- **Earlier Baseline Reference — ABI v1 Curated Summaries (`base_01..05`, `stall_01..05`, `n=5`):** [host/results/campaign_summary.json](host/results/campaign_summary.json), [host/results/campaign_runs.csv](host/results/campaign_runs.csv), [host/results/campaign_episodes.csv](host/results/campaign_episodes.csv)
- **Initial Single-Run ABI v1 Artifacts (non-campaign):** [host/results/comparison.json](host/results/comparison.json) (initial baseline `inj_log`/`mon_log` vs stall `inj_stall`/`mon_stall`), [host/results/episode_results.csv](host/results/episode_results.csv) (initial single-run baseline episodes), and [host/results/legacy_abi_v1_run_summary.json](host/results/legacy_abi_v1_run_summary.json) (preserved initial pre-fix single-run output; superseded by the five-run campaign summaries above)
- **Single-Run Demonstration Results (`base_88`, `stall_88`):** Generated locally under gitignored `build/demo_run/` when running `docs/DEMO_SCRIPT.md`; used solely for live demonstration and not a substitute for the five-run ABI v2 campaign.

## License

This project is licensed under the MIT License — see [LICENSE](LICENSE). Note that QNX SDP 8.0.6 toolchain headers/libraries and the QNX 8.0.0 runtime guest are external third-party software and are not included in this repository.

# QNX Sentinel Architecture

## System Overview

QNX Sentinel runs a software-in-the-loop (SIL) CAN security monitoring pipeline, driven by a seeded synthetic trace, compiled with **QNX SDP 8.0.6** (`qcc`) and executed inside a **QNX 8.0.0 x86-64** virtual machine hosted on Linux/QEMU.

```mermaid
flowchart LR
    subgraph Host["Linux Host (Ubuntu 24.04 / WSL2)"]
        GEN["gen_trace.py\n(trace.bin + truth.csv + episodes.csv)"]
        ORCH["run_repetitions.sh\n(SSH/SCP Orchestrator)"]
        EVAL["sentinel_eval.py / evaluate_*.py\n(Validator & Coverage Analyzer)"]
        RES["Curated Results & Reports\n(campaign_summary.json, CSVs)"]
    end

    subgraph Guest["QNX 8.0.0 x86-64 Guest in QEMU (192.168.122.200)"]
        TRACE["/data/trace.bin\n(SNTTRC1 binary trace)"]
        INJ["sentinel_node injector\n(CLOCK_MONOTONIC pacer)"]
        SEM["POSIX Named Semaphore\n/sentinel_rx_ready (/dev/sem)"]
        SHM["POSIX Shared Memory\n/sentinel_rx (/dev/shmem)\n104 B header + 4096 x 32 B SPSC ring"]
        MON["sentinel_node monitor\n(CAN ID allowlist + stall injector + watchdog)"]
        LOGS["Guest Logs\n(inj_*.csv, mon_*.csv)"]
        REC["sentinel_node recover\n(/proc scan + safe unlink)"]
    end

    GEN -->|SCP deploy| TRACE
    ORCH -->|Single SSH session| MON
    ORCH -->|Single SSH session| INJ
    TRACE --> INJ
    INJ -->|1. O_CREAT+O_EXCL init + sem_post| SEM
    SEM -->|2. sem_timedwait_monotonic| MON
    INJ -->|3. sentinel_ring_try_push| SHM
    SHM -->|4. sentinel_ring_try_pop| MON
    INJ -->|Write offer/drop log| LOGS
    MON -->|Write examine/alert log| LOGS
    LOGS -->|SCP pull| EVAL
    EVAL --> RES
    REC -.->|Stale cleanup if no live PID| SEM
    REC -.->|Stale cleanup if no live PID| SHM
```

## Handshake & Lifecycle Sequence (ABI v2)

```mermaid
sequenceDiagram
    participant M as Monitor (QNX)
    participant S as /sentinel_rx_ready (sem=0)
    participant R as /sentinel_rx (SHM Ring)
    participant I as Injector (QNX)

    M->>S: sem_open(O_RDONLY=0) poll (CLOCK_MONOTONIC)
    I->>S: sem_open(O_CREAT|O_EXCL, val=0)
    I->>R: shm_open(O_CREAT|O_EXCL) + ftruncate + mmap
    I->>R: memset + metadata + atomic_init + state=READY
    I->>S: One-shot sem_post()
    S-->>M: sem_timedwait_monotonic() returns 0
    M->>R: shm_open + fstat + mmap + validate ABI v2
    I->>R: wait_until(run_start) -> state=RUNNING
    loop 6000 scheduled frames (1 ms period)
        I->>R: sentinel_ring_try_push() (or count drop)
        R->>M: sentinel_ring_try_pop() + allowlist check
    end
    I->>R: producer_done=1, state=STOPPING, write inj_*.csv
    M->>R: drain ring, write mon_*.csv, monitor_done=1 (ACK_DONE)
    I->>R: verify accounting, state=FINISHED, munmap, shm_unlink, sem_unlink
```

## Scope & Software-in-the-Loop Boundary

- All traffic is synthetic Classical CAN (`500 kbps` nominal trace metadata, 1 ms inter-frame period, 11-bit IDs `0x100`–`0x103` benign and `0x7F0` attack).
- Communication uses POSIX shared memory and a POSIX named semaphore inside a 2-vCPU QEMU x86-64 guest (`--enable-kvm`), not physical CAN controllers, transceivers, or an automotive ECU bus.
- No physical CAN bus arbitration losses, electrical faults, or real-vehicle timings are claimed.

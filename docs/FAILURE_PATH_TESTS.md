# Failure-Path, Handshake, Watchdog and Recovery Tests on QNX 8.0

Nine scenarios were run once each on the QNX 8.0.0 x86-64 QEMU guest on 7 Dec 2026, between 17:12:38 and 17:14:35 UTC, and every one behaved as designed. They were executed from the AI-assisted development session; this file preserves the commands and complete output from its task logs (`task-69.log`, `task-75.log`). The guest-side test output files were deleted at the end of the second batch, so these logs are the only record.

## Binary under test

- `build/sentinel_node` was built with `make clean && make` at 17:05:35–17:05:52 UTC (flags: `qcc -Vgcc_ntox86_64 -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic`) and copied to `/data/` before 17:12:38 UTC.
- The development transcript records no source edit, rebuild or redeployment of `sentinel_node` between those tests and the ABI v2 campaign at 17:22 UTC.
- At 17:21 UTC the host binary's SHA-256 was `c07e54c9f830f138acc0d66e03a98ae1f66833ff9f6059caded2b9b873e3f10f` (the archived binary), and the guest's `cksum` of `/data/sentinel_node` matched the host (`1639828236`, 27,424 bytes). The tests therefore ran on the same binary as the campaign.

## Results

| Test | Scenario | Expected | Observed | Verdict |
|---|---|---|---|---|
| 1 | Normal run, injector started first | Both exit 0; 6000/6000 frames; shared objects removed | `inj_rc=0 mon_rc=0`; `consumed=6000 alerts=150`; `shm_after=clean sem_after=clean` | As designed |
| 2 | Monitor started 1 s before injector | Monitor waits on the semaphore, then both complete | `inj_rc=0 mon_rc=0`; accounting PASS; clean | As designed |
| 3 | Injector initialization delayed 2 s (`--init-delay-ns`) | Monitor waits across the delay; normal completion | `delaying initialization by 2000000000 ns`; accounting PASS; clean | As designed |
| 4 | Monitor alone, 1.5 s init timeout | Monitor exits non-zero; no hang | `mon_rc=1`; `initialization semaphore did not appear within timeout` | As designed |
| 4b | Injector delayed 3 s, monitor timeout 1 s | Monitor handshake times out; injector's bounded ack wait expires; objects retained; `recover` removes them | `initialization handshake timed out`; `monitor acknowledgement timeout; retaining shared objects`; `RECOVER: shm=unlinked sem=unlinked` | As designed |
| 5 | Injector failure before publication (`--fail-before-pub`), then a second injector | Monitor sees the init error; second injector refuses to unlink existing objects; `recover` removes them | `injector reported initialization error`; `Refusing to unlink an existing initialization semaphore.` (rc=1); `RECOVER: shm=unlinked sem=unlinked` | As designed |
| 6 | Injector failure after 50 frames (`--fail-after-pub 50`) | Monitor drains 50 frames, sees ERROR state, exits 1 | `injector ended in error state`; `consumed=50`; `inj_rc=1 mon_rc=1`; recover unlinks | As designed |
| 7 | Monitor abort after 50 frames (`--abort-after 50`) | Injector receives failure ack (2), retains objects, exits 1 | `monitor reported failure (ack=2); retaining shared objects`; objects present; recover unlinks | As designed |
| 8 | Injector killed (`kill -9`) 1 s into the run; monitor watchdog grace 2 s; `recover` while monitor alive | `recover` refuses while the monitor is alive; watchdog ends the monitor with rc=1; `recover` then cleans up | `RECOVER: refusing unlink; active PID 4280342 uses sentinel objects` (rc=1); `watchdog timeout waiting for producer_done`; `watchdog_mon_rc=1`; `shm_final=clean sem_final=clean` | As designed |

## Scope and limits

- Each scenario ran once; this is functional verification, not a stress or endurance test.
- Not covered: concurrent SPSC stress with many millions of operations, a monitor failing after the handshake but before mapping shared memory, and a stale semaphore left from an earlier run while a new monitor starts.
- Exit codes are those printed by the test shell on the guest (`inj_rc`, `mon_rc`); both SSH batches exited 0.

## Batch 1: tests 1–4 (`task-69.log`)

Launched 2026-12-07T17:12:38Z (transcript step 67). Command, verbatim:

```bash
ssh -i ~/.ssh/qnx_sentinel_ed25519 -o BatchMode=yes -o ConnectTimeout=10 root@192.168.122.200 '
echo "=== TEST 1: Normal baseline + cleanup ==="
/data/sentinel_node injector /data/trace.bin /data/test_inj_1.csv > /data/test_inj_1.out 2>&1 &
IPID=$!
/data/sentinel_node monitor /data/test_mon_1.csv > /data/test_mon_1.out 2>&1
MRC=$?
wait $IPID
IRC=$?
echo "inj_rc=$IRC mon_rc=$MRC"
cat /data/test_inj_1.out
cat /data/test_mon_1.out
echo "shm_after=$(ls /dev/shmem | grep sentinel || echo clean) sem_after=$(ls /dev/sem | grep sentinel || echo clean)"

echo "=== TEST 2: Monitor starts before injector ==="
/data/sentinel_node monitor /data/test_mon_2.csv > /data/test_mon_2.out 2>&1 &
MPID=$!
sleep 1
/data/sentinel_node injector /data/trace.bin /data/test_inj_2.csv > /data/test_inj_2.out 2>&1
IRC=$?
wait $MPID
MRC=$?
echo "inj_rc=$IRC mon_rc=$MRC"
cat /data/test_inj_2.out
cat /data/test_mon_2.out
echo "shm_after=$(ls /dev/shmem | grep sentinel || echo clean) sem_after=$(ls /dev/sem | grep sentinel || echo clean)"

echo "=== TEST 3: Deliberate 2-second init delay + immediate monitor ==="
/data/sentinel_node injector /data/trace.bin /data/test_inj_3.csv --init-delay-ns 2000000000 > /data/test_inj_3.out 2>&1 &
IPID=$!
/data/sentinel_node monitor /data/test_mon_3.csv > /data/test_mon_3.out 2>&1
MRC=$?
wait $IPID
IRC=$?
echo "inj_rc=$IRC mon_rc=$MRC"
cat /data/test_inj_3.out
cat /data/test_mon_3.out
echo "shm_after=$(ls /dev/shmem | grep sentinel || echo clean) sem_after=$(ls /dev/sem | grep sentinel || echo clean)"

echo "=== TEST 4: Monitor init timeout (no injector) ==="
/data/sentinel_node monitor /data/test_mon_4.csv --init-timeout-ns 1500000000 > /data/test_mon_4.out 2>&1
MRC=$?
echo "mon_rc=$MRC"
cat /data/test_mon_4.out
'
```

Complete output, verbatim:

```text
=== TEST 1: Normal baseline + cleanup ===
inj_rc=0 mon_rc=0
INJECTOR: shared ring ready; 6000 trace records
INJECTOR: trace completed; waiting for monitor
INJECTOR: attempted=6000 enqueued=6000 dropped=0 consumed=6000
INJECTOR: accounting PASS
MONITOR: waiting for initialization semaphore
MONITOR: protocol validated; consuming frames
MONITOR: consumed=6000 alerts=150
MONITOR: accounting PASS
shm_after=clean sem_after=clean
=== TEST 2: Monitor starts before injector ===
inj_rc=0 mon_rc=0
INJECTOR: shared ring ready; 6000 trace records
INJECTOR: trace completed; waiting for monitor
INJECTOR: attempted=6000 enqueued=6000 dropped=0 consumed=6000
INJECTOR: accounting PASS
MONITOR: waiting for initialization semaphore
MONITOR: protocol validated; consuming frames
MONITOR: consumed=6000 alerts=150
MONITOR: accounting PASS
shm_after=clean sem_after=clean
=== TEST 3: Deliberate 2-second init delay + immediate monitor ===
inj_rc=0 mon_rc=0
INJECTOR: delaying initialization by 2000000000 ns
INJECTOR: shared ring ready; 6000 trace records
INJECTOR: trace completed; waiting for monitor
INJECTOR: attempted=6000 enqueued=6000 dropped=0 consumed=6000
INJECTOR: accounting PASS
MONITOR: waiting for initialization semaphore
MONITOR: protocol validated; consuming frames
MONITOR: consumed=6000 alerts=150
MONITOR: accounting PASS
shm_after=clean sem_after=clean
=== TEST 4: Monitor init timeout (no injector) ===
mon_rc=1
MONITOR: waiting for initialization semaphore
MONITOR: initialization semaphore did not appear within timeout
```

## Batch 2: tests 4b–8 (`task-75.log`)

Launched 2026-12-07T17:13:29Z (transcript step 73). Command, verbatim:

```bash
ssh -i ~/.ssh/qnx_sentinel_ed25519 -o BatchMode=yes -o ConnectTimeout=10 root@192.168.122.200 '
echo "=== TEST 4b: Monitor sem_timedwait_monotonic ETIMEDOUT ==="
/data/sentinel_node injector /data/trace.bin /data/test_inj_4b.csv --init-delay-ns 3000000000 > /data/test_inj_4b.out 2>&1 &
IPID=$!
/data/sentinel_node monitor /data/test_mon_4b.csv --init-timeout-ns 1000000000 > /data/test_mon_4b.out 2>&1
MRC=$?
wait $IPID
IRC=$?
echo "inj_rc=$IRC mon_rc=$MRC"
cat /data/test_mon_4b.out
cat /data/test_inj_4b.out
/data/sentinel_node recover

echo "=== TEST 5: Injector failure before publication ==="
/data/sentinel_node injector /data/trace.bin /data/test_inj_5.csv --fail-before-pub > /data/test_inj_5.out 2>&1 &
IPID=$!
/data/sentinel_node monitor /data/test_mon_5.csv > /data/test_mon_5.out 2>&1
MRC=$?
wait $IPID
IRC=$?
echo "inj_rc=$IRC mon_rc=$MRC"
cat /data/test_inj_5.out
cat /data/test_mon_5.out
echo "EEXIST check (should refuse blind unlink):"
/data/sentinel_node injector /data/trace.bin /data/test_inj_5b.csv 2>&1 || echo "eexist_refused_rc=$?"
echo "Explicit recovery:"
/data/sentinel_node recover

echo "=== TEST 6: Injector failure after publication (50 frames) ==="
/data/sentinel_node injector /data/trace.bin /data/test_inj_6.csv --fail-after-pub 50 > /data/test_inj_6.out 2>&1 &
IPID=$!
/data/sentinel_node monitor /data/test_mon_6.csv > /data/test_mon_6.out 2>&1
MRC=$?
wait $IPID
IRC=$?
echo "inj_rc=$IRC mon_rc=$MRC"
cat /data/test_inj_6.out
cat /data/test_mon_6.out
/data/sentinel_node recover

echo "=== TEST 7: Monitor abort acknowledgement (after 50 frames) ==="
/data/sentinel_node injector /data/trace.bin /data/test_inj_7.csv > /data/test_inj_7.out 2>&1 &
IPID=$!
/data/sentinel_node monitor /data/test_mon_7.csv --abort-after 50 > /data/test_mon_7.out 2>&1
MRC=$?
wait $IPID
IRC=$?
echo "inj_rc=$IRC mon_rc=$MRC"
cat /data/test_inj_7.out
cat /data/test_mon_7.out
echo "shm_retained=$(ls /dev/shmem | grep sentinel || echo clean) sem_retained=$(ls /dev/sem | grep sentinel || echo clean)"
/data/sentinel_node recover

echo "=== TEST 8: Monitor bounded watchdog + live recover refusal ==="
/data/sentinel_node injector /data/trace.bin /data/test_inj_8.csv > /data/test_inj_8.out 2>&1 &
IPID=$!
/data/sentinel_node monitor /data/test_mon_8.csv --watchdog-grace-ns 2000000000 > /data/test_mon_8.out 2>&1 &
MPID=$!
sleep 1
kill -9 $IPID
wait $IPID 2>/dev/null || true
echo "Attempting recover while monitor is still alive (must refuse):"
/data/sentinel_node recover 2>&1 || echo "live_recover_refused_rc=$?"
wait $MPID
MRC=$?
echo "watchdog_mon_rc=$MRC"
cat /data/test_mon_8.out
echo "Recovering after monitor exited:"
/data/sentinel_node recover
echo "shm_final=$(ls /dev/shmem | grep sentinel || echo clean) sem_final=$(ls /dev/sem | grep sentinel || echo clean)"
rm -f /data/test_inj_*.csv /data/test_inj_*.out /data/test_mon_*.csv /data/test_mon_*.out
'
```

Complete output, verbatim:

```text
=== TEST 4b: Monitor sem_timedwait_monotonic ETIMEDOUT ===
inj_rc=1 mon_rc=1
MONITOR: waiting for initialization semaphore
MONITOR: initialization handshake timed out
INJECTOR: delaying initialization by 3000000000 ns
INJECTOR: shared ring ready; 6000 trace records
INJECTOR: trace completed; waiting for monitor
INJECTOR: monitor acknowledgement timeout; retaining shared objects.
RECOVER: shm=unlinked sem=unlinked
=== TEST 5: Injector failure before publication ===
inj_rc=1 mon_rc=1
INJECTOR: simulated failure before readiness publication
MONITOR: waiting for initialization semaphore
MONITOR: injector reported initialization error
EEXIST check (should refuse blind unlink):
injector sem_open: File exists
Refusing to unlink an existing initialization semaphore.
eexist_refused_rc=1
Explicit recovery:
RECOVER: shm=unlinked sem=unlinked
=== TEST 6: Injector failure after publication (50 frames) ===
inj_rc=1 mon_rc=1
INJECTOR: shared ring ready; 6000 trace records
INJECTOR: simulated failure after 50 frames
MONITOR: waiting for initialization semaphore
MONITOR: protocol validated; consuming frames
MONITOR: injector ended in error state
MONITOR: consumed=50 alerts=0
MONITOR: accounting PASS
RECOVER: shm=unlinked sem=unlinked
=== TEST 7: Monitor abort acknowledgement (after 50 frames) ===
inj_rc=1 mon_rc=1
INJECTOR: shared ring ready; 6000 trace records
INJECTOR: trace completed; waiting for monitor
INJECTOR: monitor reported failure (ack=2); retaining shared objects.
MONITOR: waiting for initialization semaphore
MONITOR: protocol validated; consuming frames
MONITOR: simulated abort after 50 frames
MONITOR: consumed=50 alerts=0
MONITOR: accounting FAIL
shm_retained=sentinel_rx sem_retained=sentinel_rx_ready
RECOVER: shm=unlinked sem=unlinked
=== TEST 8: Monitor bounded watchdog + live recover refusal ===
Attempting recover while monitor is still alive (must refuse):
RECOVER: refusing unlink; active PID 4280342 uses sentinel objects
live_recover_refused_rc=1
watchdog_mon_rc=1
MONITOR: waiting for initialization semaphore
MONITOR: protocol validated; consuming frames
MONITOR: watchdog timeout waiting for producer_done
MONITOR: consumed=503 alerts=0
MONITOR: accounting PASS
Recovering after monitor exited:
RECOVER: shm=unlinked sem=unlinked
shm_final=clean sem_final=clean
```

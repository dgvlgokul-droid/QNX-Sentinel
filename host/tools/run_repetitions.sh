#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
KEY="${SENTINEL_SSH_KEY:-$HOME/.ssh/qnx_sentinel_ed25519}"
TARGET="${SENTINEL_TARGET:-root@192.168.122.200}"
TRACE_DIR="${SENTINEL_TRACE_DIR:-$ROOT/host/traces}"
OUT_DIR="${SENTINEL_OUT_DIR:-$ROOT/host/results}"
REPS=5
START_IDX=1
CONDITION="both"
STALL_START_NS=500000000
STALL_DURATION_NS=4500000000
OVERWRITE=0

usage() {
    cat <<EOF
Usage: $0 [options]
  --reps N                 Number of repetitions per condition (default: 5)
  --start IDX              Starting repetition index (default: 1)
  --out-dir DIR            Host output directory (default: host/results)
  --trace-dir DIR          Host trace directory (default: host/traces)
  --condition MODE         baseline | stall | both (default: both)
  --stall-start-ns NS      Stall start relative to run_start (default: 500000000)
  --stall-duration-ns NS   Stall duration in ns (default: 4500000000)
  --overwrite              Allow overwriting existing run CSVs in --out-dir
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --reps) REPS="$2"; shift 2 ;;
        --start) START_IDX="$2"; shift 2 ;;
        --out-dir) OUT_DIR="$2"; shift 2 ;;
        --trace-dir) TRACE_DIR="$2"; shift 2 ;;
        --condition) CONDITION="$2"; shift 2 ;;
        --stall-start-ns) STALL_START_NS="$2"; shift 2 ;;
        --stall-duration-ns) STALL_DURATION_NS="$2"; shift 2 ;;
        --overwrite) OVERWRITE=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
    esac
done

case "$CONDITION" in
    baseline|stall|both) ;;
    *) echo "Invalid --condition: $CONDITION" >&2; exit 1 ;;
esac

SSH_OPTS=(-i "$KEY" -o BatchMode=yes -o ConnectTimeout=10)
mkdir -p "$OUT_DIR"

check_guest_clean() {
    ssh "${SSH_OPTS[@]}" "$TARGET" '
        if [ -e /dev/shmem/sentinel_rx ] || [ -e /dev/sem/sentinel_rx_ready ]; then
            echo "ERROR: existing /sentinel_rx or /sentinel_rx_ready on guest." >&2
            echo "Run \"/data/sentinel_node recover\" on the guest if no run is active." >&2
            exit 1
        fi
    '
}

run_one() {
    local name="$1"
    local mode="$2"

    local host_inj_csv="$OUT_DIR/inj_${name}.csv"
    local host_mon_csv="$OUT_DIR/mon_${name}.csv"
    local host_inj_out="$OUT_DIR/inj_${name}.out"
    local host_mon_out="$OUT_DIR/mon_${name}.out"

    if [[ "$OVERWRITE" -eq 0 ]] && [[ -e "$host_inj_csv" || -e "$host_mon_csv" ]]; then
        echo "ERROR: $host_inj_csv or $host_mon_csv already exists (pass --overwrite to replace)" >&2
        return 1
    fi

    check_guest_clean

    local guest_inj="/data/inj_${name}.csv"
    local guest_mon="/data/mon_${name}.csv"
    local guest_inj_out="/data/inj_${name}.out"
    local guest_mon_out="/data/mon_${name}.out"

    local monitor_args="$guest_mon"
    if [[ "$mode" == "stall" ]]; then
        monitor_args="$guest_mon $STALL_START_NS $STALL_DURATION_NS"
    fi

    echo
    echo "===== RUN ${name}: ${mode} ====="

    # Launch monitor first inside a single SSH session so it blocks on the
    # initialization semaphore before the injector starts, avoiding SSH startup race.
    ssh "${SSH_OPTS[@]}" "$TARGET" "
        /data/sentinel_node monitor $monitor_args > $guest_mon_out 2>&1 &
        mon_pid=\$!
        sleep 0.1
        /data/sentinel_node injector /data/trace.bin $guest_inj > $guest_inj_out 2>&1
        inj_rc=\$?
        wait \$mon_pid
        mon_rc=\$?
        if [ \$inj_rc -ne 0 ] || [ \$mon_rc -ne 0 ]; then
            echo \"REMOTE_FAIL inj_rc=\$inj_rc mon_rc=\$mon_rc\" >&2
            exit 1
        fi
    "

    scp "${SSH_OPTS[@]}" \
        "$TARGET:$guest_inj" \
        "$TARGET:$guest_mon" \
        "$TARGET:$guest_inj_out" \
        "$TARGET:$guest_mon_out" \
        "$OUT_DIR/" > /dev/null

    cat "$host_mon_out"
    cat "$host_inj_out"
    echo "RUN ${name}: COMPLETE"
}

check_guest_clean

END_IDX=$((START_IDX + REPS - 1))

if [[ "$CONDITION" == "baseline" || "$CONDITION" == "both" ]]; then
    for ((i = START_IDX; i <= END_IDX; ++i)); do
        idx=$(printf "%02d" "$i")
        run_one "base_${idx}" "baseline"
    done
fi

if [[ "$CONDITION" == "stall" || "$CONDITION" == "both" ]]; then
    for ((i = START_IDX; i <= END_IDX; ++i)); do
        idx=$(printf "%02d" "$i")
        run_one "stall_${idx}" "stall"
    done
fi

echo
python3 "$ROOT/host/tools/evaluate_campaign.py" \
    --trace-dir "$TRACE_DIR" \
    --results-dir "$OUT_DIR" \
    --out-json "$OUT_DIR/campaign_summary.json" \
    --out-runs-csv "$OUT_DIR/campaign_runs.csv" \
    --out-episodes-csv "$OUT_DIR/campaign_episodes.csv"

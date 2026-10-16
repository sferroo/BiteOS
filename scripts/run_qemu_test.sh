#!/usr/bin/env bash
# ==============================================================================
# BiteOS QEMU Automated Test Runner
#
# Launches QEMU headlessly, streams and captures COM1 serial output,
# monitors for completion milestones and genuine failure markers, enforces
# a configurable execution timeout, and cleanly terminates QEMU.
#
# Compatible with Ubuntu / Debian (WSL2) and GitHub Actions (ubuntu-latest).
# ==============================================================================

set -euo pipefail

ISO="MicroKernel.iso"
SMP="4"
TIMEOUT="35"
LOG="serial.log"
MODE="selftest"
QEMU="qemu-system-x86_64"

show_help() {
    cat << EOF
Usage: $0 [OPTIONS]

Options:
  --iso <path>       Path to bootable ISO (default: MicroKernel.iso)
  --smp <cores>      Number of SMP CPU cores (default: 4)
  --timeout <sec>    Maximum execution timeout in seconds (default: 25)
  --log <path>       Path to serial output log file (default: serial.log)
  --mode <mode>      Test mode: 'selftest' or 'notest' (default: selftest)
  --qemu <binary>    QEMU executable to invoke (default: qemu-system-x86_64)
  -h, --help         Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --iso)
            ISO="$2"
            shift 2
            ;;
        --smp)
            SMP="$2"
            shift 2
            ;;
        --timeout)
            TIMEOUT="$2"
            shift 2
            ;;
        --log)
            LOG="$2"
            shift 2
            ;;
        --mode)
            MODE="$2"
            shift 2
            ;;
        --qemu)
            QEMU="$2"
            shift 2
            ;;
        -h|--help)
            show_help
            exit 0
            ;;
        *)
            echo "[TEST-RUNNER] Unknown option: $1" >&2
            show_help
            exit 1
            ;;
    esac
done

if ! command -v "$QEMU" >/dev/null 2>&1; then
    echo "[TEST-RUNNER] Error: QEMU binary '$QEMU' not found in PATH." >&2
    echo "Hint: In Ubuntu/WSL2, install it via: sudo apt install qemu-system-x86" >&2
    exit 127
fi

if [[ ! -f "$ISO" ]]; then
    echo "[TEST-RUNNER] Error: ISO image '$ISO' not found." >&2
    echo "Hint: Build the ISO first with 'make iso'." >&2
    exit 1
fi

mkdir -p "$(dirname "$LOG")"
: > "$LOG"

echo "============================================================"
echo "[TEST-RUNNER] Starting BiteOS test run in QEMU"
echo "  ISO:     $ISO"
echo "  SMP:     $SMP cores"
echo "  Mode:    $MODE"
echo "  Timeout: ${TIMEOUT}s"
echo "  Log:     $LOG"
echo "============================================================"

QEMU_PID=""

cleanup() {
    if [[ -n "${QEMU_PID:-}" ]] && kill -0 "$QEMU_PID" 2>/dev/null; then
        kill -TERM "$QEMU_PID" 2>/dev/null || true
        for _ in 1 2 3 4; do
            if ! kill -0 "$QEMU_PID" 2>/dev/null; then break; fi
            sleep 0.2
        done
        if kill -0 "$QEMU_PID" 2>/dev/null; then
            kill -KILL "$QEMU_PID" 2>/dev/null || true
        fi
        wait "$QEMU_PID" 2>/dev/null || true
    fi
}
trap cleanup EXIT INT TERM

"$QEMU" \
    -cdrom "$ISO" \
    -boot d \
    -smp "$SMP" \
    -display none \
    -serial file:"$LOG" \
    -no-reboot &
QEMU_PID=$!

START_TIME=$SECONDS
LAST_LINE=0
STATUS="RUNNING"

# Evaluate serial log for genuine test failures and kernel crashes.
# Negative test suites legitimately exercise:
# 1. Pre-validation rejections which log "reclaim_user pre-validation FAILED".
# 2. Destructive teardown fault injection which logs
#    "[REAPER] ERROR: address space corrupt during teardown (space quarantined)"
#    immediately following "AS: FAULT INJECTED during data frame free - space marked CORRUPT".
# find_fatal_failures suppresses this reaper error only when it occurs within the valid
# fault-injection window (resetting immediately upon use), ensuring any unexpected occurrences
# or unrelated reaper errors still trigger a test failure.
find_fatal_failures() {
    local log_file="$1"
    awk '
    BEGIN { fault_window = 0 }
    {
        if ($0 ~ /AS: FAULT INJECTED during data frame free - space marked CORRUPT/) {
            fault_window = 3;
            next;
        }

        if ($0 ~ /(\[PANIC\]|KERNEL PANIC|\[TEST\] ERROR|\[REAPER\] ERROR|SELF-TEST FAILED|self-test FAILED|setup FAILED|benchmark FAILED|BOOT TEST FAILED|RESULT -> FAIL|RESULT -> INVALID| -> STALE \(FAIL\)|\bFAIL\b)/) {
            if ($0 ~ /reclaim_user pre-validation FAILED/) {
                if (fault_window > 0) fault_window--;
                next;
            }
            if ($0 ~ /\[REAPER\] ERROR: address space corrupt during teardown \(space quarantined\)/ && fault_window > 0) {
                fault_window = 0;
                next;
            }
            print $0;
        }

        if (fault_window > 0) {
            fault_window--;
        }
    }
    ' "$log_file" 2>/dev/null
}

while [[ "$STATUS" == "RUNNING" ]]; do
    ELAPSED=$(( SECONDS - START_TIME ))

    # Stream newly written serial output lines
    if [[ -f "$LOG" ]]; then
        TOTAL_LINES=$(wc -l < "$LOG" 2>/dev/null || echo 0)
        if [[ "$TOTAL_LINES" -gt "$LAST_LINE" ]]; then
            sed -n "$((LAST_LINE + 1)),${TOTAL_LINES}p" "$LOG"
            LAST_LINE=$TOTAL_LINES
        fi
    fi

    # Check for genuine failures in the log
    if [[ -f "$LOG" ]]; then
        if find_fatal_failures "$LOG" | grep -q .; then
            STATUS="FAILED"
            break
        fi
    fi

    # Check for successful completion milestone
    if [[ -f "$LOG" ]]; then
        if [[ "$MODE" == "selftest" ]]; then
            if grep -Fq "[SMP] scheduler ready -> CPU1 may start" "$LOG" 2>/dev/null && \
               grep -Fq "[BENCH] ALL TESTS OK" "$LOG" 2>/dev/null && \
               grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC REAL RENDEZVOUS OK" "$LOG" 2>/dev/null && \
               grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC PARTNER EXIT OK" "$LOG" 2>/dev/null && \
               grep -Fq "[SCHED-CONCURRENT-SMP] RESULT -> ALL CONCURRENT TESTS OK" "$LOG" 2>/dev/null; then
                STATUS="PASSED"
                break
            fi
        else
            if grep -Fq "[SMP] scheduler ready -> CPU1 may start" "$LOG" 2>/dev/null && \
               grep -Fq "[BITEOS] self-test suite DISABLED (production init)" "$LOG" 2>/dev/null; then
                STATUS="PASSED"
                break
            fi
        fi
    fi

    # Check if QEMU exited unexpectedly
    if ! kill -0 "$QEMU_PID" 2>/dev/null; then
        sleep 0.2
        if [[ -f "$LOG" ]]; then
            TOTAL_LINES=$(wc -l < "$LOG" 2>/dev/null || echo 0)
            if [[ "$TOTAL_LINES" -gt "$LAST_LINE" ]]; then
                sed -n "$((LAST_LINE + 1)),${TOTAL_LINES}p" "$LOG"
                LAST_LINE=$TOTAL_LINES
            fi
        fi
        STATUS="CRASHED"
        break
    fi

    # Check timeout
    if [[ "$ELAPSED" -ge "$TIMEOUT" ]]; then
        STATUS="TIMEOUT"
        break
    fi

    sleep 0.25
done

cleanup
QEMU_PID=""

# Flush any final buffered lines
if [[ -f "$LOG" ]]; then
    TOTAL_LINES=$(wc -l < "$LOG" 2>/dev/null || echo 0)
    if [[ "$TOTAL_LINES" -gt "$LAST_LINE" ]]; then
        sed -n "$((LAST_LINE + 1)),${TOTAL_LINES}p" "$LOG"
        LAST_LINE=$TOTAL_LINES
    fi
fi

echo ""
echo "============================================================"
case "$STATUS" in
    PASSED)
        echo "[TEST-RUNNER] RESULT: PASS"
        echo "All completion milestones verified within ${ELAPSED}s."
        echo "Log saved at: $LOG"
        echo "============================================================"
        exit 0
        ;;
    FAILED)
        echo "[TEST-RUNNER] RESULT: FAIL"
        echo "Fatal failure marker detected in serial output:"
        find_fatal_failures "$LOG" || true
        echo "Log saved at: $LOG"
        echo "============================================================"
        exit 1
        ;;
    TIMEOUT)
        echo "[TEST-RUNNER] RESULT: TIMEOUT"
        echo "Kernel did not reach completion milestone within ${TIMEOUT}s."
        echo "Log saved at: $LOG"
        echo "============================================================"
        exit 1
        ;;
    CRASHED)
        echo "[TEST-RUNNER] RESULT: CRASHED"
        echo "QEMU process exited unexpectedly before test completion."
        echo "Log saved at: $LOG"
        echo "============================================================"
        exit 1
        ;;
esac

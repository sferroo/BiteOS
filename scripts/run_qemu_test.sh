#!/usr/bin/env bash
# ==============================================================================
# BiteOS QEMU Automated Test Runner
#
# Launches QEMU headlessly, streams and captures COM1 serial output,
# monitors for completion milestones and genuine failure markers, enforces
# a configurable execution timeout, supports QMP-based register inspection
# for negative boot verification, and cleanly terminates QEMU.
#
# Compatible with Ubuntu / Debian (WSL2) and GitHub Actions (ubuntu-latest).
# ==============================================================================

set -euo pipefail

ISO="MicroKernel.iso"
SMP="4"
TIMEOUT="45"
LOG="serial.log"
MODE="selftest"
QEMU="qemu-system-x86_64"
CPU=""
KERNEL="kernel.bin"
SKIP_REASON=""
MANDATORY=false

show_help() {
    cat << EOF
Usage: $0 [OPTIONS]

Options:
  --iso <path>       Path to bootable ISO (default: MicroKernel.iso)
  --smp <cores>      Number of SMP CPU cores (default: 4)
  --timeout <sec>    Maximum execution timeout in seconds (default: 45)
  --log <path>       Path to serial output log file (default: serial.log)
  --mode <mode>      Test mode: 'selftest', 'notest', 'negative-boot', 'ap-timeout' (default: selftest)
  --qemu <binary>    QEMU executable to invoke (default: qemu-system-x86_64)
  --cpu <flags>      CPU model or feature flags to pass to QEMU -cpu (e.g. qemu64,-lm)
  --kernel <path>    Path to kernel.bin for symbol resolution (default: kernel.bin)
  --mandatory        Enforce mandatory execution; exit 1 with error if skipped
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
        --cpu)
            CPU="$2"
            shift 2
            ;;
        --kernel)
            KERNEL="$2"
            shift 2
            ;;
        --mandatory)
            MANDATORY=true
            shift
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
if [[ -n "$CPU" ]]; then
    echo "  CPU:     $CPU"
fi
echo "  Timeout: ${TIMEOUT}s"
echo "  Log:     $LOG"
echo "============================================================"

QEMU_PID=""
QMP_SOCK=""
QEMU_DEBUG_LOG=""
QEMU_STDERR=""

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
    if [[ -n "${QMP_SOCK:-}" && -e "$QMP_SOCK" ]]; then
        rm -f "$QMP_SOCK"
    fi
    # Preserve diagnostic logs (QEMU_DEBUG_LOG, QEMU_STDERR) on failure, timeout, or crash for triage
    if [[ "${STATUS:-}" == "PASSED" ]]; then
        if [[ -n "${QEMU_DEBUG_LOG:-}" && -f "$QEMU_DEBUG_LOG" ]]; then
            rm -f "$QEMU_DEBUG_LOG"
        fi
        if [[ -n "${QEMU_STDERR:-}" && -f "$QEMU_STDERR" ]]; then
            rm -f "$QEMU_STDERR"
        fi
    else
        if [[ -n "${QEMU_DEBUG_LOG:-}" && -f "$QEMU_DEBUG_LOG" ]]; then
            echo "[TEST-RUNNER] Diagnostic debug log preserved: $QEMU_DEBUG_LOG" >&2
        fi
        if [[ -n "${QEMU_STDERR:-}" && -f "$QEMU_STDERR" && -s "$QEMU_STDERR" ]]; then
            echo "[TEST-RUNNER] Diagnostic stderr log preserved: $QEMU_STDERR" >&2
        fi
    fi
}
trap cleanup EXIT INT TERM

EXTRA_ARGS=()
if [[ -n "$CPU" ]]; then
    EXTRA_ARGS+=("-cpu" "$CPU")
fi

# ==============================================================================
# MODE: negative-boot (Deterministic Halt via QMP inspection)
# ==============================================================================
if [[ "$MODE" == "negative-boot" ]]; then
    if ! command -v python3 >/dev/null 2>&1; then
        echo "[TEST-RUNNER] Warning: python3 not found. Skipping QMP inspection." >&2
        STATUS="SKIPPED"
        SKIP_REASON="python3 required for QMP inspection but not available in PATH"
    else
        QMP_PORT=$(( 4440 + ($$ % 1000) ))
        QMP_ADDR="tcp:127.0.0.1:${QMP_PORT}"
        QEMU_DEBUG_LOG="qemu-debug-$$.log"
        QEMU_STDERR="qemu-stderr-$$.log"
        rm -f "$QEMU_DEBUG_LOG" "$QEMU_STDERR"

        # Launch QEMU with QMP socket, no-reboot, and cpu_reset debug logging
        "$QEMU" \
            -cdrom "$ISO" \
            -boot d \
            -smp "$SMP" \
            "${EXTRA_ARGS[@]}" \
            -display none \
            -serial file:"$LOG" \
            -no-reboot \
            -d cpu_reset,guest_errors \
            -D "$QEMU_DEBUG_LOG" \
            -qmp "${QMP_ADDR},server,nowait" \
            2>"$QEMU_STDERR" &
        QEMU_PID=$!

        sleep 0.6

        # Check if QEMU died immediately because the CPU model was unsupported
        if ! kill -0 "$QEMU_PID" 2>/dev/null; then
            ERR_MSG=$(cat "$QEMU_STDERR" 2>/dev/null || true)
            if echo "$ERR_MSG" | grep -Ei "(unable to find CPU|can't apply global|not supported|invalid cpu)" >/dev/null 2>&1; then
                STATUS="SKIPPED"
                SKIP_REASON="CPU option '$CPU' not supported by this QEMU binary: $ERR_MSG"
            else
                # Check if it triple-faulted before QMP connected
                DEBUG_MSG=$(cat "$QEMU_DEBUG_LOG" 2>/dev/null || true)
                if echo "$DEBUG_MSG" | grep -Ei "(Triple fault|Guest reset by cpu)" >/dev/null 2>&1; then
                    echo "[TEST-RUNNER] FATAL: Triple fault or guest reset detected instead of deterministic halt!" >&2
                    STATUS="FAILED"
                else
                    echo "[TEST-RUNNER] QEMU died unexpectedly on negative boot: $ERR_MSG" >&2
                    STATUS="CRASHED"
                fi
            fi
        else
            # QEMU is running: invoke python QMP inspector to verify CPU halted at boot_unsupported
            SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
            QMP_SCRIPT="${SCRIPT_DIR}/qmp_check.py"

            set +e
            python3 "$QMP_SCRIPT" --qmp "$QMP_ADDR" --kernel "$KERNEL" --symbol "boot_unsupported" --timeout 6
            QMP_RC=$?
            set -e

            if [[ "$QMP_RC" -eq 0 ]]; then
                # Assert no guest reset / triple fault occurred
                DEBUG_MSG=$(cat "$QEMU_DEBUG_LOG" 2>/dev/null || true)
                if echo "$DEBUG_MSG" | grep -Ei "(Triple fault|Guest reset by cpu)" >/dev/null 2>&1; then
                    echo "[TEST-RUNNER] FATAL: Guest reset was recorded in debug log despite halting!" >&2
                    STATUS="FAILED"
                else
                    STATUS="PASSED"
                fi
            elif [[ "$QMP_RC" -eq 2 ]]; then
                STATUS="SKIPPED"
                SKIP_REASON="QMP validation script signaled SKIPPED"
            else
                STATUS="FAILED"
            fi
        fi
    fi

    cleanup
    QEMU_PID=""

    echo ""
    echo "============================================================"
    case "$STATUS" in
        PASSED)
            echo "[TEST-RUNNER] RESULT: PASS"
            echo "CPU deterministic halt verified at boot_unsupported without triple fault."
            echo "============================================================"
            exit 0
            ;;
        SKIPPED)
            if [[ "$MANDATORY" == "true" ]]; then
                echo "[TEST-RUNNER] RESULT: SKIPPED (MANDATORY TEST FAILED)"
                echo "[TEST-RUNNER] ERROR: Mandatory negative check cannot be skipped: $SKIP_REASON" >&2
                echo "============================================================"
                exit 1
            else
                echo "[TEST-RUNNER] RESULT: SKIPPED ($SKIP_REASON)"
                echo "============================================================"
                exit 77
            fi
            ;;
        FAILED)
            echo "[TEST-RUNNER] RESULT: FAIL"
            echo "Negative boot check failed to verify deterministic halt."
            echo "============================================================"
            exit 1
            ;;
        *)
            echo "[TEST-RUNNER] RESULT: $STATUS"
            echo "============================================================"
            exit 1
            ;;
    esac
fi

# ==============================================================================
# STANDARD TEST EXECUTION (selftest, notest, ap-timeout)
# ==============================================================================

"$QEMU" \
    -cdrom "$ISO" \
    -boot d \
    -smp "$SMP" \
    "${EXTRA_ARGS[@]}" \
    -display none \
    -serial file:"$LOG" \
    -no-reboot &
QEMU_PID=$!

START_TIME=$SECONDS
LAST_LINE=0
STATUS="RUNNING"

# Evaluate serial log for genuine test failures and kernel crashes.
find_fatal_failures() {
    local log_file="$1"
    awk -v mode="$MODE" '
    BEGIN { fault_window = 0 }
    {
        if ($0 ~ /AS: FAULT INJECTED during data frame free - space marked CORRUPT/) {
            fault_window = 3;
            next;
        }

        # In ap-timeout mode, "[SMP] initialization FAILED" is the expected fail-stop outcome
        if (mode == "ap-timeout" && $0 ~ /\[SMP\] initialization FAILED/) {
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

    # Check for successful completion milestone based on MODE and SMP topology
    if [[ -f "$LOG" ]]; then
        if [[ "$MODE" == "selftest" ]]; then
            if [[ "$SMP" -eq 1 ]]; then
                # SMP=1: Multi-CPU tests are legitimately skipped; verify skip markers and core pass markers
                if grep -Fq "[SMP] no AP candidate" "$LOG" 2>/dev/null && \
                   grep -Fq "[TLB-SEED] SKIPPED: no CPU1" "$LOG" 2>/dev/null && \
                   grep -Fq "[SCHED-AFFINITY] SKIPPED: need >=2 online CPUs" "$LOG" 2>/dev/null && \
                   grep -Fq "[SCHED-MIGRATE] SKIPPED: need >=3 online CPUs" "$LOG" 2>/dev/null && \
                   grep -Fq "[SCHED-SMP-STRESS] SKIPPED: need >=4 online CPUs" "$LOG" 2>/dev/null && \
                   grep -Fq "[BITEOS-INTEGRATED] SKIPPED: need >=4 online CPUs" "$LOG" 2>/dev/null && \
                   grep -Fq "[BENCH] ALL TESTS OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC REAL RENDEZVOUS OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC PARTNER EXIT OK" "$LOG" 2>/dev/null; then
                    STATUS="PASSED"
                    break
                fi
            elif [[ "$SMP" -lt 4 ]]; then
                # SMP=2 or SMP=3: Tests requiring >=4 CPUs are skipped; affinity must pass
                if grep -Fq "[SMP] all APs started" "$LOG" 2>/dev/null && \
                   grep -Fq "[SCHED-AFFINITY] RESULT -> AFFINITY ENFORCED OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[SCHED-SMP-STRESS] SKIPPED: need >=4 online CPUs" "$LOG" 2>/dev/null && \
                   grep -Fq "[BITEOS-INTEGRATED] SKIPPED: need >=4 online CPUs" "$LOG" 2>/dev/null && \
                   grep -Fq "[BENCH] ALL TESTS OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC REAL RENDEZVOUS OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC PARTNER EXIT OK" "$LOG" 2>/dev/null; then
                    STATUS="PASSED"
                    break
                fi
            else
                # SMP >= 4: Full concurrent SMP suite must execute and pass
                if grep -Fq "[SMP] scheduler ready -> CPU1 may start" "$LOG" 2>/dev/null && \
                   grep -Fq "[BENCH] ALL TESTS OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC REAL RENDEZVOUS OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[IPC-RENDEZVOUS] RESULT -> IPC PARTNER EXIT OK" "$LOG" 2>/dev/null && \
                   grep -Fq "[SCHED-CONCURRENT-SMP] RESULT -> ALL CONCURRENT TESTS OK" "$LOG" 2>/dev/null; then
                    STATUS="PASSED"
                    break
                fi
            fi
        elif [[ "$MODE" == "notest" ]]; then
            if grep -Fq "[BITEOS] self-test suite DISABLED (production init)" "$LOG" 2>/dev/null && \
               (grep -Fq "[SMP] all APs started" "$LOG" 2>/dev/null || grep -Fq "[SMP] no AP candidate" "$LOG" 2>/dev/null); then
                STATUS="PASSED"
                break
            fi
        elif [[ "$MODE" == "ap-timeout" ]]; then
            # Verify AP timeout error sequence AND verify negative invariant (no successful AP startup)
            if grep -Fq "[SMP] FAULT INJECTED: suppressing AP startup" "$LOG" 2>/dev/null && \
               grep -Fq "[SMP] AP ONLINE timeout" "$LOG" 2>/dev/null && \
               grep -Fq "[SMP] initialization FAILED" "$LOG" 2>/dev/null; then
                if grep -Fq "[SMP] all APs started" "$LOG" 2>/dev/null || \
                   grep -Fq "[SMP] scheduler ready -> CPU1 may start" "$LOG" 2>/dev/null; then
                    echo "[TEST-RUNNER] ERROR: AP timeout test leaked successful AP startup markers!" >&2
                    STATUS="FAILED"
                else
                    STATUS="PASSED"
                fi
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
    SKIPPED)
        if [[ "$MANDATORY" == "true" ]]; then
            echo "[TEST-RUNNER] RESULT: SKIPPED (MANDATORY TEST FAILED)"
            echo "[TEST-RUNNER] ERROR: Mandatory check was not executed: $SKIP_REASON" >&2
            echo "============================================================"
            exit 1
        else
            echo "[TEST-RUNNER] RESULT: SKIPPED ($SKIP_REASON)"
            echo "============================================================"
            exit 77
        fi
        ;;
    *)
        echo "[TEST-RUNNER] RESULT: $STATUS"
        echo "============================================================"
        exit 1
        ;;
esac

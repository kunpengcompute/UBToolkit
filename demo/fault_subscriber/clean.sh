#!/usr/bin/env bash
set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TASK_NAME="fault_subscriber"
BIN_PATH="/usr/bin/fault_subscriber"
MOD_DIR="/etc/sysSentry/tasks"
MOD_FILE="${MOD_DIR}/${TASK_NAME}.mod"
LOG_FILE="/var/log/sysSentry/fault_subscriber_events.log"

BUILD_ONLY=0
CLEAN_LOG=0

usage() {
    cat <<EOF
Usage: $(basename "$0") [--build-only] [--logs]

  --build-only   only remove build artifacts (make clean)
  --logs         also remove ${LOG_FILE}
EOF
}

for arg in "$@"; do
    case "$arg" in
        --build-only) BUILD_ONLY=1 ;;
        --logs) CLEAN_LOG=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $arg" >&2; usage; exit 1 ;;
    esac
done

is_root=0
if [ "$(id -u)" -eq 0 ]; then
    is_root=1
fi

if [ "$BUILD_ONLY" -ne 1 ]; then
    if [ "$is_root" -ne 1 ]; then
        echo "not root: skip plugin, binary and log cleanup" >&2
    else
        if command -v sentryctl >/dev/null 2>&1; then
            sentryctl stop "$TASK_NAME" >/dev/null 2>&1 || true
        fi

        rm -f "$MOD_FILE" "${MOD_FILE}.bak"
        rm -f "$BIN_PATH"

        if [ "$CLEAN_LOG" -eq 1 ]; then
            rm -f "$LOG_FILE"
        fi
    fi
fi

if [ -f "$SCRIPT_DIR/Makefile" ]; then
    make -C "$SCRIPT_DIR" clean >/dev/null 2>&1 || true
fi

echo "cleanup done"

if [ "$is_root" -eq 1 ] && command -v sentryctl >/dev/null 2>&1; then
    if sentryctl list 2>/dev/null | grep -q "$TASK_NAME"; then
        echo "note: '$TASK_NAME' is still listed, run: systemctl restart sysSentry"
    fi
fi

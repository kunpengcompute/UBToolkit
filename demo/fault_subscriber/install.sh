#!/usr/bin/env bash
set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TASK_NAME="fault_subscriber"
BIN_PATH="/usr/bin/fault_subscriber"
MOD_DIR="/etc/sysSentry/tasks"
MOD_FILE="${MOD_DIR}/${TASK_NAME}.mod"

MODE="blocking"
ACTION="install"
NO_BUILD=0

usage() {
    cat <<EOF
Usage: $(basename "$0") [blocking|callback] [--uninstall] [--no-build]

  blocking       install fault_subscriber_blocking (default)
  callback       install fault_subscriber_callback
  --uninstall    stop and remove the sysSentry task
  --no-build     skip 'make', use an already built binary
EOF
}

for arg in "$@"; do
    case "$arg" in
        blocking|callback) MODE="$arg" ;;
        --uninstall) ACTION="uninstall" ;;
        --no-build) NO_BUILD=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $arg" >&2; usage; exit 1 ;;
    esac
done

if [ "$(id -u)" -ne 0 ]; then
    echo "must run as root" >&2
    exit 1
fi

if [ "$ACTION" = "uninstall" ]; then
    sentryctl stop "$TASK_NAME" >/dev/null 2>&1 || true
    rm -f "$MOD_FILE" "$BIN_PATH"
    echo "removed sysSentry task '$TASK_NAME'"
    echo "if it is still listed, run: systemctl restart sysSentry"
    exit 0
fi

case "$MODE" in
    blocking) BIN_SRC="${SCRIPT_DIR}/fault_subscriber_blocking" ;;
    callback) BIN_SRC="${SCRIPT_DIR}/fault_subscriber_callback" ;;
esac

if [ "$NO_BUILD" -ne 1 ]; then
    make -C "$SCRIPT_DIR"
fi

if [ ! -x "$BIN_SRC" ]; then
    echo "binary not found: $BIN_SRC (run make first)" >&2
    exit 1
fi

if command -v sentryctl >/dev/null 2>&1; then
    sentryctl stop "$TASK_NAME" >/dev/null 2>&1 || true
fi

install -m 0755 "$BIN_SRC" "$BIN_PATH"
mkdir -p "$MOD_DIR"

if [ -f "$MOD_FILE" ]; then
    cp -f "$MOD_FILE" "${MOD_FILE}.bak"
fi

cat > "$MOD_FILE" <<EOF
[common]
enabled=yes
task_start=${BIN_PATH}
task_stop=kill \$pid
type=period
interval=10
onstart=no
conflict=down
EOF

sentryctl reload "$TASK_NAME"
sentryctl start "$TASK_NAME"

echo "installed '$TASK_NAME' (${MODE}) from ${BIN_SRC}"
sentryctl list | grep "$TASK_NAME" || true

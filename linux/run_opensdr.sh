#!/usr/bin/env bash
set -u

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$DIR"

if [ ! -f "$DIR/opensdr.conf" ] && [ -f "$DIR/opensdr.conf.example" ]; then
    cp "$DIR/opensdr.conf.example" "$DIR/opensdr.conf"
fi

CHILD_PID=""

cleanup() {
    if [ -n "$CHILD_PID" ] && kill -0 "$CHILD_PID" 2>/dev/null; then
        kill -TERM "$CHILD_PID" 2>/dev/null || true
        wait "$CHILD_PID" 2>/dev/null || true
    fi
    exit 0
}
trap cleanup INT TERM

load_conf() {
    local conf_file="$1"
    [ -f "$conf_file" ] || return 0
    while IFS= read -r raw_line || [ -n "$raw_line" ]; do
        # Strip CR and comments
        local line="${raw_line%$'\r'}"
        line="${line%%#*}"
        # Trim leading/trailing spaces
        line="$(printf '%s' "$line" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
        [ -z "$line" ] && continue
        case "$line" in
            *=*)
                local k="${line%%=*}"
                local v="${line#*=}"
                k="$(printf '%s' "$k" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
                v="$(printf '%s' "$v" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
                if [[ "$k" =~ ^[A-Za-z_][A-Za-z0-9_]*$ ]]; then
                    export "$k=$v"
                fi
                ;;
        esac
    done < "$conf_file"
}

while true; do
    # Safe binary hot-swap if updated while running
    if [ -f "$DIR/websdr_new.bin" ]; then
        echo "[OpenSDR] Applying staged update websdr_new.bin..."
        mv -f "$DIR/websdr_new.bin" "$DIR/websdr.bin"
        chmod +x "$DIR/websdr.bin"
    fi

    if [ ! -x "$DIR/websdr.bin" ]; then
        echo "[OpenSDR] ERROR: websdr.bin not found or not executable in $DIR"
        exit 1
    fi

    # Reload opensdr.conf on every start / Admin Restart
    if [ -f "$DIR/opensdr.conf" ]; then
        load_conf "$DIR/opensdr.conf"
    elif [ -f "$DIR/svo888.conf" ]; then
        load_conf "$DIR/svo888.conf"
    fi

    PORT="${WEBSDR_HARNESS_PORT:-8073}"
    echo "============================================================"
    echo "  OpenSDR Linux Server"
    echo "  Web UI:  http://localhost:${PORT}/"
    echo "  Admin:   http://localhost:${PORT}/admin"
    echo "  Config:  $DIR/opensdr.conf"
    echo "============================================================"

    "$DIR/websdr.bin" "$@" &
    CHILD_PID=$!
    wait "$CHILD_PID"
    RC=$?
    CHILD_PID=""

    if [ "$RC" -eq 42 ]; then
        echo ""
        echo "[OpenSDR] Restart requested from /admin — reloading opensdr.conf..."
        sleep 1
        continue
    fi

    echo "[OpenSDR] Server exited with code $RC."
    exit "$RC"
done

#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARCH="$(uname -m)"
BUILD_DIR="${OPENSDR_BUILD_DIR:-$REPO_DIR/build-linux}"
DIST_DIR="${OPENSDR_DIST_DIR:-$REPO_DIR/dist-linux}"
OUT_TAR="${OPENSDR_OUT_TAR:-$REPO_DIR/OpenSDR-linux-${ARCH}.tar.gz}"
JOBS="$(nproc 2>/dev/null || echo 4)"

echo "============================================================"
echo "  OpenSDR Linux Build (${ARCH})"
echo "  Source: $REPO_DIR"
echo "  Build:  $BUILD_DIR"
echo "  Dist:   $DIST_DIR"
echo "============================================================"

CMAKE_EXTRA_ARGS=()
if [ -n "${SDRPLAY_INC_DIR:-}" ]; then
    CMAKE_EXTRA_ARGS+=("-DSDRPLAY_INC_DIR=${SDRPLAY_INC_DIR}")
fi

cmake -S "$REPO_DIR" -B "$BUILD_DIR" \
    -DNATIVE_HARNESS=ON \
    -DCMAKE_BUILD_TYPE=Release \
    "${CMAKE_EXTRA_ARGS[@]}"

cmake --build "$BUILD_DIR" --target websdr.bin --parallel "$JOBS"
if cmake --build "$BUILD_DIR" --target acarsdec --parallel "$JOBS" 2>/dev/null; then
    HAVE_ACARS=1
else
    HAVE_ACARS=0
fi

echo ""
echo "[OpenSDR] Packaging clean release into $DIST_DIR ..."
rm -rf "$DIST_DIR"
mkdir -p "$DIST_DIR/config/samples"

cp "$BUILD_DIR/websdr.bin" "$DIST_DIR/websdr.bin"
chmod +x "$DIST_DIR/websdr.bin"
if [ "$HAVE_ACARS" -eq 1 ] && [ -f "$BUILD_DIR/acarsdec" ]; then
    cp "$BUILD_DIR/acarsdec" "$DIST_DIR/acarsdec"
    chmod +x "$DIST_DIR/acarsdec"
fi

# Factory-clean config from unix_env/kiwi.config
for f in "$REPO_DIR"/unix_env/kiwi.config/*; do
    [ -f "$f" ] || continue
    base="$(basename "$f")"
    dest="${base#dist.}"
    cp "$f" "$DIST_DIR/config/$dest"
done
if [ -d "$REPO_DIR/unix_env/kiwi.config/samples" ]; then
    cp -rL "$REPO_DIR/unix_env/kiwi.config/samples/." "$DIST_DIR/config/samples/" 2>/dev/null || true
fi

# Launcher, config template, FX3 firmware, udev rules, systemd unit, README
cp "$REPO_DIR/linux/run_opensdr.sh" "$DIST_DIR/run_opensdr.sh"
chmod +x "$DIST_DIR/run_opensdr.sh"
cp "$REPO_DIR/linux/99-opensdr.rules" "$DIST_DIR/99-opensdr.rules"
cp "$REPO_DIR/linux/opensdr.service" "$DIST_DIR/opensdr.service"
cp "$REPO_DIR/win32/dist/opensdr.conf.example" "$DIST_DIR/opensdr.conf"
cp "$REPO_DIR/win32/dist/opensdr.conf.example" "$DIST_DIR/opensdr.conf.example"
if [ -f "$REPO_DIR/win32/dist/SDDC_FX3.img" ]; then
    cp "$REPO_DIR/win32/dist/SDDC_FX3.img" "$DIST_DIR/SDDC_FX3.img"
fi
cp "$REPO_DIR/README.md" "$DIST_DIR/README.md"

# Ensure LF line endings on shell scripts
sed -i 's/\r$//' "$DIST_DIR/run_opensdr.sh" "$DIST_DIR/opensdr.conf" "$DIST_DIR/opensdr.conf.example" \
    "$DIST_DIR/99-opensdr.rules" "$DIST_DIR/opensdr.service"

tar -C "$DIST_DIR" -czf "$OUT_TAR" .
ls -lh "$OUT_TAR"
echo "[OK] Built $OUT_TAR"

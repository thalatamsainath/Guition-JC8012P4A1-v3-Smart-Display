#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0
# Build the Guition hub C6 co-processor image (ESP-Hosted Wi-Fi + BLE + OpenThread RCP) and copy it to
# esphome/firmware/ for the esp32_hosted embedded update. The image is not in git: run this before the
# first panel build.
#
# Reproducible: the same source, ESP-IDF commit (IDF_COMMIT) and component lock (dependencies.lock) give the
# same bytes, and the result is checked against image.sha256.
#
#   tools/c6_thread_rcp/build.sh               build (IDF_PATH defaults to ~/esp/esp-idf-master)
#   tools/c6_thread_rcp/build.sh --setup-idf   first clone ESP-IDF at IDF_COMMIT into IDF_PATH and install
#                                              its esp32c6 tools
#   tools/c6_thread_rcp/build.sh --update-sha  accept a new image hash (after changing the source on purpose)
#
# Needs ESP-IDF master: the OpenThread custom transport (CONFIG_OPENTHREAD_RCP_CUSTOM) is in no release yet.
# That ESP-IDF needs Python 3.11+; when python3 is older, a newer python3.x on PATH or ESPHome Builder's
# Python is used instead.
set -euo pipefail

IDF_COMMIT=c5e77756710dae3ffa794b3c55698470e3c7d686
IDF_REPO=https://github.com/espressif/esp-idf.git
# Smallest update slot of an ESP32-C6 co-processor (one that shipped with esp_hosted 2.x): 1536 KB
SLOT_LIMIT=1572864

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf-master}"
OUT="$REPO/esphome/firmware/guition_c6_thread_rcp.bin"
SHA_FILE="$HERE/image.sha256"

SETUP_IDF=0
UPDATE_SHA=0
for arg in "$@"; do
  case "$arg" in
    --setup-idf) SETUP_IDF=1 ;;
    --update-sha) UPDATE_SHA=1 ;;
    *) echo "Unknown option: $arg" >&2; exit 2 ;;
  esac
done

die() { echo "error: $*" >&2; exit 1; }

# ── Python 3.11+ ──
python_ok() { "$1" -c 'import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)' 2>/dev/null; }
PY_SHIM=""
if ! python_ok python3; then
  PY=""
  for c in python3.14 python3.13 python3.12 python3.11 \
           "$HOME/Library/Application Support/io.esphome.builder/python/bin/python3"; do
    if command -v "$c" > /dev/null 2>&1 && python_ok "$c"; then PY="$(command -v "$c")"; break; fi
  done
  [ -n "$PY" ] || die "ESP-IDF master needs Python 3.11 or newer; install one (python3.11+ on PATH)"
  PY_SHIM="$(mktemp -d)"
  trap 'rm -rf "$PY_SHIM"' EXIT
  ln -s "$PY" "$PY_SHIM/python3"
  ln -s "$PY" "$PY_SHIM/python"
  export PATH="$PY_SHIM:$PATH"
fi
echo "Python: $(python3 --version) ($(command -v python3))"

# ── ESP-IDF at IDF_COMMIT ──
if [ "$SETUP_IDF" = 1 ]; then
  if [ ! -d "$IDF_PATH/.git" ]; then
    git clone "$IDF_REPO" "$IDF_PATH"
  fi
  git -C "$IDF_PATH" fetch origin "$IDF_COMMIT"
  git -C "$IDF_PATH" checkout --detach "$IDF_COMMIT"
  git -C "$IDF_PATH" submodule update --init --recursive
  "$IDF_PATH/install.sh" esp32c6
fi
[ -d "$IDF_PATH/.git" ] || die "no ESP-IDF at $IDF_PATH (set IDF_PATH, or run with --setup-idf)"
HEAD_COMMIT="$(git -C "$IDF_PATH" rev-parse HEAD)"
[ "$HEAD_COMMIT" = "$IDF_COMMIT" ] ||
  die "ESP-IDF at $IDF_PATH is at ${HEAD_COMMIT:0:12}, this image is built with ${IDF_COMMIT:0:12} (run with --setup-idf)"
[ -z "$(git -C "$IDF_PATH" status --porcelain --untracked-files=no)" ] ||
  die "ESP-IDF at $IDF_PATH has local changes"
if git -C "$IDF_PATH" submodule status --recursive | grep -q '^[-+U]'; then
  die "ESP-IDF submodules are not at the recorded commits (git -C $IDF_PATH submodule update --init --recursive)"
fi
echo "ESP-IDF: ${IDF_COMMIT:0:12} at $IDF_PATH"

# OpenThread's version string carries a CMake timestamp; pin it to the ESP-IDF commit time (CMake honours
# SOURCE_DATE_EPOCH), the rest of the image is made path- and date-free by CONFIG_APP_REPRODUCIBLE_BUILD
SOURCE_DATE_EPOCH="$(git -C "$IDF_PATH" log -1 --format=%ct "$IDF_COMMIT")"
export SOURCE_DATE_EPOCH

# shellcheck disable=SC1091
. "$IDF_PATH/export.sh" > /dev/null
cd "$HERE"
# From scratch: a leftover sdkconfig would win over sdkconfig.defaults
rm -rf build sdkconfig sdkconfig.old
idf.py set-target esp32c6
idf.py build

# The component manager rewrites dependencies.lock when it resolves anything new
if ! git -C "$REPO" diff --quiet -- "$HERE/dependencies.lock"; then
  die "dependencies.lock changed during the build (components resolved differently); see git diff"
fi

BIN="$HERE/build/guition_c6_thread_rcp.bin"
SIZE=$(stat -f %z "$BIN" 2>/dev/null || stat -c %s "$BIN")
# esp_app_desc_t.version is 0x30 bytes into the image; ESPHome compares it with the version the C6 reports
VERSION=$(dd if="$BIN" bs=1 skip=48 count=32 2>/dev/null | tr -d '\0')
if command -v shasum >/dev/null 2>&1; then
  SHA=$(shasum -a 256 "$BIN" | cut -d' ' -f1)
elif command -v sha256sum >/dev/null 2>&1; then
  SHA=$(sha256sum "$BIN" | cut -d' ' -f1)
else
  die "neither shasum nor sha256sum is installed"
fi
echo "Image: $SIZE bytes, slot: $SLOT_LIMIT bytes, free: $((SLOT_LIMIT - SIZE)) bytes, version: $VERSION"
echo "SHA-256: $SHA"
[ "$SIZE" -le "$SLOT_LIMIT" ] || die "image does not fit the update slot"
[ "$VERSION" = "$(cat "$HERE/version.txt")" ] || die "image version does not match version.txt"

if [ "$UPDATE_SHA" = 1 ] || [ ! -f "$SHA_FILE" ]; then
  echo "$SHA" > "$SHA_FILE"
  echo "Recorded the hash in ${SHA_FILE#"$REPO"/}"
elif [ "$SHA" != "$(cat "$SHA_FILE")" ]; then
  die "image hash differs from ${SHA_FILE#"$REPO"/} ($(cat "$SHA_FILE")); if the source changed on purpose, run with --update-sha"
fi

mkdir -p "$(dirname "$OUT")"
cp "$BIN" "$OUT"
echo "Copied to ${OUT#"$REPO"/}"

# The panel's update.esp32_hosted pins the image hash; ESPHome refuses to build when it differs
HW_YAML="$REPO/esphome/packages/hardware_jc8012p4a1_v3.yaml"
if [ -f "$HW_YAML" ] && ! grep -Eq "^[[:space:]]*sha256:[[:space:]]*['\"]?${SHA}['\"]?([[:space:]]|$)" "$HW_YAML"; then
  echo "warning: set sha256: $SHA under update.esp32_hosted in ${HW_YAML#"$REPO"/}" >&2
fi

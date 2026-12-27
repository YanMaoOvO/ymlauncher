#!/usr/bin/env bash
# Build the T10 port inside the Ubuntu VM.
# The toolchain is the sunxi OpenWrt musl GCC 6.4.1 found in the existing VM.
# Nothing is installed and no host/Windows environment variable is required.
set -euo pipefail

cd "$(dirname "$0")"

TOOLCHAIN="${T10_TOOLCHAIN:-/home/ain/toolchain-sunxi-musl/toolchain}"
CROSS="$TOOLCHAIN/bin/arm-openwrt-linux-muslgnueabi-"

if [ ! -x "${CROSS}gcc" ]; then
    echo "error: target cross compiler not found: ${CROSS}gcc" >&2
    echo "Set T10_TOOLCHAIN only inside this shell if your SDK is elsewhere." >&2
    exit 1
fi

export STAGING_DIR="$TOOLCHAIN/bin"
export CC="${CROSS}gcc"
export CXX="${CROSS}g++"
export AR="${CROSS}ar"
export RANLIB="${CROSS}ranlib"
export STRIP="${CROSS}strip"

if [ "${1:-}" = "clean" ]; then
    make clean
    exit 0
fi

make -j"$(nproc)"
file demo
"${CROSS}readelf" -h demo | grep -E 'Class:|Machine:|Flags:' || true

# Tiny standalone supervisor (no LVGL dependency).
"${CC}" -Os -Wall -Wextra -Werror -s -o ymd supervisor/ymd.c
file ymd
"${CROSS}readelf" -h ymd | grep -E 'Class:|Machine:|Flags:' || true

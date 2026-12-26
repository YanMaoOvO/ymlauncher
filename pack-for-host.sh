#!/usr/bin/env bash
# Run inside Ubuntu after build.sh.  Copy only deployable files to the shared
# folder; the Windows side never writes into the VM build tree.
set -euo pipefail

cd "$(dirname "$0")"
OUT="${1:-/usr/win_share/lvgl-port-release}"
TOOLCHAIN="${T10_TOOLCHAIN:-$HOME/toolchain-sunxi-musl/toolchain}"
READELF="$TOOLCHAIN/bin/arm-openwrt-linux-muslgnueabi-readelf"

if [ "$OUT" = "/" ] || [ -z "$OUT" ]; then
    echo "refusing unsafe output path" >&2
    exit 1
fi
if [ ! -x ./demo ]; then
    echo "demo not built; run ./build.sh first" >&2
    exit 1
fi

rm -rf "$OUT"
mkdir -p "$OUT/lib" "$OUT/res"
cp ./demo "$OUT/demo"
cp ./device/run-demo.sh "$OUT/run-demo.sh"
cp -a ./res/. "$OUT/res/"

# The linker references versioned sonames, while the upstream lib/ directory
# stores most files as plain libNAME.so. Export them under their real SONAMEs.
for f in ./lib/lib*.so; do
    soname=$("$READELF" -d "$f" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p' | head -n 1)
    if [ -z "$soname" ]; then
        echo "missing SONAME: $f" >&2
        exit 1
    fi
    cp "$f" "$OUT/lib/$soname"
done

(cd "$OUT" && sha256sum demo run-demo.sh res/font.ttf lib/* > SHA256SUMS.txt)
echo "release written to $OUT"
ls -l "$OUT" "$OUT/lib"

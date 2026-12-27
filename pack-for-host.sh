#!/usr/bin/env bash
# Run inside Ubuntu after build.sh.  Copy only deployable files to the shared
# folder; the Windows side never writes into the VM build tree.
set -euo pipefail

cd "$(dirname "$0")"
OUT="${1:-/usr/win_share/lvgl-port-release}"
TOOLCHAIN="${T10_TOOLCHAIN:-/home/ain/toolchain-sunxi-musl/toolchain}"
READELF="$TOOLCHAIN/bin/arm-openwrt-linux-muslgnueabi-readelf"

if [ "$OUT" = "/" ] || [ -z "$OUT" ]; then
    echo "refusing unsafe output path" >&2
    exit 1
fi
if [ ! -x ./demo ] || [ ! -x ./ymd ]; then
    echo "demo/ymd not built; run ./build.sh first" >&2
    exit 1
fi

rm -rf "$OUT"
mkdir -p "$OUT/lib" "$OUT/res" "$OUT/runtime" "$OUT/host" "$OUT/docs"
cp ./demo "$OUT/demo"
cp ./ymd "$OUT/ymd"
cp ./device/run-demo.sh "$OUT/run-demo.sh"
cp ./device/ctl.sh "$OUT/runtime/ctl.sh"
cp ./supervisor/run_before.sh "$OUT/runtime/run_before.sh"
cp ./host/deploy.ps1 ./host/restore-stock.ps1 ./host/toggle.ps1 "$OUT/host/"
cp ./README_T10_PORT.md ./docs/AUTOSTART_T10.md "$OUT/docs/"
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

(cd "$OUT" && sha256sum demo ymd run-demo.sh runtime/ctl.sh runtime/run_before.sh host/*.ps1 docs/*.md res/font.ttf lib/* > SHA256SUMS.txt)
echo "release written to $OUT"
ls -l "$OUT" "$OUT/lib"

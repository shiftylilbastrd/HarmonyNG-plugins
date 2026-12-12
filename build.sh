#!/bin/bash
# Cross-compile and package mantelmount-udp for the Hub (MIPS32 big-endian uClibc).
#   PLATFORM=v4|v4-time64  TOOLCHAIN_BIN=<bootlin bin dir>  COMMON=<dir with plugin.h>  ./build.sh
# Mirrors upstream build_plugins.sh: the toolchain's C library decides the platform, the
# manifest gets "platform" only in the archive, archives are reproducible.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
PLATFORM="${PLATFORM:-v4-time64}"
COMMON="${COMMON:-$HERE/upstream/common}"
[ -n "${TOOLCHAIN_BIN:-}" ] && export PATH="$TOOLCHAIN_BIN:$PATH"
CC=mips-buildroot-linux-uclibc-gcc
if printf '#include <features.h>\n' | $CC -dM -E -x c - 2>/dev/null | grep -q '__UCLIBC_USE_TIME64__'; then
    CC_PLATFORM=v4-time64
else
    CC_PLATFORM=v4
fi
[ "$CC_PLATFORM" = "$PLATFORM" ] || { echo "[!] toolchain builds $CC_PLATFORM, not $PLATFORM" >&2; exit 1; }
SUFFIX=""; [ "$PLATFORM" = v4 ] || SUFFIX="-$PLATFORM"
for P in mantelmount-udp sonos-upnp xbox-power; do
    B=${P//-/_}
    STAGE="$HERE/build/$PLATFORM/$P"
    rm -rf "$STAGE"; mkdir -p "$STAGE/bin" "$HERE/dist"
    $CC -Wall -Os -s -ffunction-sections -fdata-sections -Wl,--gc-sections -I "$COMMON" \
        "$HERE/$P/$B.c" -o "$STAGE/bin/$B"
    python3 -c 'import json,sys; m=json.load(open(sys.argv[1])); m["platform"]=sys.argv[3]; open(sys.argv[2],"w",newline="\n").write(json.dumps(m,indent=2,ensure_ascii=False)+"\n")' \
        "$HERE/$P/manifest.json" "$STAGE/manifest.json" "$PLATFORM"
    tar --sort=name --mtime='@0' --owner=0 --group=0 --numeric-owner --mode='u+rwX,go+rX,go-w' \
        -cf - -C "$STAGE" manifest.json bin/ | gzip -n -9 > "$HERE/dist/$P-plugin$SUFFIX.tar.gz"
    file "$STAGE/bin/$B"
    ls -l "$HERE/dist/$P-plugin$SUFFIX.tar.gz"
done

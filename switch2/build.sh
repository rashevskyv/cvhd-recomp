#!/bin/bash
# Builds the Switch 2 NRO (homebrew under kaiHEN) in WSL. Same layout as switch/build.sh: sources /root/cvhd/src, SDK
# /root/cvhd/rexglue-sdk, codegen output generated/default from the Linux step. No NVK and no deko3d shaders: the
# renderer is the SDK's Vulkan one on OunceVK.
#   switch2/build.sh [ninja targets...]
# Packages (devkitPro pacman, repository [ounce]): libounce, ouncevk, libkaihen.
# CVHD_ICON=<256x256 jpg> puts the icon into the NRO with $CVHD_ROOT/icon/nro_set_icon.py.
set -eu
ROOT=${CVHD_ROOT:-/root/cvhd}
SRC=$ROOT/src
SDK=${REXSDK_DIR:-$ROOT/rexglue-sdk}
GIT_DIR=${CVHD_GIT_DIR:-/mnt/d/git/dev/cvhd-recomp}
ICON=${CVHD_ICON:-$ROOT/icon/cvhd_icon_256.jpg}
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export PATH=$DEVKITPRO/tools/bin:$DEVKITPRO/devkitA64/bin:$PATH
TOOLCHAIN=$DEVKITPRO/libounce/cmake/Switch2.cmake
BUILD=$SRC/out/build/switch2

[ -f "$TOOLCHAIN" ] || { echo "no Switch 2 toolchain: $TOOLCHAIN (package libounce)"; exit 1; }
[ -f "$DEVKITPRO/portlibs/switch2/lib/libouncevk.a" ] || { echo "no OunceVK (package ouncevk)"; exit 1; }
[ -f "$SRC/generated/default/sources.cmake" ] || { echo "no codegen output: run the Linux build first"; exit 1; }

python3 "$SRC/switch/sdk-edits.py" "$SDK"

COUNT=$(git -c safe.directory="*" -C "$GIT_DIR" rev-list --count HEAD)
SHA=$(git -c safe.directory="*" -C "$GIT_DIR" rev-parse --short=7 HEAD)
DIRTY=$(git -c safe.directory="*" -C "$GIT_DIR" status --porcelain | grep -q . && echo "+" || true)
VERSION="0.$COUNT.$SHA$DIRTY"
mkdir -p "$BUILD"
if ! grep -qsF "\"$VERSION\"" "$BUILD/cvhd_version.h"; then
    printf '#define CVHD_VERSION "%s"\n#define CVHD_BUILD_UTC "%s"\n' "$VERSION" "$(date -u +%Y-%m-%dT%H:%MZ)" > "$BUILD/cvhd_version.h"
fi
echo "version $VERSION"

cmake -S "$SRC" -B "$BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
    -DCMAKE_BUILD_TYPE=Release \
    -DREXSDK_DIR="$SDK" -DCVHD_VERSION="$VERSION" \
    -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_ENABLE_PERF_COUNTERS=ON > "$BUILD/configure.log" 2>&1 \
    || { tail -20 "$BUILD/configure.log"; exit 1; }
# A failed build must not leave the previous NRO behind.
rm -f "$BUILD/cvhd.nro"
cmake --build "$BUILD" --parallel "${CVHD_JOBS:-6}" ${1:+--target "$@"}
[ -f "$BUILD/cvhd.nro" ] || exit 0
python3 "$SRC/tools/nro_nacp.py" "$BUILD/cvhd.nro" "$VERSION"
if [ -f "$ICON" ]; then
    python3 "$ROOT/icon/nro_set_icon.py" "$BUILD/cvhd.nro" "$ICON" "$BUILD/cvhd-icon.nro"
    mv "$BUILD/cvhd-icon.nro" "$BUILD/cvhd.nro"
else
    echo "no icon: $ICON"
fi
ls -la "$BUILD/cvhd.nro"
sha1sum "$BUILD/cvhd.nro"

#!/bin/bash
# Builds the Switch NRO on the BC-250 board: run `bcb switch/build.sh` in the checkout, the results come back to
# out/build/switch. The inputs are in ~/ports/cvhd-recomp there. Without these variables, the old layout in WSL:
#   sources /root/cvhd/src (rsync'd from the git checkout), SDK /root/cvhd/rexglue-sdk (stuntdouble's
#   patches/sdk + switch/sdk-edits.py applied), codegen output generated/default from the Linux step,
#   NVK /root/cbfd/nvk-sdk-real/lib/libvulkan.a, devkitPro /opt/devkitpro.
#   switch/build.sh [ninja targets...]
# Every run reconfigures with the version from git ("0.<commit count>.<sha7>", the NACP's display
# version, hbmenu shows it) and writes cvhd_version.h (the same string + the build time, the first
# log line), so a log and an NRO can always be matched to a commit.
set -eu
ROOT=${CVHD_ROOT:-/root/cvhd}
SRC=$ROOT/src
SDK=${REXSDK_DIR:-$ROOT/rexglue-sdk}
NVK_SDK=${NVK_SDK:-/root/cbfd/nvk-sdk-real}
GIT_DIR=${CVHD_GIT_DIR:-/mnt/d/git/dev/cvhd-recomp}
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export PATH=$DEVKITPRO/tools/bin:$DEVKITPRO/devkitA64/bin:$PATH
BUILD=$SRC/out/build/switch

mkdir -p "$SRC"
rsync -a --delete --exclude /out --exclude /game --exclude /game_tu --exclude /generated --exclude /graphify-out --exclude /.git "$GIT_DIR/" "$SRC/"
[ -f "$NVK_SDK/lib/libvulkan.a" ] || { echo "no NVK: $NVK_SDK/lib/libvulkan.a (cbfd-switch switch/build-nvk.sh)"; exit 1; }
[ -f "$SRC/generated/default/sources.cmake" ] || { echo "no codegen output: run the Linux build first"; exit 1; }

python3 "$SRC/switch/sdk-edits.py" "$SDK"
# Cheaper guest loads and stores, loop barriers (in generated/, again after every codegen run).
# CVHD_KEEP_VOLATILE=ON: volatile loads as before, to compare. A .gcda from before this is stale (CVHD_PGO=use
# stops with -Werror=coverage-mismatch): build with CVHD_PGO=gen, play, copy the new .gcda, then CVHD_PGO=use.
python3 "$SRC/tools/nx_fast_codegen.py" "$SRC/generated"

COUNT=$(git -c safe.directory="*" -C "$GIT_DIR" rev-list --count HEAD 2>/dev/null || echo 0)
SHA=$(git -c safe.directory="*" -C "$GIT_DIR" rev-parse --short=7 HEAD 2>/dev/null || echo unknown)
DIRTY=$(git -c safe.directory="*" -C "$GIT_DIR" status --porcelain 2>/dev/null | grep -q . && echo "+" || true)
VERSION="0.$COUNT.$SHA$DIRTY"
STAMP=$(date -u +%Y-%m-%dT%H:%MZ)
mkdir -p "$BUILD"
printf '#define CVHD_VERSION "%s"\n#define CVHD_BUILD_UTC "%s"\n' "$VERSION" "$STAMP" > "$BUILD/cvhd_version.h.new"
if ! cmp -s "$BUILD/cvhd_version.h.new" "$BUILD/cvhd_version.h" 2>/dev/null; then
    mv "$BUILD/cvhd_version.h.new" "$BUILD/cvhd_version.h"
else
    rm -f "$BUILD/cvhd_version.h.new"
fi
echo "version $VERSION, built $STAMP"

cmake -S "$SRC" -B "$BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DREXSDK_DIR="$SDK" -DNVK_SDK="$NVK_SDK" -DCVHD_VERSION="$VERSION" \
    -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_ENABLE_PERF_COUNTERS=ON -DCVHD_KEEP_VOLATILE="${CVHD_KEEP_VOLATILE:-OFF}" \
    -DCVHD_PGO="${CVHD_PGO:-}" -DCVHD_PGO_DIR="$ROOT/gcda" >"$BUILD/configure.log" 2>&1 \
    || { tail -20 "$BUILD/configure.log"; exit 1; }
# A failed build must not leave the previous NRO behind for deploy.sh.
rm -f "$BUILD/cvhd.nro"
cmake --build "$BUILD" --parallel "${CVHD_JOBS:-12}" ${1:+--target "$@"}
ls -la "$BUILD"/cvhd.nro "$BUILD"/cvhd.elf 2>/dev/null || true
sha1sum "$BUILD"/cvhd.nro 2>/dev/null || true
# What hbmenu will show; the NACP version must be this build's (nx_create_nro ignored it until 0.55).
python3 "$SRC/tools/nro_nacp.py" "$BUILD/cvhd.nro" "$VERSION"

# --- Native renderer (docs/native-renderer-plan.md M3): the present shaders and the game's shaders as
# DKSH go INTO the NRO (romfs:/shaders/); there is no shaders/ folder for the SD card. $BUILD/stage/ has
# the NRO and the deko3d marker. The game's shaders come from the trace backend's --dump_shaders
# directory ($CVHD_SHADER_DUMPS, default /root/cvhd/shaders_trace) through tools/xenos2glsl.py + uam.
# The backend skips a draw whose shader is not there, and a trace only has the shaders of the scenes it saw:
# tools/shader_arc.py adds every pixel shader of the game's data/arc/shader.arc to the same directory (issue #3).
STAGE=$BUILD/stage
ROMFS=$BUILD/romfs
rm -rf "$STAGE" "$ROMFS"
mkdir -p "$STAGE" "$ROMFS/shaders"
for s in vert frag; do
    uam -s $s -o "$ROMFS/shaders/present.$s.dksh" "$SRC/src/gpu/shaders/present.$s"
done
SHADER_DUMPS=${CVHD_SHADER_DUMPS:-$ROOT/shaders_trace}
[ -d "$SHADER_DUMPS" ] || { echo "no shader dumps: $SHADER_DUMPS" >&2; exit 1; }
python3 "$SRC/tools/xenos2glsl.py" --all "$SHADER_DUMPS" --out-dir "$BUILD/glsl" --check | tail -1
for f in "$BUILD"/glsl/*.glsl.dksh; do
    b=$(basename "$f" .glsl.dksh)
    cp "$f" "$ROMFS/shaders/$b.dksh"
done
# Pack the NRO again, now with the shaders (and the icon) in it.
ICON=${CVHD_ICON:-$ROOT/icon/cvhd_icon_256.jpg}
[ -f "$ICON" ] || { echo "no icon: $ICON" >&2; exit 1; }
elf2nro "$BUILD/cvhd.elf" "$BUILD/cvhd.nro" --nacp="$BUILD/cvhd.nacp" --icon="$ICON" --romfsdir="$ROMFS"
python3 "$SRC/tools/nro_nacp.py" "$BUILD/cvhd.nro" "$VERSION"
cp "$BUILD/cvhd.nro" "$STAGE/cvhd.nro"
touch "$STAGE/deko3d"
echo "stage: $STAGE ($(ls "$ROMFS/shaders" | wc -l) shaders in the NRO, sha1 $(sha1sum "$BUILD/cvhd.nro" | cut -c1-40))"

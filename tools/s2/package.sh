#!/usr/bin/env bash
# Package BTT-Studio for Switch 2 (Super Mario Odyssey 1.4.1, kaiHEN).
#
#   1. check_imports.py: every symbol the module imports must exist on 1.4.1, or the module aborts at boot.
#   2. make_hook_main.py: bakes every hook the module registers (its HKS2SYM: tags) into 1.4.1's main and sdk, and
#      packs main/sdk/rtld/subsdk0/main.npdm + our subsdk1 into one exefs.nsp. Nothing can patch code at runtime on
#      Switch 2, so a hook added in code only exists after this step: re-run it after every build.
#
#   3. romfs: BTT's boot screen layout (romfs/LayoutData), and the Cap Kingdom scenario 1 spawn fix, applied to the local 1.3.0 CapWorldHomeStageMap.szs (the newest
#      dump we have; BTT itself ships a re-saved 1.0.0 map) by make_cap_spawn_fix.py.
#
# Usage: tools/s2/package.sh [--ips] [build dir]     (default build/debug, i.e. after `make debug`)
# Output (default, dev): deploy/0400000000010000/ -> copy its contents to sdmc:/kaihen/contents/0400000000010000/
#         (exefs.nsp, romfs/StageData/CapWorldHomeStageMap.szs)
# Output (--ips, release): deploy-release/sdcard/ -> copy its contents to the SD card ROOT:
#         kaihen/contents/0400000000010000/exefs/subsdk1 + romfs/..., and kaihen/exefs_patches/BTT-Studio/<build id>.ips
#         for main and sdk. No game code inside; the patches only apply to the exact 1.4.1 main/sdk they were made for.
#         kaiHEN never patches exefs.nsp members, so an old exefs.nsp in the contents folder must be deleted.
set -euo pipefail
cd "$(dirname "$0")/../.."

IPS=0
if [ "${1:-}" = "--ips" ]; then
    IPS=1
    shift
fi
BUILD=${1:-build/debug}
SUBSDK=$BUILD/exefs/subsdk1
EXEFS141="../Odyssey exefs 1.4.1"         # dumped SMO 1.4.1 exefs (main/sdk/rtld/subsdk0/main.npdm)
OUT=deploy/0400000000010000/exefs.nsp
CAPMAP="../Odyssey data 1.3.0/StageData/CapWorldHomeStageMap.szs"
PY=/usr/bin/python3                       # needs lz4 (+ pyelftools for the build itself)

if [ ! -f "$SUBSDK" ]; then
    echo "no $SUBSDK: build first (make debug)" >&2
    exit 1
fi

echo "== imports"
$PY tools/s2/check_imports.py "$SUBSDK" "$EXEFS141" syms sys/addons/HeapSourceDynamic/syms

echo "== hooks"
# 1.4.1's main is stripped: hooks on game functions take their addresses from syms/ (@smo:141 blocks)
if [ "$IPS" = 1 ]; then
    REL=deploy-release/sdcard
    rm -rf deploy-release
    CONTENTS=$REL/kaihen/contents/0400000000010000
    mkdir -p "$CONTENTS/exefs" "$REL/kaihen/exefs_patches/BTT-Studio"
    S2_SYMS=syms $PY tools/s2/bake/make_hook_main.py --ips "$EXEFS141" "$EXEFS141" \
        "$REL/kaihen/exefs_patches/BTT-Studio" "$SUBSDK"
    cp "$SUBSDK" "$CONTENTS/exefs/subsdk1"
else
    CONTENTS=deploy/0400000000010000
    mkdir -p "$(dirname "$OUT")"
    S2_SYMS=syms $PY tools/s2/bake/make_hook_main.py "$EXEFS141" "$EXEFS141" "$OUT" "$SUBSDK"
fi

echo "== romfs"
# BTT's own romfs files (the custom boot screen layout). StageData is left out: the Cap map is rebuilt below.
mkdir -p "$CONTENTS/romfs/LayoutData"
cp romfs/LayoutData/*.szs "$CONTENTS/romfs/LayoutData/"
if [ -f "$CAPMAP" ]; then
    $PY tools/s2/make_cap_spawn_fix.py "$CAPMAP" "$CONTENTS/romfs/StageData/CapWorldHomeStageMap.szs"
else
    echo "no $CAPMAP: skipping the Cap Kingdom spawn fix"
fi

echo
if [ "$IPS" = 1 ]; then
    find deploy-release/sdcard -type f -printf "%P (%s bytes)\n"
    echo "copy the contents of deploy-release/sdcard/ to the SD card root."
    echo "delete sdmc:/kaihen/contents/0400000000010000/exefs.nsp if it is there (it would override the patches)."
else
    find deploy/0400000000010000 -type f -printf "%P (%s bytes)\n"
    echo "copy the contents of deploy/0400000000010000/ to sdmc:/kaihen/contents/0400000000010000/"
fi

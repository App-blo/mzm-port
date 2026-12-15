#!/usr/bin/env bash
# Automatic widescreen (odd/tasks/adaptive-widescreen.md, T1 / S1).
# Builds the headless runner and checks the width of the frames it renders for simulated
# screens (MZM_OUTPUT=WxH) and for the fixed margin override (MZM_WIDE).
# Run from the repository root, after extracting the EU data (see the top of platform/pc/Makefile).
set -u

cd "$(dirname "$0")/.."

if ! make -f platform/pc/Makefile -j"$(nproc)" NO_SDL=1 BUILD_DIR=build/pc_linux_eu_headless EXE=mzm-headless > build/widescreen_auto_build.log 2>&1; then
    echo "FAIL build (see build/widescreen_auto_build.log)"
    exit 1
fi

SHOT=build/shots/frame_00010.bmp
failures=0

# check <expected width> <description> [VAR=value ...]
check() {
    local expected=$1 name=$2 width status
    shift 2
    rm -f "$SHOT"
    env -u MZM_WIDE -u MZM_OUTPUT "$@" MZM_FRAMES=12 MZM_SHOTS=10 ./mzm-headless > /dev/null 2>&1
    status=$?
    if [ ! -f "$SHOT" ]; then
        width=none
    else
        width=$(od -An -t u4 -j 18 -N 4 "$SHOT" | tr -d ' ')
    fi
    if [ "$status" -eq 0 ] && [ "$width" = "$expected" ]; then
        echo "PASS $name: width $width"
    else
        echo "FAIL $name: expected width $expected, got $width (exit $status)"
        failures=$((failures + 1))
    fi
}

check 382 "3440x1440 ultrawide" MZM_OUTPUT=3440x1440
check 284 "1920x1080 16:9" MZM_OUTPUT=1920x1080
check 378 "2560x1080 21:9" MZM_OUTPUT=2560x1080
check 256 "2560x1600 16:10" MZM_OUTPUT=2560x1600
check 240 "1280x1024 5:4 (narrower than the GBA)" MZM_OUTPUT=1280x1024
check 400 "5120x1440 32:9 (clamped to the maximum width)" MZM_OUTPUT=5120x1440
check 284 "no output size (previous default, 16:9)"
check 256 "MZM_WIDE=8 wins over the output size" MZM_WIDE=8 MZM_OUTPUT=3440x1440
check 256 "MZM_WIDE=8 alone (previous behavior)" MZM_WIDE=8

if [ "$failures" -ne 0 ]; then
    echo "$failures failure(s)"
    exit 1
fi
echo "all passed"

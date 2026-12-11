#!/usr/bin/env bash
# Compile the Delta X 2 firmware motion sources on the host and compare them,
# command by command, with Delta X Software's DeltaX2MotionModel.
#
# Usage:
#   tools/deltax2_firmware_truth/run.sh <Delta_Firmware repo> [commands] [seed...]
#   GOLDEN=1 tools/deltax2_firmware_truth/run.sh <Delta_Firmware repo>
#
# The firmware repository must contain the `deltax2` branch. Nothing is
# modified there: the branch is exported with `git archive` into a temporary
# directory. GOLDEN=1 regenerates tests/motion_time/deltax2_firmware_golden.txt.
set -euo pipefail

if [[ $# -lt 1 ]]; then
    sed -n '2,12p' "$0"
    exit 2
fi

firmware_repo=$1
commands=${2:-50000}
shift $(( $# >= 2 ? 2 : 1 ))
seeds=("$@")
[[ ${#seeds[@]} -eq 0 ]] && seeds=(1 2 3 4)

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

git -C "$firmware_repo" archive deltax2 Delta_Firmware | tar -x -C "$work"
mkdir -p "$work/fw"
for file in Planner.h Planner.cpp Motion.h Motion.cpp Stepper.h Stepper.cpp DeltaKinematics.h \
            DeltaKinematics.cpp Tool.h Tool.cpp Constants.h Constants.cpp Geometry.h config.h enum.h pin.h; do
    cp "$work/Delta_Firmware/$file" "$work/fw/"
done
cp -R "$work/Delta_Firmware/Vector" "$work/fw/"
# Stubs replace the hardware-facing headers; quoted includes resolve next to
# the firmware files, so they must live in the same directory.
cp "$here"/stubs/*.h "$work/fw/"

"${CXX:-c++}" -std=c++17 -O2 -ffp-contract=off -DARDUINO=100 -DMCU_STM32F103RC -w \
    -I"$work/fw" -I"$repo/include" \
    "$here/main.cpp" "$work"/fw/{Constants,DeltaKinematics,Planner,Motion,Stepper,Tool}.cpp \
    "$repo/src/DeltaX2MotionModel.cpp" -o "$work/harness"

if [[ ${GOLDEN:-0} == 1 ]]; then
    "$work/harness" 600 2026 "$repo/tests/motion_time/deltax2_firmware_golden.txt"
    exit
fi
for seed in "${seeds[@]}"; do
    "$work/harness" "$commands" "$seed" | tail -n 1
done

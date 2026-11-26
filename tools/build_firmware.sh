#!/bin/sh
# Build the RP2350 and RP2040 firmware and copy the .uf2 files to dist/.
#   PICO_SDK_PATH=/path/to/pico-sdk tools/build_firmware.sh
set -e
cd "$(dirname "$0")/.."
: "${PICO_SDK_PATH:?set PICO_SDK_PATH to a pico-sdk 2.1+ checkout}"
mkdir -p dist
for b in pico2 pico; do
    cmake -S . -B build-$b -DPICO_BOARD=$b -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build build-$b -j
done
cp build-pico2/calctracker.uf2 dist/calc-tracker-alpha1-rp2350.uf2
cp build-pico/calctracker.uf2 dist/calc-tracker-alpha1-rp2040.uf2
ls -l dist

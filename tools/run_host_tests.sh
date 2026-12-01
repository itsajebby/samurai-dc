#!/bin/sh
# Builds and runs samurai-dc's host-side tests (no hardware needed). Run from anywhere.
set -e
cd "$(dirname "$0")/.."
OUT="${TMPDIR:-/tmp}/samurai-dc-tests"
mkdir -p "$OUT/stub"
printf '#pragma once\n#define __in_flash(g)\n' > "$OUT/stub/pico.h"

echo "== HID gamepad parser"
g++ -std=c++17 -Wall -Werror -I"$OUT/stub" -Iinc -Isrc/hal/Usb/Host \
    tools/tests/hid_gamepad_test.cpp src/hal/Usb/Host/HidGamepad.cpp -o "$OUT/hid_gamepad_test"
"$OUT/hid_gamepad_test"

echo "== Dreamcast microphone"
g++ -std=c++17 -Wall -Werror -Iinc -Iinc/hal/MapleBus -Isrc/clientLib \
    tools/tests/mic_test.cpp -o "$OUT/mic_test"
"$OUT/mic_test"

echo "== Dreamcast keyboard and mouse"
g++ -std=c++17 -Wall -Werror -Iinc -Iinc/hal/MapleBus -Isrc/clientLib \
    tools/tests/kbmouse_test.cpp -o "$OUT/kbmouse_test"
"$OUT/kbmouse_test"

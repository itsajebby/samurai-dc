# samurai-dc on USB4MAPLE hardware

`client-usb4maple` is a client-mode build (USB gamepad in, Dreamcast controller out)
for USB4MAPLE adapter hardware: an RP2040 with a USB hub, an SSD1309 OLED and a speaker.

## Pin map

| Function | Pin |
|---|---|
| Maple bus pin 1 / pin 5 | GP14 / GP15 (wired directly, no buffer) |
| Speaker (passive buzzer) | GP6 |
| OLED I2C SDA / SCL | GP26 / GP27 (I2C1, address 0x3C) |
| Reserved: analog mic (3.5 mm TRRS) | GP28 |

## VMU saves

- With a USB flash drive plugged into the hub (formatted FAT32 or FAT16; exFAT is not supported),
  each VMU slot is a file: `SAMURAI/VMU1.BIN` ... `SAMURAI/VMU8.BIN`. Each is a raw
  128 KB VMU image, so files can be copied to and from emulators that use raw images.
  A missing slot file is created and formatted on first use. The last slot used is
  kept in `SAMURAI/SLOT.TXT`.
- Without a drive, the VMU uses the RP2040's internal flash (the same area stock
  DreamPicoPort uses, so existing saves carry over). The OLED shows `IN`.
- At power up the adapter waits up to 3 s for a drive before falling back.
- Saves are written to the drive 1 s after the console stops writing. Wait for the `*`
  in the OLED's left margin to clear before pulling the drive or power.
- Plugging in or pulling the drive, or changing slot, "removes" the VMU for about 1.5 s
  and inserts the new one, like swapping a real VMU.

## Controllers

Plug the controller into the hub's controller port (any port works).

| Controller | Notes |
|---|---|
| Wired Xbox 360 and XInput pads | Most third-party "XInput" pads and 8BitDo pads in X mode. Rumble works. |
| Wired Xbox One / Series pads | Rumble works. |
| DualShock 4 | DreamPicoPort's original support. Rumble works. |
| Generic USB HID gamepads and joysticks | Read from the pad's own HID descriptor. No rumble. |

Wireless receivers and Switch Pro controllers are not supported yet.

Mapping to the Dreamcast controller:

| Dreamcast | Xbox / XInput | Generic HID (default order) |
|---|---|---|
| A / B / X / Y | A / B / X / Y | button 2 / 3 / 1 / 4 |
| C / Z | RB / LB | button 6 / 5 |
| D | left stick click | button 11 |
| Start | Start (Menu) | button 10 |
| L / R triggers | LT / RT | Z / Rz axes, or buttons 7 / 8 |
| Analog stick, D-pad | left stick, D-pad | X / Y, hat switch |
| Slot menu (hold) | Back (View) or Guide | button 9 or 13 |

The generic order is the PlayStation-style layout most DirectInput pads use. A pad whose
buttons land in the wrong places gets an entry in the `OVERRIDES` table in
`src/hal/Usb/Host/HidGamepad.cpp` (vendor ID, product ID, button order). The parser has a
host-side test: `tools/tests/hid_gamepad_test.cpp`.

## Slot menu

Hold the gamepad's menu button (Back/View or Guide on Xbox pads, Options on a DualShock 4,
select/home on generic pads) for half a second. The OLED
shows the slot picker and the console sees a neutral controller. D-pad left/right picks
a slot; releasing the button loads it.

## OLED

- Middle 96x64: the VMU screen at 2x.
- Left margin: slot number (or `IN` for internal flash), `!` if the drive could not be
  used, `*` while loading or saving.

## Build

```
cmake -S . -B build -DPICO_BOARD=pico -DCMAKE_BUILD_TYPE=Release
cmake --build build --target client-usb4maple
```

Output: `build/src/main/Client/client-usb4maple.uf2`. Needs CMake 3.13+ and
arm-none-eabi-gcc 13 or later.

### RAM layout note

The firmware runs from RAM (`copy_to_ram`) so the Maple bus keeps its timing while
internal flash is written, and the 128 KB VMU image is in RAM as well. To fit, FatFs, the
flash-drive glue and the OLED code (`usb4maple-flashcode` in
`src/main/Client/CMakeLists.txt`) stay in flash. That code only runs on core 1 and
never while core 1 is writing internal flash; keep it that way when adding code to that
object.

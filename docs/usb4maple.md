# samurai-dc on USB4MAPLE hardware

`client-usb4maple` is a client-mode build (USB gamepad in, Dreamcast controller out)
for USB4MAPLE adapter hardware: an RP2040 with a USB hub, an SSD1309 OLED and a speaker.

## Pin map

| Function | Pin |
|---|---|
| Maple bus pin 1 / pin 5 | GP14 / GP15 (wired directly, no buffer) |
| Speaker (passive buzzer) | GP6 |
| OLED I2C SDA / SCL | GP26 / GP27 (I2C1, address 0x3C) |
| Analog mic in (3.5 mm TRRS jack via preamp) | GP28 (ADC2) |
| Voice chat out (to the jack's earpiece via filter + amp) | GP29 (PWM 6B) |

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
| Xbox 360 wireless receiver | Up to four pads link to it; all drive the one Dreamcast port. Rumble works. |
| Wired Xbox One / Series pads | Rumble works. |
| Switch Pro controller (wired) | Also 8BitDo pads in Switch mode. Positional buttons (Nintendo B = Dreamcast A). No rumble. |
| DualSense / DualSense Edge (wired) | Rumble works. |
| DualShock 4 | DreamPicoPort's original support. Rumble works. |
| Generic USB HID gamepads and joysticks | Read from the pad's own HID descriptor. No rumble. |

The Switch Pro, DualSense and wireless receiver report layouts follow Linux's
hid-nintendo, hid-playstation and xpad drivers and have not been tried on hardware yet.

### Keyboard and mouse

A Dreamcast keyboard or mouse plugs into a controller port on its own, so the adapter
switches what the port is:

- The port presents itself as the most recently plugged-in kind of USB device that is
  still connected: gamepad (controller with VMU and slot 2), keyboard, or mouse. Unplug it
  and the port falls back to whatever else is connected.
- On a switch, the port goes quiet for 1.5 s so the console sees one device leave and
  the other arrive. The OLED shows `KEYBOARD` or `MOUSE` in those modes.
- Keyboards and mice are read in USB boot protocol (TinyUSB's default for them), so
  any standard USB keyboard or mouse works, including through a hub. Wireless ones with a
  USB receiver usually work too, since most receivers support boot protocol.
- Keyboard: reported as a US 104-key Dreamcast keyboard (definition `02050080`, from a
  real keyboard). Dreamcast keyboards use USB HID key codes, so keys pass straight through.
- Mouse: left, right and middle buttons, X/Y movement and the wheel. The wheel direction
  on the Dreamcast is unconfirmed; if scrolling comes out inverted, flip the sign in
  `src/clientLib/DreamcastMouse.hpp`.

Encoding follows Flycast's keyboard and mouse emulation; `tools/tests/kbmouse_test.cpp`
checks it.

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

Switch Pro: B/A/Y/X are Dreamcast A/B/X/Y by position, L/R are Z/C, ZL/ZR are the
triggers, + is Start, and - or Home opens the menu. DualSense matches the DualShock 4:
PS or touchpad is Start, Options (or Create) opens the menu.

The generic order is the PlayStation-style layout most DirectInput pads use. A pad whose
buttons land in the wrong places gets an entry in the `OVERRIDES` table in
`src/hal/Usb/Host/HidGamepad.cpp` (vendor ID, product ID, button order). The parser has a
host-side test: `tools/tests/hid_gamepad_test.cpp`.

## Microphone

The Dreamcast microphone (Seaman, Alien Front Online and others) is emulated in
controller expansion slot 2, in place of the rumble pack. Switch slot 2 between rumble
and mic in the menu (D-pad up/down); the choice is saved on the flash drive.

The console starts and stops recording. While it records, the ADC samples GP28 at the
rate it asks for (11025 or 8000 Hz) and the OLED shows a level bar in the right margin.
16-bit and u-law modes and the console's gain setting are supported. The protocol follows
KallistiOS's sip driver and Flycast's microphone emulation; `tools/tests/mic_test.cpp`
checks the encoding.

### Wiring a 3.5 mm TRRS headset jack (existing adapter)

Headsets use CTIA wiring: tip = left, ring 1 = right, ring 2 = ground, sleeve = mic.
Only the mic and ground contacts are used.

The simplest preamp is a MAX9814 breakout board (it provides mic bias, gain and automatic
level control, and its output idles at 1.25 V, inside the ADC's range):

| MAX9814 board | Connect to |
|---|---|
| VDD | 3.3 V |
| GND | GND, and the jack's ring 2 |
| Mic input (the onboard electret's + pad, with that electret removed) | jack sleeve |
| OUT | GP28 |
| GAIN | 3.3 V (40 dB; headset mics are hotter than the onboard capsule) |

For the integrated PCB, the same circuit goes on the board: TRRS jack on the back edge,
MAX9814 (or an equivalent bias + op-amp stage), output to GP28.

## Voice chat to the headset

A game can send other players' voice to the headset's earpiece through the adapter
(game audio stays on the TV). This is a samurai-dc extension of the emulated mic, so
expansion slot 2 must be set to mic. The console side is a single KallistiOS header,
`tools/kos/samurai_voice.h`:

```c
maple_device_t *mic = maple_enum_type(0, MAPLE_FUNC_MICROPHONE);
samurai_voice_info_t info;
if (mic && samurai_voice_probe(mic, &info)) {         /* once; 100 ms max */
    samurai_voice_set_volume(mic, 200);
    /* each frame, with decoded network voice (8 kHz u-law here): */
    samurai_voice_play(mic, ulaw, n, SAMURAI_VOICE_ULAW);   /* MAPLE_EAGAIN: retry next frame */
}
```

- 8 kHz or 11.025 kHz, u-law or 16-bit, up to 256 samples per call. The adapter buffers
  about 128 ms and drops the oldest audio if the game sends too much;
  `samurai_voice_queued()`/`samurai_voice_free()` report its buffer for pacing.
- A real mic or an emulator rejects the probe, so the game can fall back cleanly.
- The protocol is documented in `src/clientLib/DreamcastMicrophone.hpp` and checked by
  `tools/tests/mic_test.cpp`. The header compiles against KallistiOS's headers but has
  not been built with the SH4 toolchain yet.
- On the adapter, DMA paced by a hardware timer feeds a 10-bit PWM (about 130 kHz carrier)
  on GP29, so audio timing does not depend on either core. The OLED shows a thin
  playback level bar next to the mic bar.

### Wiring the earpiece (RP2040-Zero)

GP29 carries PWM audio idling at mid-supply. It needs a low-pass filter to remove the
carrier, a coupling capacitor to remove the 1.65 V DC level, and a headphone amplifier
(a GPIO cannot drive a 16-32 ohm earpiece directly):

```
GP29 --1k--+--1k--+--||-- headphone amp in --> amp out --> jack tip (L) and ring 1 (R)
           |      |  10uF
         33nF   33nF                                    jack ring 2 --> GND
           |      |
          GND    GND
```

The two RC stages roll off above about 5 kHz, which keeps voice and removes the PWM
carrier. Any small 3.3 V headphone amplifier works (for the PCB, a ground-referenced
driver such as the TPA6132A2 avoids output coupling capacitors). Feed both tip and ring 1
so the voice is in both ears.

## Slot menu

Hold the gamepad's menu button (Back/View or Guide on Xbox pads, Options on a DualShock 4,
select/home on generic pads) for half a second. The OLED
shows the menu and the console sees a neutral controller.

- D-pad left/right: VMU slot
- D-pad up/down: expansion slot 2, rumble pack or mic
- Release the button to apply

- A: diagnostics page (A again to go back)

The diagnostics page shows, live:

```
X360 045E:028E          driver and USB vendor:product ID of the last pad plugged in
A--- C-- S-- HAT -      buttons as the Dreamcast sees them (A B X Y, C Z D, Start Menu R3)
L000 R000 LS128,128     analog triggers and left stick
RS128,128               right stick
DRIVE SLOT 1            flash drive / VMU slot ("*" while saving)
PORT PAD MIC 012%       what the port is, mic level
RAM 17.6K A:BACK        lowest free RAM seen
```

A photo of this page is the quickest way to report a controller or drive problem.

`M93` at the right of the menu is a diagnostic: the lowest free RAM seen since power-up,
in hundreds of bytes (9.3 KB). If it ever gets near `M00`, report it.

## Settings file

`SAMURAI/CONFIG.TXT` on the flash drive. It is created with comments and defaults the
first time a drive is used; edit it on a computer. Changes apply when the drive is next
plugged in or the adapter boots.

| Setting | Default | Meaning |
|---|---|---|
| `oled_flip` | 1 | Undo the console's upside-down VMU picture (0 to show it as sent) |
| `swap_gap_ms` | 1500 | How long the port or a slot stays empty when its device changes (500-5000) |
| `mouse_wheel_invert` | 0 | Reverse the mouse wheel |
| `rumble_percent` | 100 | Rumble strength for USB pads (0-100) |
| `mic_gain_percent` | 100 | Extra mic gain on top of the game's (25-400) |
| `hidmap` | none | Button order for a generic pad: `hidmap=VID:PID,SOUTH,EAST,...` (up to 4 lines) |

`hidmap` lists what HID buttons 1, 2, 3 ... do, using `WEST SOUTH EAST NORTH L1 R1 L2 R2
MENU START L3 R3 NONE` (Dreamcast A = SOUTH, B = EAST, X = WEST, Y = NORTH, C = R1,
Z = L1). The diagnostics page shows the pad's VID:PID and which button lights up what.

## OLED

- Middle 96x64: the VMU screen at 2x.
- Left margin: slot number (or `IN` for internal flash), `MC` when slot 2 is the mic,
  `!` if the drive could not be used, `*` while loading or saving.
- Right margin: mic level while the console is recording.

## Build

```
cmake -S . -B build -DPICO_BOARD=pico -DCMAKE_BUILD_TYPE=Release
cmake --build build --target client-usb4maple
```

Output: `build/src/main/Client/client-usb4maple.uf2`. Needs CMake 3.13+ and
arm-none-eabi-gcc 13 or later.

### Automatic builds

Every push to `main` or `usb4maple-port` on the fork runs
`.github/workflows/usb4maple.yml`: host tests, upstream unit tests, the firmware build and
a free-RAM report. The `.uf2` files are attached to the run (Actions tab, open the run,
Artifacts). Run the host tests locally with `tools/run_host_tests.sh`.

GitHub disables workflows on new forks: enable them once in the fork's Actions tab.

### RAM layout note

Free RAM in the current build is about 19 KB. The VMU clock no longer uses
`mktime`/`gmtime` (which pulled newlib's time zone parser and `sscanf` into RAM); it uses
plain calendar arithmetic, checked against `gmtime` from 1938 to 2100.


The firmware runs from RAM (`copy_to_ram`) so the Maple bus keeps its timing while
internal flash is written, and the 128 KB VMU image is in RAM as well. To fit, FatFs, the
flash-drive glue and the OLED code (`usb4maple-flashcode` in
`src/main/Client/CMakeLists.txt`) stay in flash. That code only runs on core 1 and
never while core 1 is writing internal flash; keep it that way when adding code to that
object.

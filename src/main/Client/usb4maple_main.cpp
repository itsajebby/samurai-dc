// MIT License
//
// Copyright (c) 2022-2026 The DreamPicoPort Contributors
// https://github.com/OrangeFox86/DreamcastControllerUsbPico
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

// samurai-dc firmware for USB4MAPLE adapter hardware (client mode: USB gamepad in,
// Dreamcast controller out). Differences from client_usb_host_main.cpp:
//  - VMU saves live on a USB flash drive, one file per slot, with internal flash as the
//    fallback when no drive is plugged in (VmuStore)
//  - Hold the gamepad's menu button (Options) to pick a VMU slot (SlotMenu)
//  - The VMU screen, slot and menu are shown on the OLED (VmuDisplay)
//
// Pin map (compile definitions from CMake):
//   CLIENT_MAPLE_PIN_A / +1   Maple bus data lines (GP14/GP15 on USB4MAPLE)
//   CLIENT_MAPLE_DIR_PIN      direction buffer control, -1 when wired directly
//   CLIENT_BUZZER_PIN         passive buzzer / speaker (GP6)
//   CLIENT_OLED_I2C_IDX, CLIENT_OLED_SDA_PIN   OLED I2C (I2C1, SDA GP26 / SCL GP27)
//   CLIENT_MIC_ADC_PIN        analog mic input from the 3.5 mm TRRS jack's preamp (GP28)
//   CLIENT_VOICE_PWM_PIN      voice chat audio out to the jack's earpiece (GP29)

#ifndef ENABLE_UNIT_TEST

#include "configuration.h"

#ifndef CLIENT_OLED_ADDR
    #define CLIENT_OLED_ADDR 0x3C
#endif
// The console sends VMU frames rotated 180 degrees (a VMU sits upside down in the pad)
#ifndef CLIENT_OLED_ROTATE_180
    #define CLIENT_OLED_ROTATE_180 1
#endif

#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "pico/multicore.h"
#include "pico/platform.h"
#include "pico/sync.h"

#include "Clock.hpp"
#include "PassiveBuzzer.hpp"
#include "hal/MapleBus/MapleBusInterface.hpp"
#include "hal/Usb/host_usb_interface.hpp"
#include "GamepadHost.hpp"

#include "DreamcastMainPeripheral.hpp"
#include "DreamcastController.hpp"
#include "DreamcastStorage.hpp"
#include "DreamcastVibration.hpp"
#include "DreamcastScreen.hpp"
#include "DreamcastTimer.hpp"

#include "led.hpp"
#include "VmuStore.hpp"
#include "SlotMenu.hpp"
#include "Ssd1309VmuDisplay.hpp"
#include "AdcMicSource.hpp"
#include "PwmVoiceOut.hpp"
#include "DreamcastMicrophone.hpp"
#include "DreamcastKeyboard.hpp"
#include "DreamcastMouse.hpp"
#include "InputHosts.hpp"
#include "Settings.hpp"

#include <memory>
#include <algorithm>
#include <string.h>
#include <unistd.h>

extern "C" char __HeapLimit;

//! Heap never yet claimed: the distance from the heap's high-water mark (the program
//! break) to the end of RAM. The lowest value seen is the worst-case headroom.
static uint32_t freeHeap()
{
    return static_cast<uint32_t>(&__HeapLimit - static_cast<char*>(sbrk(0)));
}

static const uint8_t VMU_ADDR = 0x01;
static const uint8_t SLOT2_ADDR = 0x02;
// How long an expansion slot or the port stays empty when its device changes, so the
// console notices (settings file: swap_gap_ms)
static inline uint64_t swapGapUs()
{
    return static_cast<uint64_t>(gSettings.swapGapMs) * 1000;
}

PassiveBuzzer buzzer(CLIENT_BUZZER_PIN, 2, CPU_FREQ_KHZ * 1000, 1000000.0);

// Latest VMU frame: 48x32 pixels, 1 bit each, 48 Maple words. Written on core 0 by the
// Maple handler, drawn on core 1.
static uint32_t gVmuFrame[48] = {};
static volatile bool gVmuFrameNew = true;
static critical_section_t gVmuFrameLock;

static client::DreamcastStorage* gStorage = nullptr;
static std::shared_ptr<VmuStore> gStore;
static SlotMenu* gMenu = nullptr;
static client::DreamcastMicrophone* gMic = nullptr;
static AdcMicSource* gMicSource = nullptr;
static PwmVoiceOut* gVoiceOut = nullptr;
static client::DreamcastMouse* gMouse = nullptr;
static volatile bool gMicAttached = false;

//! What the controller port presents itself as (the most recently plugged USB device)
enum class PortMode : uint8_t
{
    NONE = 0,       //!< Swapping: nothing answers, so the console sees the port empty
    CONTROLLER,
    KEYBOARD,
    MOUSE
};
static volatile PortMode gPortMode = PortMode::CONTROLLER;

//! Passes USB keyboard state to the Dreamcast keyboard function. The HID modifier byte
//! maps straight across (the Dreamcast's bit 7 is its S2 key, where HID has right GUI).
class KeyboardBridge : public KeyboardHost
{
public:
    explicit KeyboardBridge(client::DreamcastKeyboard& kb) : mKb(kb) {}
    virtual void setKeys(uint8_t modifiers, const uint8_t keys[6]) final
    {
        uint8_t k[6];
        memcpy(k, keys, sizeof(k));
        mKb.setKeys(modifiers, k);
    }
private:
    client::DreamcastKeyboard& mKb;
};

void screenCb(const uint32_t* screen, uint32_t len)
{
    critical_section_enter_blocking(&gVmuFrameLock);
    memset(gVmuFrame, 0, sizeof(gVmuFrame));
    memcpy(gVmuFrame, screen, std::min<uint32_t>(len, 48) * sizeof(uint32_t));
    gVmuFrameNew = true;
    critical_section_exit(&gVmuFrameLock);
}

void setTimeCb(const client::DreamcastTimer::SetTime& setTime)
{
    (void)setTime;
}

void setPwmFn(uint8_t width, uint8_t down)
{
    buzzer.stop(2);
    if (width != 0 && down != 0)
    {
        buzzer.buzzRaw({.priority=2, .wrapCount=width, .highCount=(static_cast<uint16_t>(width-down))});
    }
}

// Second core: USB host, VMU loading/saving and the display
void core1()
{
    set_sys_clock_khz(CPU_FREQ_KHZ, true);

    usb_init();

#if CLIENT_OLED_I2C_IDX >= 0
    // Static: the driver holds about 2 KB of frame buffers, too much for core 1's stack
    static Ssd1309VmuDisplay display(CLIENT_OLED_I2C_IDX, CLIENT_OLED_SDA_PIN, CLIENT_OLED_ADDR,
                                     CLIENT_OLED_ROTATE_180);
    uint64_t lastDraw = 0;
    uint32_t lastSig = 0xFFFFFFFF;
    uint32_t heapLowest = 0xFFFFFFFF;
    uint64_t lastHeapCheck = 0;
#endif

    while (true)
    {
        const uint64_t now = time_us_64();
        usb_task(now);
        gStore->process(now);

#if CLIENT_OLED_I2C_IDX >= 0
        const VmuStore::Status st = gStore->getStatus();
        if (now - lastHeapCheck > 100000)
        {
            const uint32_t f = freeHeap();
            if (f < heapLowest) heapLowest = f;
            lastHeapCheck = now;
        }
        // Settings from the drive's CONFIG.TXT
        display.setRotate180(gSettings.oledFlip);
        usb_set_rumble_scale(gSettings.rumblePercent);
        gMicSource->setExtraGain(gSettings.micGainPercent);
        gMouse->setWheelInvert(gSettings.mouseWheelInvert);

        VmuDisplay::Menu menu = {gMenu->isOpen(), gMenu->pendingSlot(), gMenu->pendingMic(),
                                 heapLowest, gMenu->diagOpen(), usb_last_input_info(),
                                 gMenu->rawControls()};
        VmuDisplay::Mic mic = {gMicAttached, gMicAttached && gMic->isSampling(),
                               gMicAttached ? gMic->peak() : static_cast<uint16_t>(0),
                               gVoiceOut->peak()};
        const bool attached = gStore->wantAttached() && gPortMode == PortMode::CONTROLLER;
        const uint32_t sig = (static_cast<uint32_t>(st.source) << 0) | (st.slot << 4)
                             | (st.busy << 8) | (st.driveError << 9) | (attached << 10)
                             | (menu.open << 11) | (menu.slot << 12) | (menu.mic << 16)
                             | (mic.enabled << 17) | (mic.sampling << 18)
                             | (static_cast<uint32_t>(mic.peak >> 11) << 19)
                             | (static_cast<uint32_t>(mic.voicePeak >> 13) << 28)
                             | (static_cast<uint32_t>(gPortMode) << 24)
                             | (static_cast<uint32_t>(menu.diag) << 26)
                             | (static_cast<uint32_t>(gSettings.oledFlip) << 27);
        // The diagnostics page shows live input, so it redraws continuously
        const bool live = menu.diag;
        // Redraw on any change, at most 30 times a second
        if ((gVmuFrameNew || live || sig != lastSig) && now - lastDraw > 33000)
        {
            uint32_t frame[48] = {};
            critical_section_enter_blocking(&gVmuFrameLock);
            if (attached)
            {
                memcpy(frame, gVmuFrame, sizeof(frame));
            }
            gVmuFrameNew = false;
            critical_section_exit(&gVmuFrameLock);
            display.draw(frame, st, menu, mic, static_cast<uint8_t>(gPortMode));
            lastDraw = now;
            lastSig = sig;
        }
        display.task();
#endif
    }
}

// First core: the Maple bus
void core0()
{
    critical_section_init(&gVmuFrameLock);
    set_sys_clock_khz(CPU_FREQ_KHZ, true);

    // Startup tone
    buzzer.buzz({.priority=1, .frequency=2732.0, .seconds=1.0});

    std::shared_ptr<MapleBusInterface> bus =
        create_maple_bus(CLIENT_MAPLE_PIN_A, CLIENT_MAPLE_DIR_PIN, DIR_OUT_HIGH);

    // Main peripheral (address 0x20): controller
    client::DreamcastMainPeripheral mainPeripheral(
        bus,
        0x20,
        0xFF,
        0x00,
        "Dreamcast Controller",
        "Version 1.010,1998/09/28,315-6211-AB   ,Analog Module : The 4th Edition.5/8  +DF",
        43.0,
        50.0);
    std::shared_ptr<client::DreamcastController> controller =
        std::make_shared<client::DreamcastController>();
    mainPeripheral.addFunction(controller);

    // VMU storage: flash drive slots, internal flash fallback (same area stock
    // DreamPicoPort uses, so existing saves carry over)
    gStore = std::make_shared<VmuStore>(
        PICO_FLASH_SIZE_BYTES - client::DreamcastStorage::MEMORY_SIZE_BYTES,
        []() { if (gStorage) gStorage->format(); });

    // The slot menu sits between the USB gamepad and the controller
    static SlotMenu menu(*controller, *gStore);
    gMenu = &menu;
    set_gamepad_host(&menu);

    // First sub peripheral (address 0x01): VMU with memory, screen and timer. It is
    // attached once VmuStore has an image loaded.
    std::shared_ptr<client::DreamcastPeripheral> vmu =
        std::make_shared<client::DreamcastPeripheral>(
            VMU_ADDR,
            0xFF,
            0x00,
            "Visual Memory",
            "Version 1.005,1999/04/15,315-6208-03,SEGA Visual Memory System BIOS",
            12.4,
            13.0);
    std::shared_ptr<client::DreamcastStorage> dreamcastStorage =
        std::make_shared<client::DreamcastStorage>(gStore, 0);
    gStorage = dreamcastStorage.get();
    vmu->addFunction(dreamcastStorage);
    std::shared_ptr<client::DreamcastScreen> dreamcastScreen =
        std::make_shared<client::DreamcastScreen>(screenCb, 48, 32);
    vmu->addFunction(dreamcastScreen);
    Clock clock;
    std::shared_ptr<client::DreamcastTimer> dreamcastTimer =
        std::make_shared<client::DreamcastTimer>(clock, setTimeCb, setPwmFn);
    vmu->addFunction(dreamcastTimer);

    // Second sub peripheral (address 0x02): vibration
    std::shared_ptr<client::DreamcastPeripheral> rumble =
        std::make_shared<client::DreamcastPeripheral>(
            0x02,
            0xFF,
            0x00,
            "Puru Puru Pack",
            "Version 1.000,1998/11/10,315-6211-AH   ,Vibration Motor:1 , Fm:4 - 30Hz ,Pow:7",
            20.0,
            160.0);
    std::shared_ptr<client::DreamcastVibration> dreamcastVibration =
        std::make_shared<client::DreamcastVibration>();
    dreamcastVibration->setObserver(get_usb_vibration_observer());
    rumble->addFunction(dreamcastVibration);

    // Alternative for expansion slot 2 (address 0x02): microphone on the TRRS jack. The
    // menu switches slot 2 between the rumble pack and the mic.
    static AdcMicSource micSource(CLIENT_MIC_ADC_PIN);
    gMicSource = &micSource;
    // Voice chat from the console to the headset earpiece (samurai-dc extension)
    static PwmVoiceOut voiceOut(CLIENT_VOICE_PWM_PIN);
    voiceOut.init();
    gVoiceOut = &voiceOut;
    std::shared_ptr<client::DreamcastMicrophone> dreamcastMic =
        std::make_shared<client::DreamcastMicrophone>(micSource, &voiceOut);
    gMic = dreamcastMic.get();
    std::shared_ptr<client::DreamcastPeripheral> mic =
        std::make_shared<client::DreamcastPeripheral>(
            SLOT2_ADDR,
            0xFF,
            0x00,
            "MicDevice for Dreameye",
            "Version 1.000",
            30.0,
            30.0);
    mic->addFunction(dreamcastMic);

    // The port can also be a keyboard or a mouse (they plug into a controller port
    // directly, with no expansion slots). Keyboard definition 02050080 is a real US
    // 104-key Dreamcast keyboard, as dumped by DreamPicoPort's author.
    // Static: these hold several hundred bytes each, too much for core 0's stack
    static client::DreamcastMainPeripheral keyboardPeripheral(
        bus, 0x20, 0xFF, 0x00, "Keyboard", "Version 1.000", 43.0, 50.1);
    std::shared_ptr<client::DreamcastKeyboard> dreamcastKeyboard =
        std::make_shared<client::DreamcastKeyboard>(
            client::DreamcastKeyboard::Language::America,
            client::DreamcastKeyboard::Type::Key104,
            false, false, false, false, false, false, true);
    keyboardPeripheral.addFunction(dreamcastKeyboard);
    static KeyboardBridge keyboardBridge(*dreamcastKeyboard);
    set_keyboard_host(&keyboardBridge);

    static client::DreamcastMainPeripheral mousePeripheral(
        bus, 0x20, 0xFF, 0x00, "Mouse", "Version 1.000", 40.0, 50.0);
    std::shared_ptr<client::DreamcastMouse> dreamcastMouse =
        std::make_shared<client::DreamcastMouse>();
    mousePeripheral.addFunction(dreamcastMouse);
    gMouse = dreamcastMouse.get();
    set_mouse_host(dreamcastMouse.get());

    multicore_launch_core1(core1);

    PortMode activeMode = PortMode::CONTROLLER;
    uint64_t portEmptySince = 0;
    PortMode nextMode = PortMode::CONTROLLER;

    bool vmuAttached = false;
    bool slot2Attached = false;
    bool slot2IsMic = false;
    uint64_t slot2EmptySince = 0;
    while (true)
    {
        const uint64_t now = time_us_64();

        // Expansion slot 2: rumble pack or mic, as the menu set it
        const bool wantMic = gStore->micMode();
        if (slot2Attached && wantMic != slot2IsMic)
        {
            mainPeripheral.removeSubPeripheral(SLOT2_ADDR);
            if (slot2IsMic)
            {
                dreamcastMic->reset();  // stops the ADC
            }
            slot2Attached = false;
            gMicAttached = false;
            slot2EmptySince = now;
        }
        else if (!slot2Attached && (slot2EmptySince == 0 || now - slot2EmptySince > swapGapUs()))
        {
            mainPeripheral.addSubPeripheral(wantMic ? mic : rumble);
            slot2Attached = true;
            slot2IsMic = wantMic;
            gMicAttached = wantMic;
        }

        // Insert or pull the VMU when VmuStore asks
        const bool want = gStore->wantAttached();
        if (want != vmuAttached)
        {
            if (want)
            {
                mainPeripheral.addSubPeripheral(vmu);
            }
            else
            {
                mainPeripheral.removeSubPeripheral(VMU_ADDR);
            }
            vmuAttached = want;
            gStore->setAttached(vmuAttached);
        }

        // Present the port as whatever kind of USB device was plugged in last; with only a
        // keyboard or a mouse attached, the port becomes that device
        PortMode wanted = PortMode::CONTROLLER;
        switch (usb_preferred_input())
        {
            case UsbInputKind::KEYBOARD: wanted = PortMode::KEYBOARD; break;
            case UsbInputKind::MOUSE: wanted = PortMode::MOUSE; break;
            default: break;
        }
        if (activeMode != PortMode::NONE && wanted != activeMode)
        {
            // Go quiet first so the console sees the old device leave
            activeMode = PortMode::NONE;
            nextMode = wanted;
            portEmptySince = now;
        }
        else if (activeMode == PortMode::NONE)
        {
            nextMode = wanted;
            if (now - portEmptySince > swapGapUs())
            {
                activeMode = nextMode;
            }
        }
        gPortMode = activeMode;

        switch (activeMode)
        {
            case PortMode::CONTROLLER: mainPeripheral.task(now); break;
            case PortMode::KEYBOARD: keyboardPeripheral.task(now); break;
            case PortMode::MOUSE: mousePeripheral.task(now); break;
            default:
            {
                // Nobody answers: keep the bus receiving, ignore what arrives
                MapleBusInterface::Status st = bus->processEvents(now);
                if (st.phase != MapleBusInterface::Phase::READ_IN_PROGRESS
                    && st.phase != MapleBusInterface::Phase::WAITING_FOR_READ_START
                    && st.phase != MapleBusInterface::Phase::WRITE_IN_PROGRESS)
                {
                    bus->startRead(1000000);
                }
            }
            break;
        }
        voiceOut.task();
        led_task(gStore->getLastActivityTime());
    }
}

int main()
{
    led_init();
    core0();
    return 0;
}

#endif

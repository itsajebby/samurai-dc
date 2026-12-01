// MIT License
//
// Copyright (c) 2026 The samurai-dc Contributors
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

#include "pico.h"
// Runs from flash (__in_flash) to save RAM in copy_to_ram builds: only ever called from
// the USB task (never an interrupt), which does not run while flash is being written.
#include "HidGamepad.hpp"
#include <string.h>

namespace
{

// Logical buttons a HID button number can be mapped to
enum Btn : uint8_t
{
    B_NONE = 0, B_WEST, B_SOUTH, B_EAST, B_NORTH, B_L1, B_R1, B_L2, B_R2,
    B_MENU, B_START, B_L3, B_R3
};

// Default: PlayStation-style DirectInput order
const uint8_t DEFAULT_MAP[16] = {
    B_WEST, B_SOUTH, B_EAST, B_NORTH, B_L1, B_R1, B_L2, B_R2,
    B_MENU, B_START, B_L3, B_R3, B_MENU, B_NONE, B_NONE, B_NONE
};

struct Override
{
    uint16_t vid;
    uint16_t pid;
    uint8_t map[16];
};

// Controllers whose buttons are not in the default order: vendor ID, product ID, then the
// logical button for HID buttons 1-16. Add entries as pads are tested, for example a
// Nintendo-order pad (B, A, Y, X ...) would be:
//   {0xVVVV, 0xPPPP, {B_SOUTH, B_EAST, B_WEST, B_NORTH, B_L1, B_R1, B_L2, B_R2,
//                     B_MENU, B_START, B_L3, B_R3, B_MENU, B_NONE, B_NONE, B_NONE}},
// The all-zero entry ends the table.
const Override OVERRIDES[] = {
    {0x0000, 0x0000, {}},
};

// Maps from the settings file
HidButtonMap gRuntimeMaps[HidGamepad::MAX_RUNTIME_MAPS] = {};
volatile uint8_t gRuntimeMapCount = 0;
volatile uint32_t gRuntimeMapVersion = 1;

const char* const BUTTON_NAMES[] = {
    "NONE", "WEST", "SOUTH", "EAST", "NORTH", "L1", "R1", "L2", "R2",
    "MENU", "START", "L3", "R3"
};

// HID item tags
const uint8_t MAIN_INPUT = 0x8, MAIN_COLLECTION = 0xA, MAIN_END_COLLECTION = 0xC;
const uint8_t GLOBAL_USAGE_PAGE = 0x0, GLOBAL_LMIN = 0x1, GLOBAL_LMAX = 0x2,
              GLOBAL_REPORT_SIZE = 0x7, GLOBAL_REPORT_ID = 0x8, GLOBAL_REPORT_COUNT = 0x9,
              GLOBAL_PUSH = 0xA, GLOBAL_POP = 0xB;
const uint8_t LOCAL_USAGE = 0x0, LOCAL_USAGE_MIN = 0x1, LOCAL_USAGE_MAX = 0x2;

const uint16_t PAGE_DESKTOP = 0x01, PAGE_SIM = 0x02, PAGE_BUTTON = 0x09;

struct Globals
{
    uint16_t page;
    int32_t lmin;
    int32_t lmax;
    uint8_t reportSize;
    uint8_t reportId;
    uint16_t reportCount;
};

} // namespace

HidGamepad::HidGamepad() :
    mFields{},
    mNumFields(0),
    mUsesReportIds(false),
    mGamepadReportId(0),
    mButtonMap{},
    mMapVersion(0),
    mVid(0),
    mPid(0),
    mHasRx(false), mHasRy(false), mHasZ(false), mHasRz(false),
    mZCentred(false), mRzCentred(false)
{}

__in_flash("hidgamepad") void HidGamepad::addField(uint8_t reportId, uint16_t bitOffset, uint8_t bitSize, uint16_t page,
                          uint16_t usage, int32_t lmin, int32_t lmax)
{
    uint8_t role = ROLE_NONE;
    uint8_t button = 0;
    if (page == PAGE_BUTTON && usage >= 1 && usage <= 32)
    {
        role = ROLE_BUTTON;
        button = static_cast<uint8_t>(usage);
    }
    else if (page == PAGE_DESKTOP)
    {
        switch (usage)
        {
            case 0x30: role = ROLE_X; break;
            case 0x31: role = ROLE_Y; break;
            case 0x32: role = ROLE_Z; mHasZ = true; mZCentred = (lmin < 0); break;
            case 0x33: role = ROLE_RX; mHasRx = true; break;
            case 0x34: role = ROLE_RY; mHasRy = true; break;
            case 0x35: role = ROLE_RZ; mHasRz = true; mRzCentred = (lmin < 0); break;
            case 0x36: role = ROLE_SLIDER; break;
            case 0x39: role = ROLE_HAT; break;
            case 0x90: role = ROLE_DPAD_UP; break;
            case 0x91: role = ROLE_DPAD_DOWN; break;
            case 0x92: role = ROLE_DPAD_RIGHT; break;
            case 0x93: role = ROLE_DPAD_LEFT; break;
            default: break;
        }
    }
    else if (page == PAGE_SIM)
    {
        if (usage == 0xC4) role = ROLE_ACCEL;
        else if (usage == 0xC5) role = ROLE_BRAKE;
    }
    if (role == ROLE_NONE || mNumFields >= MAX_FIELDS || bitSize == 0 || bitSize > 32)
    {
        return;
    }
    Field& f = mFields[mNumFields++];
    f.reportId = reportId;
    f.role = role;
    f.button = button;
    f.bitSize = bitSize;
    f.bitOffset = bitOffset;
    f.lmin = lmin;
    f.lmax = lmax;
    mGamepadReportId = reportId;
}

__in_flash("hidgamepad") bool HidGamepad::parse(const uint8_t* desc, uint16_t len, uint16_t vid, uint16_t pid)
{
    mNumFields = 0;
    mUsesReportIds = false;
    mHasRx = mHasRy = mHasZ = mHasRz = false;
    mZCentred = mRzCentred = false;
    mVid = vid;
    mPid = pid;
    mMapVersion = 0;
    applyMaps();

    Globals g = {};
    Globals stack[4];
    uint8_t stackDepth = 0;

    // Local state
    uint32_t usages[16];
    uint8_t numUsages = 0;
    uint32_t usageMin = 0, usageMax = 0;
    bool haveRange = false;

    // Collection nesting: depth at which a gamepad/joystick application collection opened
    uint8_t depth = 0;
    int16_t padDepth = -1;

    // Bit offset per report ID (index 0 = no ID)
    static uint16_t offsets[256];
    memset(offsets, 0, sizeof(offsets));

    uint16_t i = 0;
    while (i < len)
    {
        const uint8_t prefix = desc[i++];
        if (prefix == 0xFE)
        {
            // Long item: skip
            if (i + 1 >= len) break;
            i += 2 + desc[i];
            continue;
        }
        uint8_t size = prefix & 0x3;
        if (size == 3) size = 4;
        const uint8_t type = (prefix >> 2) & 0x3;
        const uint8_t tag = prefix >> 4;
        if (i + size > len) break;
        uint32_t udata = 0;
        for (uint8_t b = 0; b < size; ++b)
        {
            udata |= static_cast<uint32_t>(desc[i + b]) << (8 * b);
        }
        int32_t sdata = static_cast<int32_t>(udata);
        if (size == 1) sdata = static_cast<int8_t>(udata);
        else if (size == 2) sdata = static_cast<int16_t>(udata);
        i += size;

        if (type == 0)  // Main
        {
            if (tag == MAIN_INPUT)
            {
                const bool constant = udata & 0x01;
                const bool variable = udata & 0x02;
                const uint16_t bits = static_cast<uint16_t>(g.reportSize) * g.reportCount;
                if (!constant && variable && padDepth >= 0)
                {
                    int32_t lmax = g.lmax;
                    if (g.lmin >= 0 && lmax < 0)
                    {
                        // Common descriptor slip: an unsigned maximum written as signed
                        lmax = static_cast<int32_t>(lmax & ((g.reportSize >= 32) ? 0xFFFFFFFF : ((1u << g.reportSize) - 1)));
                    }
                    for (uint16_t n = 0; n < g.reportCount; ++n)
                    {
                        uint32_t u = 0;
                        if (numUsages > 0)
                        {
                            u = usages[(n < numUsages) ? n : (numUsages - 1)];
                        }
                        else if (haveRange)
                        {
                            u = usageMin + n;
                            if (u > usageMax) u = usageMax;
                        }
                        const uint16_t page = (u >> 16) ? static_cast<uint16_t>(u >> 16) : g.page;
                        addField(g.reportId,
                                 static_cast<uint16_t>(offsets[g.reportId] + n * g.reportSize),
                                 g.reportSize, page, static_cast<uint16_t>(u & 0xFFFF),
                                 g.lmin, lmax);
                    }
                }
                offsets[g.reportId] = static_cast<uint16_t>(offsets[g.reportId] + bits);
            }
            else if (tag == MAIN_COLLECTION)
            {
                ++depth;
                const uint32_t u = (numUsages > 0) ? usages[0] : 0;
                const uint16_t page = (u >> 16) ? static_cast<uint16_t>(u >> 16) : g.page;
                const uint16_t usage = static_cast<uint16_t>(u & 0xFFFF);
                // Application collection (type 1) for a joystick (4) or gamepad (5)
                if (padDepth < 0 && udata == 0x01 && page == PAGE_DESKTOP
                    && (usage == 0x04 || usage == 0x05))
                {
                    padDepth = depth;
                }
            }
            else if (tag == MAIN_END_COLLECTION)
            {
                if (padDepth >= 0 && depth == padDepth)
                {
                    padDepth = -1;
                }
                if (depth > 0) --depth;
            }
            numUsages = 0;
            haveRange = false;
        }
        else if (type == 1)  // Global
        {
            switch (tag)
            {
                case GLOBAL_USAGE_PAGE: g.page = static_cast<uint16_t>(udata); break;
                case GLOBAL_LMIN: g.lmin = sdata; break;
                case GLOBAL_LMAX: g.lmax = sdata; break;
                case GLOBAL_REPORT_SIZE: g.reportSize = static_cast<uint8_t>(udata); break;
                case GLOBAL_REPORT_ID:
                    g.reportId = static_cast<uint8_t>(udata);
                    mUsesReportIds = true;
                    break;
                case GLOBAL_REPORT_COUNT: g.reportCount = static_cast<uint16_t>(udata); break;
                case GLOBAL_PUSH: if (stackDepth < 4) stack[stackDepth++] = g; break;
                case GLOBAL_POP: if (stackDepth > 0) g = stack[--stackDepth]; break;
                default: break;
            }
        }
        else if (type == 2)  // Local
        {
            if (tag == LOCAL_USAGE)
            {
                if (numUsages < 16)
                {
                    usages[numUsages++] = (size == 4) ? udata : (udata & 0xFFFF);
                }
            }
            else if (tag == LOCAL_USAGE_MIN)
            {
                usageMin = (size == 4) ? udata : (udata & 0xFFFF);
                haveRange = true;
            }
            else if (tag == LOCAL_USAGE_MAX)
            {
                usageMax = (size == 4) ? udata : (udata & 0xFFFF);
                haveRange = true;
            }
        }
    }
    return mNumFields > 0;
}

__in_flash("hidgamepad") void HidGamepad::applyMaps() const
{
    // Built-in table first, then the settings file (which wins)
    memcpy(mButtonMap, DEFAULT_MAP, sizeof(mButtonMap));
    for (const Override& o : OVERRIDES)
    {
        if (o.vid != 0 && o.vid == mVid && o.pid == mPid)
        {
            memcpy(mButtonMap, o.map, sizeof(mButtonMap));
        }
    }
    const uint8_t n = gRuntimeMapCount;
    for (uint8_t i = 0; i < n; ++i)
    {
        if (gRuntimeMaps[i].vid == mVid && gRuntimeMaps[i].pid == mPid)
        {
            memcpy(mButtonMap, gRuntimeMaps[i].map, sizeof(mButtonMap));
        }
    }
    mMapVersion = gRuntimeMapVersion;
}

__in_flash("hidgamepad") void HidGamepad::setRuntimeMaps(const HidButtonMap* maps, uint8_t count)
{
    if (count > MAX_RUNTIME_MAPS) count = MAX_RUNTIME_MAPS;
    gRuntimeMapCount = 0;
    if (count > 0)
    {
        memcpy(gRuntimeMaps, maps, count * sizeof(HidButtonMap));
    }
    gRuntimeMapCount = count;
    gRuntimeMapVersion = gRuntimeMapVersion + 1;
}

__in_flash("hidgamepad") static int hexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

__in_flash("hidgamepad") bool HidGamepad::parseMap(const char* text, HidButtonMap& out)
{
    memset(&out, 0, sizeof(out));
    const char* p = text;
    while (*p == ' ') ++p;
    uint32_t ids[2] = {0, 0};
    for (int part = 0; part < 2; ++part)
    {
        int digits = 0;
        int v;
        while ((v = hexValue(*p)) >= 0)
        {
            ids[part] = (ids[part] << 4) | static_cast<uint32_t>(v);
            ++p;
            ++digits;
        }
        if (digits == 0 || digits > 4) return false;
        if (part == 0)
        {
            if (*p != ':') return false;
            ++p;
        }
    }
    out.vid = static_cast<uint16_t>(ids[0]);
    out.pid = static_cast<uint16_t>(ids[1]);

    uint8_t n = 0;
    while (*p == ',' && n < 16)
    {
        ++p;
        while (*p == ' ') ++p;
        char name[8] = {};
        uint8_t len = 0;
        while (*p && *p != ',' && *p != ' ' && *p != '\r' && *p != '\n')
        {
            if (len < sizeof(name) - 1)
            {
                char c = *p;
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
                name[len++] = c;
            }
            ++p;
        }
        while (*p == ' ') ++p;
        bool found = false;
        for (uint8_t b = 0; b < sizeof(BUTTON_NAMES) / sizeof(BUTTON_NAMES[0]); ++b)
        {
            if (strcmp(name, BUTTON_NAMES[b]) == 0)
            {
                out.map[n++] = b;
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return n > 0;
}

__in_flash("hidgamepad") int32_t HidGamepad::extract(const uint8_t* data, uint16_t dataLen, uint16_t bitOffset,
                            uint8_t bitSize, bool isSigned, bool& ok)
{
    if (static_cast<uint32_t>(bitOffset) + bitSize > static_cast<uint32_t>(dataLen) * 8)
    {
        ok = false;
        return 0;
    }
    uint32_t v = 0;
    for (uint8_t b = 0; b < bitSize; ++b)
    {
        const uint16_t bit = bitOffset + b;
        if (data[bit / 8] & (1u << (bit % 8)))
        {
            v |= (1u << b);
        }
    }
    if (isSigned && bitSize < 32 && (v & (1u << (bitSize - 1))))
    {
        v |= ~((1u << bitSize) - 1);    // sign extend
    }
    ok = true;
    return static_cast<int32_t>(v);
}

__in_flash("hidgamepad") uint8_t HidGamepad::scale(int32_t v, int32_t lmin, int32_t lmax)
{
    if (lmax <= lmin)
    {
        return 128;
    }
    if (v < lmin) v = lmin;
    if (v > lmax) v = lmax;
    return static_cast<uint8_t>((static_cast<int64_t>(v - lmin) * 255) / (lmax - lmin));
}

__in_flash("hidgamepad") bool HidGamepad::decode(const uint8_t* report, uint16_t len, GamepadHost::Controls& out) const
{
    const uint8_t* data = report;
    uint16_t dataLen = len;
    uint8_t id = 0;
    if (mUsesReportIds)
    {
        if (len < 1) return false;
        id = report[0];
        ++data;
        --dataLen;
        if (id != mGamepadReportId)
        {
            return false;
        }
    }

    if (mMapVersion != gRuntimeMapVersion)
    {
        applyMaps();
    }

    GamepadHost::Controls c = {};
    c.hat = GamepadHost::Hat::NEUTRAL;
    c.lx = c.ly = c.rx = c.ry = 128;
    uint8_t z = 0, rz = 128, rxv = 128, ryv = 128, zv = 128;
    bool trigL = false, trigR = false;
    uint8_t analogL = 0, analogR = 0;
    bool haveAnalogL = false, haveAnalogR = false;
    bool dUp = false, dDown = false, dLeft = false, dRight = false;
    bool haveHat = false;
    (void)z;

    for (uint8_t n = 0; n < mNumFields; ++n)
    {
        const Field& f = mFields[n];
        if (f.reportId != id)
        {
            continue;
        }
        bool ok = false;
        const int32_t v = extract(data, dataLen, f.bitOffset, f.bitSize, f.lmin < 0, ok);
        if (!ok)
        {
            continue;
        }
        switch (f.role)
        {
            case ROLE_BUTTON:
            {
                if (!v || f.button > 16) break;
                switch (mButtonMap[f.button - 1])
                {
                    case B_WEST: c.west = true; break;
                    case B_SOUTH: c.south = true; break;
                    case B_EAST: c.east = true; break;
                    case B_NORTH: c.north = true; break;
                    case B_L1: c.l1 = true; break;
                    case B_R1: c.r1 = true; break;
                    case B_L2: trigL = true; break;
                    case B_R2: trigR = true; break;
                    case B_MENU: c.menu = true; break;
                    case B_START: c.start = true; break;
                    case B_L3: c.l3 = true; break;
                    case B_R3: c.r3 = true; break;
                    default: break;
                }
            }
            break;
            case ROLE_X: c.lx = scale(v, f.lmin, f.lmax); break;
            case ROLE_Y: c.ly = scale(v, f.lmin, f.lmax); break;
            case ROLE_Z: zv = scale(v, f.lmin, f.lmax); break;
            case ROLE_RZ: rz = scale(v, f.lmin, f.lmax); break;
            case ROLE_RX: rxv = scale(v, f.lmin, f.lmax); break;
            case ROLE_RY: ryv = scale(v, f.lmin, f.lmax); break;
            case ROLE_BRAKE: analogL = scale(v, f.lmin, f.lmax); haveAnalogL = true; break;
            case ROLE_ACCEL: analogR = scale(v, f.lmin, f.lmax); haveAnalogR = true; break;
            case ROLE_HAT:
            {
                haveHat = true;
                const int32_t span = f.lmax - f.lmin;
                const int32_t idx = v - f.lmin;
                if (idx < 0 || idx > span) break;   // out of range = released
                using Hat = GamepadHost::Hat;
                if (span == 7)
                {
                    static const Hat dirs[8] = {Hat::UP, Hat::UP_RIGHT, Hat::RIGHT, Hat::DOWN_RIGHT,
                                                Hat::DOWN, Hat::DOWN_LEFT, Hat::LEFT, Hat::UP_LEFT};
                    c.hat = dirs[idx];
                }
                else if (span == 3)
                {
                    static const Hat dirs[4] = {Hat::UP, Hat::RIGHT, Hat::DOWN, Hat::LEFT};
                    c.hat = dirs[idx];
                }
            }
            break;
            case ROLE_DPAD_UP: dUp = v; break;
            case ROLE_DPAD_DOWN: dDown = v; break;
            case ROLE_DPAD_LEFT: dLeft = v; break;
            case ROLE_DPAD_RIGHT: dRight = v; break;
            default: break;
        }
    }

    // Right stick and analog triggers
    if (mHasRx && mHasRy)
    {
        c.rx = rxv;
        c.ry = ryv;
        // Z/Rz are analog triggers here, unless they rest mid-range (signed axes)
        if (mHasZ && !mZCentred && !haveAnalogL) { analogL = zv; haveAnalogL = true; }
        if (mHasRz && !mRzCentred && !haveAnalogR) { analogR = rz; haveAnalogR = true; }
    }
    else if (mHasZ && mHasRz)
    {
        c.rx = zv;
        c.ry = rz;
    }
    c.l2 = haveAnalogL ? analogL : 0;
    c.r2 = haveAnalogR ? analogR : 0;
    if (trigL) c.l2 = 255;
    if (trigR) c.r2 = 255;

    if (!haveHat && (dUp || dDown || dLeft || dRight))
    {
        using Hat = GamepadHost::Hat;
        if (dUp && dLeft) c.hat = Hat::UP_LEFT;
        else if (dUp && dRight) c.hat = Hat::UP_RIGHT;
        else if (dDown && dLeft) c.hat = Hat::DOWN_LEFT;
        else if (dDown && dRight) c.hat = Hat::DOWN_RIGHT;
        else if (dUp) c.hat = Hat::UP;
        else if (dDown) c.hat = Hat::DOWN;
        else if (dLeft) c.hat = Hat::LEFT;
        else if (dRight) c.hat = Hat::RIGHT;
    }

    out = c;
    return true;
}

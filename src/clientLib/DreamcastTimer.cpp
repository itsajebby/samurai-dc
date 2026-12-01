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

#include "DreamcastTimer.hpp"


namespace client
{
DreamcastTimer::DreamcastTimer(const ClockInterface& clock, SetTimeFn setTimeFn, SetPwmFn setPwmFn) :
    DreamcastPeripheralFunction(DEVICE_FN_TIMER),
    mClock(clock),
    mSetTimeFn(setTimeFn),
    mSetPwmFn(setPwmFn),
    mSetTime{
        .baseTime = 0,
        .dateTime = {
            .year = 1999,
            .month = 9,
            .day = 9,
            .hour = 0,
            .minute = 0,
            .second = 0
        }
    }
{}

bool DreamcastTimer::handlePacket(const MaplePacket& in, MaplePacket& out)
{
    const uint8_t cmd = in.frame.command;
    switch (cmd)
    {
        case COMMAND_BLOCK_WRITE:
        {
            if (in.payload.size() >= 4 && in.payload[1] == 0)
            {
                // Set date/time
                mSetTime.baseTime = mClock.getTimeUs();
                DateTime& dateTime = mSetTime.dateTime;
                dateTime.year = in.payload[2] >> 16;
                dateTime.month = (in.payload[2] >> 8) & 0xFF;
                dateTime.day = in.payload[2] & 0xFF;
                dateTime.hour = in.payload[3] >> 24;
                dateTime.minute = (in.payload[3] >> 16) & 0xFF;
                dateTime.second = (in.payload[3] >> 8) & 0xFF;
                dateTime.dayOfWeek = in.payload[3] & 0xFF;

                if (mSetTimeFn)
                {
                    mSetTimeFn(mSetTime);
                }

                out.frame.command = COMMAND_RESPONSE_ACK;
                return true;
            }
        }
        break;

        case COMMAND_BLOCK_READ:
        {
            if (in.payload.size() >= 2 && in.payload[1] == 0)
            {
                DateTime dateTime = getCurrentDateTime();
                out.frame.command = COMMAND_RESPONSE_DATA_XFER;
                out.reservePayload(3);
                out.appendPayload(getFunctionCode());
                out.appendPayload(dateTime.year << 16 | dateTime.month << 8 | dateTime.day);
                out.appendPayload(dateTime.hour << 24 | dateTime.minute << 16 | dateTime.second << 8 | dateTime.dayOfWeek);
                return true;
            }
        }
        break;

        case COMMAND_GET_CONDITION:
        {
            out.frame.command = COMMAND_RESPONSE_DATA_XFER;
            out.reservePayload(2);
            out.appendPayload(getFunctionCode());
            out.appendPayload(0xFF000000);
            return true;
        }
        break;

        case COMMAND_SET_CONDITION:
        {
            if (in.payload.size() >= 2)
            {
                if (mSetPwmFn)
                {
                    uint8_t width = (in.payload[1] >> 24) & 0xFF;
                    uint8_t down = (in.payload[1] >> 16) & 0xFF;
                    mSetPwmFn(width, down);
                }
                out.frame.command = COMMAND_RESPONSE_ACK;
                return true;
            }
        }
        break;

        default:
        {
        }
        break;
    }

    return false;

}

void DreamcastTimer::reset()
{
    if (mSetPwmFn)
    {
        // Alarm is shut off on reset
        mSetPwmFn(0, 0);
    }
}

uint32_t DreamcastTimer::getFunctionDefinition()
{
    return 0x7E7E3F40;
}

// Calendar arithmetic (proleptic Gregorian, no time zones), from Howard Hinnant's
// public-domain date algorithms. Replaces std::mktime/std::gmtime, which pull newlib's
// time zone parser (and sscanf) into the build for no benefit here.
static int64_t daysFromCivil(int64_t y, uint32_t m, uint32_t d)
{
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

static void civilFromDays(int64_t z, int64_t& y, uint32_t& m, uint32_t& d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = static_cast<uint32_t>(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<int64_t>(yoe) + era * 400 + (m <= 2 ? 1 : 0);
}

DreamcastTimer::DateTime DreamcastTimer::getCurrentDateTime()
{
    const int64_t baseDays = daysFromCivil(mSetTime.dateTime.year,
                                           mSetTime.dateTime.month,
                                           mSetTime.dateTime.day);
    int64_t secs = baseDays * 86400
                   + mSetTime.dateTime.hour * 3600
                   + mSetTime.dateTime.minute * 60
                   + mSetTime.dateTime.second;

    const uint64_t clockDiff = mClock.getTimeUs() - mSetTime.baseTime;
    secs += static_cast<int64_t>(clockDiff / 1000000);

    int64_t days = secs / 86400;
    int64_t rem = secs % 86400;
    if (rem < 0)
    {
        rem += 86400;
        --days;
    }
    int64_t y;
    uint32_t m, d;
    civilFromDays(days, y, m, d);
    // 1970-01-01 was a Thursday; tm_wday counts from Sunday = 0
    const int64_t wdaySun0 = ((days % 7) + 11) % 7;

    DateTime dateTime = {
        .year = static_cast<uint16_t>(y),
        .month = static_cast<uint8_t>(m),
        .day = static_cast<uint8_t>(d),
        .hour = static_cast<uint8_t>(rem / 3600),
        .minute = static_cast<uint8_t>((rem % 3600) / 60),
        .second = static_cast<uint8_t>(rem % 60),
        // Dreamcast: Monday = 0 (same conversion as before from tm_wday)
        .dayOfWeek = static_cast<uint8_t>((wdaySun0 + 6) % 7)
    };

    return dateTime;
}

}

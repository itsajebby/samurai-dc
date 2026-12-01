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

#pragma once

#include <stdint.h>

class GamepadHost;
class RumbleState;

//! HID pads that need their own handling instead of the generic descriptor parser:
//!  - Nintendo Switch Pro controller (057E:2009), also 8BitDo pads in Switch mode. Needs a
//!    USB handshake and a "full report" mode switch before it sends input.
//!  - Sony DualSense (054C:0CE6) and DualSense Edge (054C:0DF2), with rumble.
//! All of these are called from the USB task on the USB core.

void special_pads_set_targets(GamepadHost* host, const RumbleState* rumble);

//! @returns true if this HID interface is one of these pads (and it is now handled here)
bool special_pad_mount(uint8_t dev_addr, uint8_t instance, uint16_t vid, uint16_t pid);

//! @returns true if the report belonged to a pad handled here
bool special_pad_report(uint8_t dev_addr, uint8_t instance, const uint8_t* report, uint16_t len);

//! @returns true if the interface was handled here
bool special_pad_umount(uint8_t dev_addr, uint8_t instance);

//! Start-up sequences and rumble updates
void special_pads_task(uint64_t nowUs);

// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esphome/components/gsl3670/gsl3670_touchscreen.h"
#include "esphome_member.h"

namespace touch_firmware {

using esphome::gsl3670::GSL3670Touchscreen;

EXPOSE_ESPHOME_MEMBER(Firmware, GSL3670Touchscreen, const uint8_t *, firmware_);
// GSL3670Touchscreen stores the number of 132-byte firmware blocks in firmware_len_.
EXPOSE_ESPHOME_MEMBER(FirmwareBlocks, GSL3670Touchscreen, size_t, firmware_len_);

}  // namespace touch_firmware

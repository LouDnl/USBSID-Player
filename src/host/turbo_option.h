/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * turbo_option.h
 * Value of the --turbo option
 *
 * This file is part of USBSID-Player (https://github.com/LouDnl/USBSID-Player)
 * File author: LouD
 *
 * Copyright (c) 2026 LouD
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once
#ifndef _US_HOST_TURBO_OPTION_H_
#define _US_HOST_TURBO_OPTION_H_

#include <cctype>
#include <cstdlib>
#include <cstring>

#include "core/turbo.h"

namespace usbsid {

/**
 * @brief Read a turbo setting: a speed, or regs or bit with a start speed behind a colon
 *
 * @param text    what follows --turbo
 * @param config  mode and speed are set, bad line timing stays, untouched for any other text
 * @return false for another word or a speed outside kTurboSpeeds
 */
inline bool turbo_parse(const char * text, TurboConfig & config)
{
  TurboMode mode = TurboMode::Manual;
  unsigned long mhz = 1;
  if (!strncmp(text, "regs", 4)) {
    mode = TurboMode::Registers;
    text += 4;
  } else if (!strncmp(text, "bit", 3)) {
    mode = TurboMode::EnableBit;
    mhz = 64;
    text += 3;
  }
  if (mode == TurboMode::Manual || *text != '\0') {
    if (mode != TurboMode::Manual && *text++ != ':') return false;
    if (!isdigit(static_cast<unsigned char>(*text))) return false;
    char * end = nullptr;
    mhz = strtoul(text, &end, 10);
    if (*end != '\0' || mhz > 64 || turbo_speed_index(static_cast<unsigned>(mhz)) < 0) return false;
  }
  config.mode = mode;
  config.mhz = static_cast<uint8_t>(mhz);
  return true;
}

} /* namespace usbsid */

#endif /* _US_HOST_TURBO_OPTION_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * screen_text.h
 * C64 text screen grab: screen RAM as text, optional 24-bit ANSI colors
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
#ifndef _US_UTIL_SCREEN_TEXT_H_
#define _US_UTIL_SCREEN_TEXT_H_

#include <string>

#include "machine.h"
#include "types.h"

namespace usbsid {

/**
 * @brief Return name of C64 color, such as "red" or "light blue"
 *
 * @param c  color, low nybble used
 */
const char * c64_color_name(uint8_t c);

/**
 * @brief Grab 40x25 text screen
 *
 * Take screen base from $d018 and VIC bank. Map screen codes to uppercase set,
 * or lowercase set when $d018 bit 1 is set. Graphics become '#'
 *
 * @param machine  machine to read
 * @param ansi     true: 24-bit colors (Pepto palette) from color RAM and $d021,
 *                 reverse video on bit 7, $d020 border frame of 2 columns and
 *                 1 row, reset ending every line
 *                 false: plain 40 column text, no frame, no escapes
 * @return screen as newline terminated lines
 */
std::string screen_grab(Machine & machine, bool ansi);

} /* namespace usbsid */

#endif /* _US_UTIL_SCREEN_TEXT_H_ */

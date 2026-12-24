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
#include <vector>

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
 * @brief RGB of C64 color, in the Pepto palette unless c64_palette_chip() picked another
 *
 * @param c  color, low nybble used
 * @return pointer to 3 bytes, red green blue
 */
const uint8_t * c64_color_rgb(uint8_t c);

/**
 * @brief Take the palette of a VIC chip, from its measured luma levels
 *
 * @param model  chip, VideoModel::Count goes back to the Pepto palette
 */
void c64_palette_chip(VideoModel model);

/**
 * @brief Grab 40x25 text screen
 *
 * Take screen base from $d018 and VIC bank. Map screen codes to uppercase set,
 * or lowercase set when $d018 bit 1 is set. Plain text shows graphics as '#', '-',
 * '+' or '|'. With colors they are box, block and symbol characters (UTF-8) unless
 * ascii. Colors also follow the VIC mode: display off fills with border color, ECM
 * picks background from the code, multicolor text cells become shaded blocks
 *
 * @param machine  machine to read
 * @param ansi     true: 24-bit colors (c64_color_rgb) from color RAM and $d021,
 *                 reverse video on bit 7, $d020 border frame of 2 columns and
 *                 1 row, reset ending every line
 *                 false: plain 40 column text, no frame, no escapes
 * @param ascii    with colors: ASCII only, graphics as plain text does
 * @return screen as newline terminated lines
 */
std::string screen_grab(Machine & machine, bool ansi, bool ascii = false);

/**
 * @brief Name the VIC modes a text grab cannot show faithfully
 *
 * Comma separated: "screen off", "bitmap", "multicolor bitmap", "multicolor text",
 * "ECM", "custom charset". Empty for plain text mode with the character ROM
 *
 * @param machine  machine to read
 */
std::string screen_modes(Machine & machine);

/**
 * @brief Is screen untouched: all spaces, or BASIC power-on banner
 *
 * A SID file runs under player driver and draws nothing of its own, its screen
 * stays as kernal left it. Typing or a program that draws makes this false
 *
 * @param machine  machine to read
 */
bool screen_idle(Machine & machine);

/**
 * @brief Static USBSID-Pico logo in the layout of screen_grab(machine, true)
 *
 * 40x25 text cells with the same border frame, border and background colors read
 * from VIC, half block characters for logo and plain text under it.
 * Needs a terminal with UTF-8 and 24-bit colors, as the ANSI screen does
 *
 * @param machine  machine to read colors from
 * @param info     UTF-8 lines under the logo, first one bright, cut at 40 characters,
 *                 at most kLogoInfoRows are shown. Empty strings leave a blank row
 * @return screen as newline terminated lines
 */
std::string screen_logo(Machine & machine, const std::vector<std::string> & info = {});

/** @brief Text rows under the logo that screen_logo() fills with info lines */
constexpr int kLogoInfoRows = 5;

} /* namespace usbsid */

#endif /* _US_UTIL_SCREEN_TEXT_H_ */

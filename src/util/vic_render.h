/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_render.h
 * VIC-II picture renderer: color index frame from VIC registers, screen, character and sprite memory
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
#ifndef _US_UTIL_VIC_RENDER_H_
#define _US_UTIL_VIC_RENDER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "machine.h"

namespace usbsid {

/* Frame: 320x200 display window inside a border of 32 columns and 36 rows */
constexpr int kVicDisplayW = 320;
constexpr int kVicDisplayH = 200;
constexpr int kVicBorderX = 32;
constexpr int kVicBorderY = 36;
constexpr int kVicFrameW = kVicDisplayW + 2 * kVicBorderX;
constexpr int kVicFrameH = kVicDisplayH + 2 * kVicBorderY;

/**
 * @brief Switch per raster line capture of the VIC on or off
 *
 * Call with true before pictures are wanted (picture view, .ppm dump) and keep it on:
 * vic_render() needs one finished frame after the switch. Capture costs about a
 * millisecond per emulated frame and also sets $d01e and $d01f. Playback is unchanged
 * while it is off
 */
void vic_line_capture(Machine & machine, bool on);

/**
 * @brief Render picture VIC shows as color indices 0-15, kVicFrameW x kVicFrameH
 *
 * With line capture on (vic_line_capture) and a frame finished, the last complete frame
 * of the running VIC comes back: every raster line from its own register state (FLI,
 * raster splits, raster bars, scroll, multiplexed sprites, sprites over open borders,
 * open top, bottom and side borders, idle pattern). Limits: no interlace blend (the index
 * frame holds one picture), bank and RAM are read at the end of each line
 *
 * Without capture the code below runs: snapshot of registers and memory at call time,
 * raster splits, mid frame changes and multiplexed sprites do not show, opened borders
 * are not drawn, sprite collisions are not set. Reads memory through Mmu::vic_read(),
 * nothing is changed in the machine
 *
 * Standard and multicolor text, ECM, standard and multicolor bitmap draw. The three
 * invalid mode combinations draw black. Then 8 sprites (expand, multicolor, priority),
 * fine scroll, 38 column and 24 row windows and last the border over everything
 *
 * @param machine  machine to read
 * @return kVicFrameW * kVicFrameH color indices, row by row
 */
std::vector<uint8_t> vic_render(Machine & machine);

/**
 * @brief Encode a frame as binary PPM (P6, 24-bit RGB from c64_color_rgb())
 *
 * @param frame  color indices from vic_render()
 * @return file bytes
 */
std::string vic_frame_ppm(const std::vector<uint8_t> & frame);

/**
 * @brief Display window of a frame as half block rows with 24-bit colors
 *
 * Every character holds two vertical pixels (upper half block, foreground over
 * background). The 320x200 window keeps its shape: cols columns and cols * 5 / 16
 * rows, so 320 columns give 100 rows, 160 give 50 and 80 give 25. Each half takes the
 * commonest color of the pixels behind it, but a non-background color when it covers
 * a quarter of them, so 1 pixel lines and text stay readable
 *
 * @param frame       color indices from vic_render()
 * @param cols        columns wide, 16 to 320
 * @param background  color index of $d021, loses ties
 * @return rows without newline, each ending with a reset, empty for cols out of range
 */
std::vector<std::string> vic_halfblock(const std::vector<uint8_t> & frame, int cols, int background);

/** @brief How the picture is drawn in a terminal */
enum class PixelMode {
  Auto,    /* kitty graphics where the terminal has them, else half or braille by size */
  Half,    /* half blocks: 1 x 2 pixels per character */
  Braille, /* braille dots: 2 x 4 pixels per character, 2 colors per character */
  Kitty,   /* kitty graphics protocol: real pixels */
};

/** @brief Name for messages and options: auto, half, braille, kitty */
const char * pixel_mode_name(PixelMode mode);

/** @brief Parse a name from pixel_mode_name(), false when unknown */
bool pixel_mode_parse(const std::string & name, PixelMode & mode);

/** @brief Columns the picture may span: smallest and largest width for mode */
int picture_min_cols(PixelMode mode);
int picture_max_cols(PixelMode mode);

/**
 * @brief Display window as braille rows with 24-bit colors
 *
 * Every character holds 2 x 4 pixels: the commonest color of the 8 is the background,
 * the next one makes the dots, others take the nearer of both. cols columns and
 * cols * 5 / 16 rows like vic_halfblock(), so 160 columns give the full 320 x 200
 *
 * @param frame       color indices from vic_render()
 * @param cols        columns wide, 16 to 160
 * @param background  color index of $d021, preferred as background color of a character
 * @return rows without newline, each ending with a reset, empty for cols out of range
 */
std::vector<std::string> vic_braille(const std::vector<uint8_t> & frame, int cols, int background);

/**
 * @brief Display window as kitty graphics rows
 *
 * The first row starts with the image (RGB at scale times 320 x 200, replaces image 1
 * in place, cursor stays), every row holds cols spaces. Cells are cols x cols * 5 / 16.
 * Pixels go through a POSIX shared memory object (t=s, the terminal unlinks it) and fall
 * back to inline base64 chunks when shm fails, under SSH, with USBSID_KITTY_SHM=0 or off POSIX
 *
 * @param frame  color indices from vic_render()
 * @param cols   columns wide, 16 to 320
 * @param scale  pixels per C64 pixel sent, 1 to 4
 * @return rows without newline, empty for cols out of range
 */
std::vector<std::string> vic_kitty(const std::vector<uint8_t> & frame, int cols, int scale);

/** @brief Escape sequence that removes the image vic_kitty() draws */
std::string vic_kitty_clear(void);

/** @brief Does the terminal speak kitty graphics (Kitty, Ghostty, WezTerm), from environment */
bool vic_kitty_terminal(void);

} /* namespace usbsid */

#endif /* _US_UTIL_VIC_RENDER_H_ */

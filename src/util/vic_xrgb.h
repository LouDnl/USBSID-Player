/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_xrgb.h
 * Pixels of a VIC picture for a window or texture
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
#ifndef _US_UTIL_VIC_XRGB_H_
#define _US_UTIL_VIC_XRGB_H_

#include <cstddef>
#include <cstdint>

#include "screen_text.h"
#include "vic_render.h"

namespace usbsid {

/**
 * @brief Fill a color table from c64_color_rgb(), again after each c64_palette_chip()
 *
 * Both share one global palette: call them from one thread. Session never reads it, its
 * picture holds color indices, a palette can change while a session plays
 *
 * @param table  16 pixels, 0xffRRGGBB
 */
inline void vic_xrgb_table(uint32_t (&table)[16])
{
  for (uint8_t c = 0; c < 16; c++) {
    const uint8_t * rgb = c64_color_rgb(c);
    table[c] = 0xff000000u | (static_cast<uint32_t>(rgb[0]) << 16) |
               (static_cast<uint32_t>(rgb[1]) << 8) | rgb[2];
  }
}

/**
 * @brief Convert color indices to 32 bit pixels, XRGB8888 in host byte order
 *
 * @param frame   kVicFrameW * kVicFrameH color indices, as from vic_render()
 * @param table   pixel per color index
 * @param pixels  kVicFrameH rows of kVicFrameW pixels, aligned to 4 bytes
 * @param pitch   bytes from one row to the following, a multiple of 4
 */
inline void vic_frame_xrgb(const uint8_t * frame, const uint32_t (&table)[16], void * pixels, size_t pitch)
{
  for (int y = 0; y < kVicFrameH; y++) {
    uint32_t * row = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(pixels) + static_cast<size_t>(y) * pitch);
    for (int x = 0; x < kVicFrameW; x++) row[x] = table[*frame++ & 0x0f];
  }
}

} /* namespace usbsid */

#endif /* _US_UTIL_VIC_XRGB_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_palette.h
 * RGB of the 16 colors from luma levels: Pepto palette and one per VIC chip
 *
 * Header only: screen_text.cpp and the tests share it, CMake lists no extra file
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
#ifndef _US_UTIL_VIC_PALETTE_H_
#define _US_UTIL_VIC_PALETTE_H_

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "vic_timing.h"

namespace usbsid {

/**
 * @brief Luma of the 16 colors, linear in any unit, color 0 is black and color 1 full white
 *
 * Millivolts at the luma pin: Marko Makela, 656x-luminances.txt (1996), chips 6569R1, 6569R3, 6569R5,
 * 6567R56A and 6567R8. First revisions have 5 levels, later ones 9
 * 8565R2: 8 bit readings of an oscilloscope picture, VICE test program VICII/luma-levels
 */
struct VicLuma { uint16_t of[16]; };

constexpr VicLuma kLumaPepto = { { 0, 32, 10, 20, 12, 16, 8, 24, 12, 8, 16, 10, 15, 24, 15, 20 } };
constexpr VicLuma kLuma6569R1 = { { 630, 1850, 900, 1560, 1260, 1260, 900, 1560, 1260, 900, 1260, 900, 1260, 1560, 1260, 1560 } };
constexpr VicLuma kLuma6569R3 = { { 700, 1850, 1090, 1480, 1180, 1340, 1020, 1620, 1180, 1020, 1340, 1090, 1300, 1620, 1300, 1480 } };
constexpr VicLuma kLuma6569R5 = { { 540, 1850, 900, 1340, 980, 1150, 810, 1520, 980, 810, 1150, 900, 1110, 1520, 1110, 1340 } };
constexpr VicLuma kLuma6567R56A = { { 560, 1825, 840, 1500, 1180, 1180, 840, 1500, 1180, 840, 1180, 840, 1180, 1500, 1180, 1500 } };
constexpr VicLuma kLuma6567R8 = { { 590, 1825, 950, 1380, 1030, 1210, 860, 1560, 1030, 860, 1210, 950, 1160, 1560, 1160, 1380 } };
constexpr VicLuma kLuma8565R2 = { { 0, 255, 55, 130, 73, 101, 42, 173, 73, 42, 101, 55, 93, 173, 93, 130 } };

/** @brief Luma of a chip. Not measured: 8562 takes the levels of 8565, 6572 those of 6569 */
inline const VicLuma & vic_chip_luma(VideoModel model)
{
  switch (model) {
    case VideoModel::Ntsc6567R8:   return kLuma6567R8;
    case VideoModel::Ntsc6567R56A: return kLuma6567R56A;
#if !(defined(EMBEDDED) && EMBEDDED)
    case VideoModel::Pal8565:
    case VideoModel::Ntsc8562:     return kLuma8565R2;
    case VideoModel::Pal6569R1:    return kLuma6569R1;
    case VideoModel::Pal6569R5:    return kLuma6569R5;
#endif
    default:                       return kLuma6569R3;
  }
}

/**
 * @brief RGB of the 16 colors
 *
 * Philip Timmermann, "Calculating the color palette of the VIC II" (2001): hues in steps of 22.5
 * degrees at one amplitude, YUV to RGB, gamma 2.5 of a PAL screen to 2.2. kLumaPepto gives his palette
 *
 * @param luma  levels per color
 * @param rgb   set to red, green, blue per color
 */
inline void vic_palette(const VicLuma & luma, uint8_t (&rgb)[16][3])
{
  constexpr double kStep = 3.14159265358979323846 / 8, kAmplitude = 34.0081334493;
  constexpr double kGamma = 2.5 / 2.2;
  /* Hue in steps, -1 for greys */
  constexpr int kHue[16] = { -1, -1, 5, 13, 2, 10, 0, 8, 6, 7, 5, -1, -1, 10, 0, -1 };
  const double black = luma.of[0], white = luma.of[1];
  for (int i = 0; i < 16; i++) {
    const double y = 255.0 * (luma.of[i] - black) / (white - black);
    const double u = kHue[i] < 0 ? 0.0 : kAmplitude * std::cos(kStep * kHue[i]);
    const double v = kHue[i] < 0 ? 0.0 : kAmplitude * std::sin(kStep * kHue[i]);
    const double c[3] = { y + 1.140 * v, y - 0.396 * u - 0.581 * v, y + 2.029 * u };
    for (int n = 0; n < 3; n++) {
      const double level = std::min(std::max(c[n] / 255.0, 0.0), 1.0);
      rgb[i][n] = static_cast<uint8_t>(std::lround(255.0 * std::pow(level, kGamma)));
    }
  }
}

} /* namespace usbsid */

#endif /* _US_UTIL_VIC_PALETTE_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_timing.h
 * The four video standards and their chip revisions as data, sets
 * VIC timing and USBSID clock rate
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
#ifndef _US_VIC_VIC_TIMING_H_
#define _US_VIC_VIC_TIMING_H_

#include "types.h"

namespace usbsid {

enum class VideoModel : uint8_t {
  Pal6569 = 0,      /* PAL-B, the ordinary European C64 */
  Ntsc6567R8,       /* NTSC, the common revision */
  Ntsc6567R56A,     /* NTSC, early revision, one cycle shorter */
  PalN6572,         /* PAL-N, Drean */
#if !(defined(EMBEDDED) && EMBEDDED)
  Pal8565,          /* PAL, C64C */
  Ntsc8562,         /* NTSC, C64C */
  Pal6569R1,        /* PAL, first revision */
  Pal6569R5,        /* PAL, last revision before 8565 */
#endif
  Count
};

/* Chip revisions with a behavior of their own, embedded builds know the four standards only */
#if defined(EMBEDDED) && EMBEDDED
constexpr bool kVicRevisions = false;
#else
constexpr bool kVicRevisions = true;
#endif

/** @brief Behavior of single NMOS revisions */
enum class VicQuirk : uint8_t {
  None = 0,
  OldPenIrq,     /* Light pen interrupt only for a line held low at frame start */
  First6569,     /* Same, and sprite display switches on in time for X $163 */
  LateEcm,       /* A cleared ECM reaches a bitmap address one cycle late, like BMM */
};

struct VicTiming {
  uint16_t cycles_per_line;
  uint16_t lines_per_frame;
  uint32_t clock_hz;
  const char * name;
  uint8_t sprite_fetch;    /* Cycle of the pointer access of sprite 0, sprite n follows 2n cycles later */
  uint8_t sprite_display;  /* Cycle that switches sprite display on and loads MC */
  bool hmos;               /* 8565 and 8562: register writes reach colors, modes and fetches at other pixels */
  VicQuirk quirk;          /* What one revision does on top */
};

/* Cycles and lines per chip, clock rates as accepted by USBSID-Pico (DEFAULT, PAL, NTSC, DREAN, NTSC2) */
constexpr VicTiming kVicTiming[static_cast<uint8_t>(VideoModel::Count)] = {
  { 63, 312,  985248, "PAL 6569",         58, 58, false, VicQuirk::None },
  { 65, 263, 1022727, "NTSC 6567R8",      59, 59, false, VicQuirk::None },
  { 64, 262, 1022727, "NTSC 6567R56A",    59, 58, false, VicQuirk::OldPenIrq },
  { 65, 312, 1023440, "PAL-N 6572",       59, 59, false, VicQuirk::None },
#if !(defined(EMBEDDED) && EMBEDDED)
  { 63, 312,  985248, "PAL 8565",         58, 58, true,  VicQuirk::None },
  { 65, 263, 1022727, "NTSC 8562",        59, 59, true,  VicQuirk::None },
  { 63, 312,  985248, "PAL 6569R1",       58, 58, false, VicQuirk::First6569 },
  { 63, 312,  985248, "PAL 6569R5",       58, 58, false, VicQuirk::LateEcm },
#endif
};

/* Sprite DMA state, one bit or entry per sprite. Mos6569 owns it, the picture reads it */
struct VicSprites {
  uint8_t dma = 0;           /* Data accesses run, BA goes low for them */
  uint8_t display = 0;       /* Sprite shows on X match */
  uint8_t advance = 0xff;    /* Y expansion flip-flop, set: MCBASE takes MC over */
  uint8_t mcbase[8] = { 0 }; /* First data byte of the row */
  uint8_t mc[8] = { 0 };     /* Data counter past the accesses of the row */
};

US_ALWAYS_INLINE const VicTiming & vic_timing(VideoModel model)
{
  return kVicTiming[static_cast<uint8_t>(model)];
}

/** @brief True for a 50 Hz standard, PAL-N included */
US_ALWAYS_INLINE bool vic_is_pal(VideoModel model)
{
#if !(defined(EMBEDDED) && EMBEDDED)
  if (model == VideoModel::Ntsc8562) return false;
#endif
  return model != VideoModel::Ntsc6567R8 && model != VideoModel::Ntsc6567R56A;
}

/* Cycles in a frame, paces the play routine */
US_ALWAYS_INLINE uint32_t vic_cycles_per_frame(VideoModel model)
{
  const VicTiming & t = vic_timing(model);
  return static_cast<uint32_t>(t.cycles_per_line) * t.lines_per_frame;
}

} /* namespace usbsid */

#endif /* _US_VIC_VIC_TIMING_H_ */

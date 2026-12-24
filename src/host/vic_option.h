/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_option.h
 * Values of the --vic, --vsp-bug and --palette options, how a chip goes with -P and -N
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
#ifndef _US_HOST_VIC_OPTION_H_
#define _US_HOST_VIC_OPTION_H_

#include <cctype>
#include <cstdlib>
#include <cstring>

#include "vic_timing.h"

namespace usbsid {

struct VicChipName {
  const char * name;   /* As typed, lower case */
  VideoModel model;
};

constexpr VicChipName kVicChipNames[] = {
  { "6569",     VideoModel::Pal6569 },
  { "6569r1",   VideoModel::Pal6569R1 },
  { "6569r5",   VideoModel::Pal6569R5 },
  { "8565",     VideoModel::Pal8565 },
  { "6572",     VideoModel::PalN6572 },
  { "6567",     VideoModel::Ntsc6567R8 },
  { "6567r56a", VideoModel::Ntsc6567R56A },
  { "8562",     VideoModel::Ntsc8562 },
};

/**
 * @brief Read a chip name, upper or lower case
 *
 * @param text   what follows --vic
 * @param model  set to that chip, untouched for an unknown name
 * @return false for an unknown name
 */
inline bool vic_chip_parse(const char * text, VideoModel & model)
{
  for (const VicChipName & chip : kVicChipNames) {
    const char * a = text;
    const char * b = chip.name;
    while (*b != '\0' && tolower(static_cast<unsigned char>(*a)) == *b) { a++; b++; }
    if (*a == '\0' && *b == '\0') {
      model = chip.model;
      return true;
    }
  }
  return false;
}

/**
 * @brief True when a chip has the wanted video standard
 *
 * @param chip    model of --vic
 * @param wanted  model of -P, -N or a tune, VideoModel::Count for none
 */
inline bool vic_chip_fits(VideoModel chip, VideoModel wanted)
{
  return wanted == VideoModel::Count || vic_is_pal(chip) == vic_is_pal(wanted);
}

/**
 * @brief Read the seed of --vsp-bug, decimal or 0x and hex digits
 *
 * @param text  what follows the =
 * @param seed  set to that number, untouched when it is none
 * @return false for anything but a number of 32 bits
 */
inline bool vsp_seed_parse(const char * text, uint32_t & seed)
{
  const bool hex = text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
  const char * digits = hex ? text + 2 : text;
  if (!isxdigit(static_cast<unsigned char>(*digits))) return false;
  char * end = nullptr;
  const unsigned long long value = strtoull(digits, &end, hex ? 16 : 10);
  if (end == digits || *end != '\0' || value > 0xffffffffull) return false;
  seed = static_cast<uint32_t>(value);
  return true;
}

/**
 * @brief Read the name of a palette
 *
 * @param text  what follows --palette
 * @param chip  set to true for chip, false for pepto, untouched for an unknown name
 * @return false for an unknown name
 */
inline bool palette_parse(const char * text, bool & chip)
{
  if (!strcmp(text, "chip")) chip = true;
  else if (!strcmp(text, "pepto")) chip = false;
  else return false;
  return true;
}

} /* namespace usbsid */

#endif /* _US_HOST_VIC_OPTION_H_ */

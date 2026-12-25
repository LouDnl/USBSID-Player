/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * reu_option.h
 * Value of the --reu option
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
#ifndef _US_HOST_REU_OPTION_H_
#define _US_HOST_REU_OPTION_H_

#include <cctype>
#include <cstdlib>

#include "reu.h"

namespace usbsid {

/**
 * @brief Read the size of a RAM expansion: 128, 256, 512 or more KB, or MB with an m behind it
 *
 * @param text  what follows --reu
 * @param kb    set to that size, untouched for any other
 * @return false for anything but 128, 256, 512, 1m, 2m, 4m, 8m and 16m
 */
inline bool reu_size_parse(const char * text, uint32_t & kb)
{
  if (!isdigit(static_cast<unsigned char>(*text))) return false;
  char * end = nullptr;
  unsigned long value = strtoul(text, &end, 10);
  if (value > 16384) return false;
  if (*end == 'm' || *end == 'M') { value *= 1024; end++; }
  else if (*end == 'k' || *end == 'K') end++;
  if (*end != '\0' || !reu_size_valid(static_cast<uint32_t>(value))) return false;
  kb = static_cast<uint32_t>(value);
  return true;
}

} /* namespace usbsid */

#endif /* _US_HOST_REU_OPTION_H_ */

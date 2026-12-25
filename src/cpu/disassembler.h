/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * disassembler.h
 * 6502 instructions as text, undocumented ones included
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
#ifndef _US_CPU_DISASSEMBLER_H_
#define _US_CPU_DISASSEMBLER_H_

#include <stddef.h>

#include "types.h"

#if US_DEBUGGER

namespace usbsid {

/** @brief One instruction */
struct Disassembly {
  addr_t address = 0;
  data_t bytes[3] = {};
  uint8_t length = 1;         /* 1 to 3 */
  char text[16] = {};         /* "LDA ($12),Y", a byte that is cut off reads ".BYTE $12" */
  bool undocumented = false;  /* JAM included */
  bool has_target = false;
  addr_t target = 0;          /* Address in the operand: branch taken, base of an index, pointer of ($xx) */
};

/**
 * @brief Disassemble one instruction, needs no machine or session
 *
 * @param address  where it is
 * @param bytes    memory from there on
 * @param len      how much of it, 3 bytes are always enough
 * @return length 0 without a byte
 */
Disassembly disassemble(addr_t address, const data_t * bytes, size_t len);

/**
 * @brief Disassemble instructions that follow each other
 *
 * @param out  room for count of them
 * @return number of instructions
 */
size_t disassemble(addr_t address, const data_t * bytes, size_t len, Disassembly * out, size_t count);

} /* namespace usbsid */

#endif /* US_DEBUGGER */

#endif /* _US_CPU_DISASSEMBLER_H_ */

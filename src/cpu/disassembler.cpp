/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * disassembler.cpp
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

#include "disassembler.h"

#if US_DEBUGGER

#include <algorithm>
#include <cstdio>

#include "mos6510.h"

namespace usbsid {

namespace {

/* In order of Op */
constexpr const char * kNames[] = {
  "JAM",
  "LDA", "LDX", "LDY", "STA", "STX", "STY",
  "TAX", "TAY", "TXA", "TYA", "TSX", "TXS",
  "PHA", "PHP", "PLA", "PLP",
  "AND", "EOR", "ORA", "BIT",
  "ADC", "SBC", "CMP", "CPX", "CPY",
  "INC", "DEC", "INX", "INY", "DEX", "DEY",
  "ASL", "LSR", "ROL", "ROR",
  "CLC", "SEC", "CLI", "SEI", "CLV", "CLD", "SED",
  "JMP", "JSR", "RTS", "RTI", "BRK", "NOP",
  "BPL", "BMI", "BVC", "BVS", "BCC", "BCS", "BNE", "BEQ",
  "SLO", "RLA", "SRE", "RRA", "DCP", "ISC",
  "LAX", "SAX", "LAS",
  "ANC", "ALR", "ARR", "ANE", "LXA", "SBX",
  "SHA", "SHX", "SHY", "TAS",
};
static_assert(sizeof(kNames) / sizeof(kNames[0]) == static_cast<size_t>(Op::Tas) + 1, "one name per Op");

constexpr data_t kOpcodeNop = 0xea;
constexpr data_t kOpcodeSbcCopy = 0xeb;

uint8_t length_of(Mode mode)
{
  switch (mode) {
    case Mode::Imp: case Mode::Acc: case Mode::Stack:
      return 1;
    case Mode::Abs: case Mode::AbsX: case Mode::AbsY: case Mode::Ind:
      return 3;
    default:
      return 2;
  }
}

} /* namespace */

Disassembly disassemble(addr_t address, const data_t * bytes, size_t len)
{
  Disassembly d;
  d.address = address;
  if (bytes == nullptr || len == 0) {
    d.length = 0;
    return d;
  }
  const data_t opcode = bytes[0];
  const OpcodeInfo & info = Mos6510::decode(opcode);
  const uint8_t length = length_of(info.mode);
  if (len < length) {
    d.bytes[0] = opcode;
    snprintf(d.text, sizeof(d.text), ".BYTE $%02X", opcode);
    return d;
  }
  d.length = length;
  std::copy_n(bytes, length, d.bytes);
  d.undocumented = info.kind == Kind::Kil || info.op >= Op::Slo || opcode == kOpcodeSbcCopy ||
                   (info.op == Op::Nop && opcode != kOpcodeNop);

  const char * const name = kNames[static_cast<size_t>(info.op)];
  const unsigned lo = d.bytes[1];
  const unsigned word = lo | (static_cast<unsigned>(d.bytes[2]) << 8);
  const auto print = [&](const char * format, unsigned value) {
    const int n = snprintf(d.text, sizeof(d.text), "%s", name);
    snprintf(d.text + n, sizeof(d.text) - static_cast<size_t>(n), format, value);
  };
  d.has_target = length > 1 && info.mode != Mode::Imm;
  d.target = static_cast<addr_t>(length == 3 ? word : lo);
  switch (info.mode) {
    case Mode::Acc:  print(" A", 0); break;
    case Mode::Imm:  print(" #$%02X", lo); break;
    case Mode::Zp:   print(" $%02X", lo); break;
    case Mode::ZpX:  print(" $%02X,X", lo); break;
    case Mode::ZpY:  print(" $%02X,Y", lo); break;
    case Mode::Abs:  print(" $%04X", word); break;
    case Mode::AbsX: print(" $%04X,X", word); break;
    case Mode::AbsY: print(" $%04X,Y", word); break;
    case Mode::IndX: print(" ($%02X,X)", lo); break;
    case Mode::IndY: print(" ($%02X),Y", lo); break;
    case Mode::Ind:  print(" ($%04X)", word); break;
    case Mode::Rel:
      d.target = static_cast<addr_t>(address + 2 + static_cast<int8_t>(lo));
      print(" $%04X", d.target);
      break;
    default:
      print("", 0);
      break;
  }
  if (!d.has_target) d.target = 0;
  return d;
}

size_t disassemble(addr_t address, const data_t * bytes, size_t len, Disassembly * out, size_t count)
{
  size_t at = 0, n = 0;
  for (; bytes != nullptr && n < count && at < len; n++) {
    out[n] = disassemble(static_cast<addr_t>(address + at), bytes + at, len - at);
    at += out[n].length;
  }
  return n;
}

} /* namespace usbsid */

#endif /* US_DEBUGGER */

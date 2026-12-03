/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * screen_text.cpp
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

#include "screen_text.h"

#include <cstdio>

namespace usbsid {

namespace {

constexpr int kCols = 40;
constexpr int kRows = 25;
constexpr int kBorderCols = 2;
constexpr int kBorderRows = 1;

/* Pepto palette */
const uint8_t kPalette[16][3] = {
  { 0x00, 0x00, 0x00 }, { 0xff, 0xff, 0xff }, { 0x68, 0x37, 0x2b }, { 0x70, 0xa4, 0xb2 },
  { 0x6f, 0x3d, 0x86 }, { 0x58, 0x8d, 0x43 }, { 0x35, 0x28, 0x79 }, { 0xb8, 0xc7, 0x6f },
  { 0x6f, 0x4f, 0x25 }, { 0x43, 0x39, 0x00 }, { 0x9a, 0x67, 0x59 }, { 0x44, 0x44, 0x44 },
  { 0x6c, 0x6c, 0x6c }, { 0x9a, 0xd2, 0x84 }, { 0x6c, 0x5e, 0xb5 }, { 0x95, 0x95, 0x95 },
};

const char * const kColorNames[16] = {
  "black", "white", "red", "cyan", "purple", "green", "blue", "yellow",
  "orange", "brown", "light red", "dark grey", "grey", "light green", "light blue", "light grey",
};

/* Convert screen code (bit 7 stripped) to ASCII */
char glyph(uint8_t code, bool lower)
{
  if (code == 0x00) return '@';
  if (code <= 0x1a) return static_cast<char>((lower ? 'a' : 'A') + code - 1);
  if (code == 0x1b) return '[';
  if (code == 0x1c) return '#'; /* pound sign */
  if (code == 0x1d) return ']';
  if (code == 0x1e) return '^';
  if (code == 0x1f) return '<';
  if (code <= 0x3f) return static_cast<char>(code); /* space, digits, punctuation */
  if (code == 0x40) return '-';
  if (code == 0x5b) return '+';
  if (code == 0x5d) return '|';
  if (lower && code >= 0x41 && code <= 0x5a) return static_cast<char>('A' + code - 0x41);
  return '#';
}

struct Ansi {
  std::string out;
  int fg = -1;
  int bg = -1;

  void set(int f, int b)
  {
    char buf[40];
    if (f != fg) {
      snprintf(buf, sizeof(buf), "\x1b[38;2;%u;%u;%um", kPalette[f][0], kPalette[f][1], kPalette[f][2]);
      out += buf;
      fg = f;
    }
    if (b != bg) {
      snprintf(buf, sizeof(buf), "\x1b[48;2;%u;%u;%um", kPalette[b][0], kPalette[b][1], kPalette[b][2]);
      out += buf;
      bg = b;
    }
  }

  void end_line(void)
  {
    out += "\x1b[0m\n";
    fg = bg = -1;
  }

  void border_row(int border)
  {
    set(border, border);
    out.append(static_cast<size_t>(kCols + 2 * kBorderCols), ' ');
    end_line();
  }
};

} /* namespace */

const char * c64_color_name(uint8_t c)
{
  return kColorNames[c & 0x0f];
}

std::string screen_grab(Machine & machine, bool ansi)
{
  const data_t memptr = machine.vic().peek(0x18);
  const int border = machine.vic().peek(0x20) & 0x0f;
  const int background = machine.vic().peek(0x21) & 0x0f;
  const bool lower = (memptr & 0x02) != 0;
  const addr_t base = static_cast<addr_t>(
    ((machine.mmu().vic_bank() & 3) << 14) | (((memptr >> 4) & 0x0f) << 10));
  Ram & ram = machine.ram();

  std::string plain;
  Ansi a;

  if (ansi) for (int r = 0; r < kBorderRows; r++) a.border_row(border);
  for (int row = 0; row < kRows; row++) {
    if (ansi) {
      a.set(border, border);
      a.out.append(static_cast<size_t>(kBorderCols), ' ');
    }
    for (int col = 0; col < kCols; col++) {
      const int cell = row * kCols + col;
      const data_t code = ram.dma_read(static_cast<addr_t>((base + cell) & 0xffff));
      const char ch = glyph(code & 0x7f, lower);
      if (ansi) {
        int fg = ram.read_color(static_cast<addr_t>(cell)) & 0x0f;
        int bg = background;
        if (code & 0x80) { const int t = fg; fg = bg; bg = t; }
        a.set(fg, bg);
        a.out += ch;
      } else {
        plain += ch;
      }
    }
    if (ansi) {
      a.set(border, border);
      a.out.append(static_cast<size_t>(kBorderCols), ' ');
      a.end_line();
    } else {
      plain += '\n';
    }
  }
  if (ansi) for (int r = 0; r < kBorderRows; r++) a.border_row(border);

  return ansi ? a.out : plain;
}

} /* namespace usbsid */

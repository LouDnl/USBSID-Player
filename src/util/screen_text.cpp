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

#include "vic_palette.h"

#include <cstdio>
#include <algorithm>
#include <cstring>
#include <vector>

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

/* Palette of a chip once c64_palette_chip() picked one */
uint8_t chip_palette[16][3];
const uint8_t (* palette)[3] = kPalette;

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

/**
 * Screen codes 0x40-0x7f as UTF-8: graphics of the C64 character set, nearest box,
 * block and symbol characters. Approximate where Unicode has no exact twin
 */
const char * const kGraphics[64] = {
  /* 0x40 */ "\u2500", "\u2660", "\u2502", "\u2594", "\u2500", "\u2500", "\u2581", "\u2502",
  /* 0x48 */ "\u2502", "\u256e", "\u2570", "\u256f", "\u25e3", "\u2572", "\u2571", "\u25e2",
  /* 0x50 */ "\u25e4", "\u25cf", "\u2582", "\u2665", "\u258f", "\u256d", "\u2573", "\u25cb",
  /* 0x58 */ "\u2663", "\u2595", "\u2666", "\u253c", "\u2592", "\u2502", "\u03c0", "\u25e5",
  /* 0x60 */ " ",      "\u258c", "\u2584", "\u2594", "\u2581", "\u258e", "\u2592", "\u2595",
  /* 0x68 */ "\u2584", "\u25e5", "\u2590", "\u251c", "\u2597", "\u2514", "\u2510", "\u2582",
  /* 0x70 */ "\u250c", "\u2534", "\u252c", "\u2524", "\u258e", "\u258d", "\u258d", "\u2594",
  /* 0x78 */ "\u2580", "\u2583", "\u2713", "\u2596", "\u259d", "\u2518", "\u2598", "\u259a",
};

/* Convert screen code (bit 7 stripped) to UTF-8 */
std::string glyph_utf8(uint8_t code, bool lower)
{
  if (code == 0x1c) return "\u00a3";
  if (code == 0x1e) return "\u2191";
  if (code == 0x1f) return "\u2190";
  if (code >= 0x40) {
    /* Lowercase set has capitals on 0x41-0x5a */
    if (lower && code >= 0x41 && code <= 0x5a) return std::string(1, static_cast<char>('A' + code - 0x41));
    return kGraphics[code - 0x40];
  }
  return std::string(1, glyph(code, lower));
}

struct Ansi {
  std::string out;
  int fg = -1;
  int bg = -1;

  void set(int f, int b)
  {
    char buf[40];
    if (f != fg) {
      snprintf(buf, sizeof(buf), "\x1b[38;2;%u;%u;%um", palette[f][0], palette[f][1], palette[f][2]);
      out += buf;
      fg = f;
    }
    if (b != bg) {
      snprintf(buf, sizeof(buf), "\x1b[48;2;%u;%u;%um", palette[b][0], palette[b][1], palette[b][2]);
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

/* Logo bitmap: 40 x 14 pixels, two pixels per text row (half blocks), cut from artwork of 2433 x 815 units */
constexpr int kLogoPixelsX = 40;
constexpr int kLogoPixelsY = 14;
constexpr int kLogoRow = 6;   /* first text row of the logo */

/* Three bars, a disc and three stripes */
bool logo_pixel(int px, int py)
{
  const double x = 70.0 + (px + 0.5) * 2433.0 / kLogoPixelsX;
  const double y = 30.0 + (py + 0.5) * 815.0 / kLogoPixelsY;
  static const double kBarsX[3][2] = { { 70, 289 }, { 347, 566 }, { 624, 842 } };
  for (const auto & bar : kBarsX) if (x >= bar[0] && x <= bar[1]) return true;
  const double dx = x - 1287.0;
  const double dy = y - 437.0;
  if (dx * dx + dy * dy <= 405.0 * 405.0) return true;
  static const double kStripesY[3][2] = { { 30, 268 }, { 328, 546 }, { 605, 845 } };
  if (x >= 1731 && x <= 2503) {
    for (const auto & stripe : kStripesY) if (y >= stripe[0] && y <= stripe[1]) return true;
  }
  return false;
}

} /* namespace */

const char * c64_color_name(uint8_t c)
{
  return kColorNames[c & 0x0f];
}

const uint8_t * c64_color_rgb(uint8_t c)
{
  return palette[c & 0x0f];
}

void c64_palette_chip(VideoModel model)
{
  if (model == VideoModel::Count) {
    palette = kPalette;
    return;
  }
  vic_palette(vic_chip_luma(model), chip_palette);
  palette = chip_palette;
}

std::string screen_grab(Machine & machine, bool ansi, bool ascii)
{
  const data_t memptr = machine.vic().peek(0x18);
  const data_t ctrl1 = machine.vic().peek(0x11);
  const data_t ctrl2 = machine.vic().peek(0x16);
  const int border = machine.vic().peek(0x20) & 0x0f;
  const int background = machine.vic().peek(0x21) & 0x0f;
  const bool lower = (memptr & 0x02) != 0;
  const bool ecm = (ctrl1 & 0x40) != 0;
  const bool bitmap = (ctrl1 & 0x20) != 0;
  const bool display_on = (ctrl1 & 0x10) != 0;
  const bool multicolor = (ctrl2 & 0x10) != 0 && !bitmap;
  /* Bank relative, vic_read() adds bank and character ROM overlay */
  const addr_t base = static_cast<addr_t>(((memptr >> 4) & 0x0f) << 10);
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
      const data_t code = machine.mmu().vic_read(static_cast<addr_t>(base + cell));
      if (ansi) {
        /* Display off: VIC draws border color over the whole screen */
        if (!display_on) { a.set(border, border); a.out += ' '; continue; }
        const int color = ram.read_color(static_cast<addr_t>(cell)) & 0x0f;
        int fg = color;
        int bg = background;
        std::string text;
        if (ecm) {
          /* Bits 6 and 7 pick background 0-3 and the glyph has 64 codes */
          bg = machine.vic().peek(static_cast<addr_t>(0x21 + ((code >> 6) & 3))) & 0x0f;
          text = ascii ? std::string(1, glyph(code & 0x3f, lower)) : glyph_utf8(code & 0x3f, lower);
        } else {
          text = ascii ? std::string(1, glyph(code & 0x7f, lower)) : glyph_utf8(code & 0x7f, lower);
          if (code & 0x80) { fg = bg; bg = color; }
        }
        /* Multicolor cell has 2 bit pixels, no character to show: shaded block */
        if (multicolor && (color & 0x08)) {
          text = ascii ? "%" : "\u2592";
          fg = color & 0x07;
          bg = background;
        }
        a.set(fg, bg);
        a.out += text;
      } else {
        plain += glyph(code & 0x7f, lower);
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

std::string screen_modes(Machine & machine)
{
  const data_t memptr = machine.vic().peek(0x18);
  const data_t ctrl1 = machine.vic().peek(0x11);
  const data_t ctrl2 = machine.vic().peek(0x16);
  const bool bitmap = (ctrl1 & 0x20) != 0;
  const bool multicolor = (ctrl2 & 0x10) != 0;
  std::vector<std::string> notes;

  if ((ctrl1 & 0x10) == 0) notes.push_back("screen off");
  if (bitmap) notes.push_back(multicolor ? "multicolor bitmap" : "bitmap");
  else if (multicolor) notes.push_back("multicolor text");
  if (ctrl1 & 0x40) notes.push_back("ECM");
  if (!bitmap) {
    /* Character ROM shows at $1000-$1fff of banks 0 and 2 only */
    const unsigned chars = ((memptr >> 1) & 0x07u) << 11;
    const bool rom = ((machine.mmu().vic_bank() & 1u) == 0) && (chars == 0x1000 || chars == 0x1800);
    if (!rom) notes.push_back("custom charset");
  }

  std::string out;
  for (const std::string & note : notes) out += (out.empty() ? "" : ", ") + note;
  return out;
}

bool screen_idle(Machine & machine)
{
  const std::string plain = screen_grab(machine, false);
  if (plain.size() < static_cast<size_t>(kRows) * (kCols + 1)) return false;
  const auto row = [&](int r) { return plain.substr(static_cast<size_t>(r) * (kCols + 1), kCols); };
  const auto empty = [&](int r) { return row(r).find_first_not_of(' ') == std::string::npos; };

  bool all_empty = true;
  for (int r = 0; r < kRows && all_empty; r++) all_empty = empty(r);
  if (all_empty) return true;

  /* Power-on banner: rows 1, 3 and 5, every other row empty */
  if (row(1).find("**** COMMODORE 64 BASIC V2 ****") == std::string::npos) return false;
  if (row(3).compare(0, 15, " 64K RAM SYSTEM") != 0) return false;
  if (row(5).compare(0, 6, "READY.") != 0) return false;
  for (int r = 0; r < kRows; r++) {
    if (r == 1 || r == 3 || r == 5) continue;
    if (!empty(r)) return false;
  }
  return true;
}

/** @brief Split UTF-8 text into characters, at most limit of them */
static std::vector<std::string> utf8_cells(const std::string & text, size_t limit)
{
  std::vector<std::string> cells;
  for (size_t i = 0; i < text.size() && cells.size() < limit;) {
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    size_t len = 1;
    if (lead >= 0xf0) len = 4; else if (lead >= 0xe0) len = 3; else if (lead >= 0xc0) len = 2;
    len = std::min(len, text.size() - i);
    cells.push_back(text.substr(i, len));
    i += len;
  }
  return cells;
}

std::string screen_logo(Machine & machine, const std::vector<std::string> & info)
{
  const int border = machine.vic().peek(0x20) & 0x0f;
  const int background = machine.vic().peek(0x21) & 0x0f;
  /* White logo, black on white background */
  const int ink = (background == 1) ? 0 : 1;
  const int text_ink = (background == 15) ? 11 : 15;

  std::string cell[kRows][kCols];
  int color[kRows][kCols];
  for (int r = 0; r < kRows; r++) {
    for (int c = 0; c < kCols; c++) { cell[r][c] = " "; color[r][c] = ink; }
  }

  for (int tr = 0; tr < kLogoPixelsY / 2; tr++) {
    for (int c = 0; c < kLogoPixelsX; c++) {
      const bool top = logo_pixel(c, tr * 2);
      const bool bottom = logo_pixel(c, tr * 2 + 1);
      if (top && bottom) cell[kLogoRow + tr][c] = "\xe2\x96\x88";       /* full block */
      else if (top) cell[kLogoRow + tr][c] = "\xe2\x96\x80";            /* upper half */
      else if (bottom) cell[kLogoRow + tr][c] = "\xe2\x96\x84";         /* lower half */
    }
  }

  const auto centered = [&](int r, const char * text, int ink_color) {
    const int len = static_cast<int>(strlen(text));
    const int at = (kCols - len) / 2;
    for (int i = 0; i < len; i++) { cell[r][at + i] = std::string(1, text[i]); color[r][at + i] = ink_color; }
  };
  centered(kLogoRow + kLogoPixelsY / 2 + 2, "USBSID-Pico", ink);
  centered(kLogoRow + kLogoPixelsY / 2 + 4, "usbsid.nl", text_ink);

  /* Tune info centered under the logo text, title in logo ink, rest dimmer */
  const int info_row = kLogoRow + kLogoPixelsY / 2 + 6;
  for (size_t n = 0; n < info.size() && n < static_cast<size_t>(kLogoInfoRows); n++) {
    const int r = info_row + static_cast<int>(n);
    if (r >= kRows) break;
    const std::vector<std::string> chars = utf8_cells(info[n], kCols);
    const int at = (kCols - static_cast<int>(chars.size())) / 2;
    for (size_t i = 0; i < chars.size(); i++) {
      cell[r][at + static_cast<int>(i)] = chars[i];
      color[r][at + static_cast<int>(i)] = (n == 0) ? ink : text_ink;
    }
  }

  Ansi a;
  for (int r = 0; r < kBorderRows; r++) a.border_row(border);
  for (int row = 0; row < kRows; row++) {
    a.set(border, border);
    a.out.append(static_cast<size_t>(kBorderCols), ' ');
    for (int col = 0; col < kCols; col++) {
      a.set(color[row][col], background);
      a.out += cell[row][col];
    }
    a.set(border, border);
    a.out.append(static_cast<size_t>(kBorderCols), ' ');
    a.end_line();
  }
  for (int r = 0; r < kBorderRows; r++) a.border_row(border);
  return a.out;
}

} /* namespace usbsid */

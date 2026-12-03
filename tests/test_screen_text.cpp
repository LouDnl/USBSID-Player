/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_screen_text.cpp
 * Text screen grab: character map, reverse video, lowercase set, colors, border, plain mode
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

#include <cstdio>
#include <string>

#include "machine.h"
#include "screen_text.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

const char * const kEsc = "\x1b";

void put(Machine & m, int cell, data_t code, data_t color)
{
  m.ram().dma_write(static_cast<addr_t>(0x0400 + cell), code);
  m.ram().write_color(static_cast<addr_t>(cell), color);
}

/* Blank screen of machine, no ROMs involved */
void blank(Machine & m)
{
  for (int i = 0; i < 1000; i++) put(m, i, 0x20, 1);
  m.vic().io_write(0x20, 14);
  m.vic().io_write(0x21, 6);
  m.vic().io_write(0x18, 0x14);
}

std::string line_of(const std::string & s, int n)
{
  size_t pos = 0;
  for (int i = 0; i < n; i++) pos = s.find('\n', pos) + 1;
  return s.substr(pos, s.find('\n', pos) - pos);
}

void test_color_names(void)
{
  US_CHECK_EQ_STR(c64_color_name(0), "black", "color 0");
  US_CHECK_EQ_STR(c64_color_name(2), "red", "color 2");
  US_CHECK_EQ_STR(c64_color_name(5), "green", "color 5");
  US_CHECK_EQ_STR(c64_color_name(7), "yellow", "color 7");
  US_CHECK_EQ_STR(c64_color_name(14), "light blue", "color 14");
  US_CHECK_EQ_STR(c64_color_name(0x12), "red", "high nybble ignored");
}

void test_char_map_plain(void)
{
  Machine m;
  blank(m);
  const char text[] = "HELLO 123.?";
  /* screen codes: H=8 E=5 L=12 L=12 O=15 space 1,2,3 . ? */
  const data_t codes[] = { 8, 5, 12, 12, 15, 0x20, 0x31, 0x32, 0x33, 0x2e, 0x3f };
  for (size_t i = 0; i < sizeof(codes); i++) put(m, static_cast<int>(i), codes[i], 1);
  put(m, 40, 0x00, 1);  /* @ */
  put(m, 41, 0x1b, 1);  /* [ */
  put(m, 42, 0x1d, 1);  /* ] */
  put(m, 43, 0x40, 1);  /* horizontal line */
  put(m, 44, 0x5d, 1);  /* vertical line */
  put(m, 45, 0x5e, 1);  /* unmapped graphic */
  const std::string s = screen_grab(m, false);
  US_CHECK_EQ_U(s.size(), 25u * 41u, "plain size");
  US_CHECK(s.find(kEsc) == std::string::npos, "plain has no escapes");
  US_CHECK_EQ_STR(line_of(s, 0).substr(0, 11).c_str(), text, "line 0 text");
  US_CHECK_EQ_U(line_of(s, 0).size(), 40u, "line 0 width");
  US_CHECK_EQ_STR(line_of(s, 1).substr(0, 6).c_str(), "@[]-|#", "line 1 map");
}

void test_reverse(void)
{
  Machine m;
  blank(m);
  put(m, 0, 0x81, 5);  /* reverse A, fg green */
  const std::string plain = screen_grab(m, false);
  US_CHECK(plain[0] == 'A', "reverse maps to base glyph in plain mode, got %c", plain[0]);
  const std::string a = screen_grab(m, true);
  /* expect swapped cell colors: fg = $d021 (blue 53;40;121),
   * bg = green (88;141;67) */
  const std::string want = "\x1b[38;2;53;40;121m\x1b[48;2;88;141;67mA";
  US_CHECK(a.find(want) != std::string::npos, "reverse swaps colors");
}

void test_lowercase(void)
{
  Machine m;
  blank(m);
  put(m, 0, 1, 1);     /* a / A */
  put(m, 1, 0x41, 1);  /* graphic / A in lowercase set */
  const std::string up = screen_grab(m, false);
  US_CHECK(up[0] == 'A', "uppercase set code 1, got %c", up[0]);
  US_CHECK(up[1] == '#', "uppercase set code $41, got %c", up[1]);
  m.vic().io_write(0x18, 0x16);
  const std::string lo = screen_grab(m, false);
  US_CHECK(lo[0] == 'a', "lowercase set code 1, got %c", lo[0]);
  US_CHECK(lo[1] == 'A', "lowercase set code $41, got %c", lo[1]);
}

void test_screen_base(void)
{
  Machine m;
  blank(m);
  m.ram().dma_write(0x0800, 0x08); /* H at $0800 */
  m.vic().io_write(0x18, 0x24);    /* screen at $0800 */
  const std::string s = screen_grab(m, false);
  US_CHECK(s[0] == 'H', "screen base from $d018, got %c", s[0]);
}

void test_colors_and_border(void)
{
  Machine m;
  blank(m);
  put(m, 0, 0x08, 2);  /* red H on blue */
  const std::string s = screen_grab(m, true);
  US_CHECK(s.find("\x1b[38;2;104;55;43m\x1b[48;2;53;40;121mH") != std::string::npos, "cell fg red, bg blue");
  /* border light blue 108;94;181 */
  US_CHECK(s.find("\x1b[38;2;108;94;181m\x1b[48;2;108;94;181m") == 0, "top border row");
  size_t lines = 0;
  for (char c : s) if (c == '\n') lines++;
  US_CHECK_EQ_U(lines, 27u, "frame rows");
  size_t resets = 0;
  for (size_t p = s.find("\x1b[0m\n"); p != std::string::npos; p = s.find("\x1b[0m\n", p + 1)) resets++;
  US_CHECK_EQ_U(resets, 27u, "reset at every line end");
  /* expect 2 border columns before cell on second line */
  const std::string row = line_of(s, 1);
  const std::string lead = "\x1b[38;2;108;94;181m\x1b[48;2;108;94;181m  ";
  US_CHECK(row.compare(0, lead.size(), lead) == 0, "left border 2 columns");
  /* change border, check frame follows */
  m.vic().io_write(0x20, 2);
  const std::string r = screen_grab(m, true);
  US_CHECK(r.find("\x1b[48;2;104;55;43m  ") != std::string::npos, "border red");
  US_CHECK(r.find("108;94;181") == std::string::npos, "old border gone");
}

} /* namespace */

int us_test_screen_text(void)
{
  US_TEST_BEGIN("util/screen_text");

  test_color_names();
  test_char_map_plain();
  test_reverse();
  test_lowercase();
  test_screen_base();
  test_colors_and_border();

  US_TEST_END("util/screen_text");
}

US_TEST_MAIN(us_test_screen_text)

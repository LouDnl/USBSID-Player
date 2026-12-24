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
#include <cstring>
#include <set>
#include <string>

#include "machine.h"
#include "screen_text.h"
#include "test_common.h"
#include "tests.h"
#include "vic_palette.h"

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

void test_palettes(void)
{
  /* Pepto is the default, its formula gives equal bytes */
  uint8_t rgb[16][3];
  vic_palette(kLumaPepto, rgb);
  for (int c = 0; c < 16; c++) US_CHECK(memcmp(rgb[c], c64_color_rgb(static_cast<uint8_t>(c)), 3) == 0, "Pepto color %d", c);

  const auto levels = [](VideoModel model) {
    const VicLuma & l = vic_chip_luma(model);
    return std::set<int>(l.of, l.of + 16).size();
  };
  US_CHECK_EQ_U(levels(VideoModel::Pal6569R1), 5u, "6569R1 has 5 levels");
  US_CHECK_EQ_U(levels(VideoModel::Ntsc6567R56A), 5u, "6567R56A has 5 levels");
  for (const VideoModel model : { VideoModel::Pal6569, VideoModel::Pal6569R5, VideoModel::Ntsc6567R8, VideoModel::Pal8565,
                                  VideoModel::Ntsc8562, VideoModel::PalN6572 }) {
    US_CHECK_EQ_U(levels(model), 9u, "later chips have 9 levels");
  }

  c64_palette_chip(VideoModel::Pal6569R1);
  US_CHECK(memcmp(c64_color_rgb(0), "\x00\x00\x00", 3) == 0 && memcmp(c64_color_rgb(1), "\xff\xff\xff", 3) == 0, "black and white stay");
  US_CHECK(memcmp(c64_color_rgb(11), c64_color_rgb(12), 3) != 0, "greys differ");
  US_CHECK(memcmp(c64_color_rgb(6), rgb[6], 3) != 0, "blue of 6569R1 is not Pepto blue");
  c64_palette_chip(VideoModel::Count);
  US_CHECK(memcmp(c64_color_rgb(6), rgb[6], 3) == 0, "back to Pepto");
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

void test_modes_and_glyphs(void)
{
  Machine m;
  blank(m);
  m.vic().io_write(0x11, 0x1b);  /* text, display on */
  m.vic().io_write(0x16, 0xc8);
  US_CHECK_EQ_STR(screen_modes(m).c_str(), "", "plain text mode has no note");

  /* Graphics: UTF-8 with colors, ASCII on request, plain text unchanged */
  put(m, 0, 0x40, 1);  /* horizontal line */
  put(m, 1, 0x53, 1);  /* heart */
  put(m, 2, 0x5e, 1);  /* pi */
  put(m, 3, 0x1c, 1);  /* pound */
  const std::string uni = screen_grab(m, true);
  US_CHECK(uni.find("\xe2\x94\x80") != std::string::npos, "line as box character");
  US_CHECK(uni.find("\xe2\x99\xa5") != std::string::npos, "heart as symbol");
  US_CHECK(uni.find("\xcf\x80") != std::string::npos, "pi as symbol");
  US_CHECK(uni.find("\xc2\xa3") != std::string::npos, "pound sign");
  const std::string asc = screen_grab(m, true, true);
  US_CHECK(asc.find("\xe2\x94\x80") == std::string::npos, "ascii has no box character");
  US_CHECK(asc.find("\xe2\x99\xa5") == std::string::npos, "ascii has no heart");
  US_CHECK(screen_grab(m, false)[1] == '#', "plain text keeps # for graphics");

  /* Lowercase set: capitals come back on 0x41-0x5a */
  m.vic().io_write(0x18, 0x16);
  put(m, 4, 0x41, 1);
  US_CHECK(screen_grab(m, false)[4] == 'A', "capital in lowercase set");
  m.vic().io_write(0x18, 0x14);

  /* Display off: border color over everything, plain text untouched */
  put(m, 5, 0x08, 2);
  m.vic().io_write(0x11, 0x0b);
  US_CHECK_EQ_STR(screen_modes(m).c_str(), "screen off", "display off noted");
  const std::string off = screen_grab(m, true);
  US_CHECK(off.find("H") == std::string::npos, "display off hides the text");
  US_CHECK(screen_grab(m, false)[5] == 'H', "plain text still reads screen RAM");
  m.vic().io_write(0x11, 0x1b);

  /* ECM: bits 6 and 7 pick background, glyph uses 6 bits */
  m.vic().io_write(0x11, 0x5b);
  m.vic().io_write(0x22, 5);   /* background 1 green */
  m.vic().io_write(0x23, 2);   /* background 2 red */
  put(m, 6, 0x48, 1);          /* H, background 1 */
  put(m, 7, 0x88, 1);          /* H, background 2 */
  const std::string ecm = screen_grab(m, true);
  US_CHECK(ecm.find("\x1b[48;2;88;141;67mH") != std::string::npos, "ECM background 1");
  US_CHECK(ecm.find("\x1b[48;2;104;55;43mH") != std::string::npos, "ECM background 2");
  US_CHECK_EQ_STR(screen_modes(m).c_str(), "ECM", "ECM noted");
  m.vic().io_write(0x11, 0x1b);

  /* Multicolor text: cells with color bit 3 become shaded blocks, others stay text */
  m.vic().io_write(0x16, 0xd8);
  put(m, 8, 0x08, 9);          /* multicolor cell, color 1 */
  put(m, 9, 0x08, 2);          /* hires cell */
  const std::string mc = screen_grab(m, true);
  US_CHECK(mc.find("\xe2\x96\x92") != std::string::npos, "multicolor cell is a shaded block");
  US_CHECK(mc.find("H") != std::string::npos, "hires cell stays text");
  US_CHECK_EQ_STR(screen_modes(m).c_str(), "multicolor text", "multicolor text noted");
  m.vic().io_write(0x16, 0xc8);

  /* Bitmap and custom charset */
  m.vic().io_write(0x11, 0x3b);
  US_CHECK_EQ_STR(screen_modes(m).c_str(), "bitmap", "bitmap noted");
  m.vic().io_write(0x16, 0xd8);
  US_CHECK_EQ_STR(screen_modes(m).c_str(), "multicolor bitmap", "multicolor bitmap noted");
  m.vic().io_write(0x16, 0xc8);
  m.vic().io_write(0x11, 0x1b);
  m.vic().io_write(0x18, 0x1c);  /* charset at $3000, RAM */
  US_CHECK_EQ_STR(screen_modes(m).c_str(), "custom charset", "RAM charset noted");
}

} /* namespace */

void put_text(Machine & m, int row, const char * text)
{
  for (int i = 0; text[i] != '\0'; i++) {
    const char ch = text[i];
    data_t code = 0x20;
    if (ch >= 'A' && ch <= 'Z') code = static_cast<data_t>(ch - 'A' + 1);
    else if (ch >= '0' && ch <= '9') code = static_cast<data_t>(ch);
    else if (ch == '*' || ch == '.') code = static_cast<data_t>(ch);
    put(m, row * 40 + i, code, 14);
  }
}

void test_idle_and_logo(void)
{
  Machine m;
  blank(m);
  US_CHECK(screen_idle(m), "blank screen is idle");

  /* Power-on banner */
  put_text(m, 1, "    **** COMMODORE 64 BASIC V2 ****");
  put_text(m, 3, " 64K RAM SYSTEM  38911 BASIC BYTES FREE");
  put_text(m, 5, "READY.");
  US_CHECK(screen_idle(m), "power-on banner is idle");

  /* Typed text or any drawing ends it */
  put_text(m, 7, "PRINT");
  US_CHECK(!screen_idle(m), "typed text is not idle");
  put_text(m, 7, "     ");
  US_CHECK(screen_idle(m), "text removed is idle again");
  put(m, 999, 0x81, 1);
  US_CHECK(!screen_idle(m), "one drawn cell is not idle");

  /* Logo has frame of ANSI screen: border row, 25 rows, border row */
  blank(m);
  const std::string logo = screen_logo(m);
  const std::string grab = screen_grab(m, true);
  int logo_lines = 0, grab_lines = 0;
  for (char c : logo) if (c == '\n') logo_lines++;
  for (char c : grab) if (c == '\n') grab_lines++;
  US_CHECK_EQ_U(static_cast<unsigned>(logo_lines), static_cast<unsigned>(grab_lines), "logo has the screen rows");
  US_CHECK(logo.find("\xe2\x96\x88") != std::string::npos, "logo has full blocks");
  US_CHECK(logo.find("\xe2\x96\x80") != std::string::npos || logo.find("\xe2\x96\x84") != std::string::npos,
           "logo has half blocks");
  US_CHECK(logo.find("USBSID-Pico") != std::string::npos, "logo has the name");
  US_CHECK(logo.find("usbsid.nl") != std::string::npos, "logo has the site");
  US_CHECK(logo.find("\x1b[48;2;") != std::string::npos, "logo is colored");
  US_CHECK(logo.find("Commando") == std::string::npos, "no info lines without info");

  /* Info lines: same rows, UTF-8 kept, long lines cut at 40 characters */
  const std::vector<std::string> info = { "Commando", "Rob Hubbard", "1985 Elite",
                                          "", "song 1/1  PSID  PAL  1 SID",
                                          "line six is not shown" };
  const std::string with = screen_logo(m, info);
  int with_lines = 0;
  for (char c : with) if (c == '\n') with_lines++;
  US_CHECK_EQ_U(static_cast<unsigned>(with_lines), static_cast<unsigned>(grab_lines), "info keeps the rows");
  US_CHECK(with.find("Commando") != std::string::npos, "title shown");
  US_CHECK(with.find("Rob Hubbard") != std::string::npos, "author shown");
  US_CHECK(with.find("song 1/1  PSID  PAL  1 SID") != std::string::npos, "song line shown");
  US_CHECK(with.find("line six") == std::string::npos, "rows past the limit are dropped");
  const std::string utf = screen_logo(m, { std::string("Zo\xc3\xab") + std::string(60, 'x') });
  US_CHECK(utf.find("Zo\xc3\xab") != std::string::npos, "multi byte character kept whole");
  US_CHECK(utf.find(std::string(37, 'x')) != std::string::npos &&
           utf.find(std::string(38, 'x')) == std::string::npos, "long line cut at 40 characters");
}

int us_test_screen_text(void)
{
  US_TEST_BEGIN("util/screen_text");

  test_color_names();
  test_palettes();
  test_char_map_plain();
  test_reverse();
  test_lowercase();
  test_screen_base();
  test_colors_and_border();
  test_modes_and_glyphs();
  test_idle_and_logo();

  US_TEST_END("util/screen_text");
}

US_TEST_MAIN(us_test_screen_text)

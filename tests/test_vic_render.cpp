/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_vic_render.cpp
 * Tests for the VIC picture renderer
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

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#define TEST_KITTY_SHM 1
#endif

#include "machine.h"
#include "machine_harness.h"
#include "player.h"
#include "sid_backend.h"
#include "screen_text.h"
#include "test_common.h"
#include "tests.h"
#include "vic_render.h"

using namespace usbsid;
using namespace us_test;

namespace {

bool starts(const std::string & text, const char * prefix)
{
  return text.compare(0, strlen(prefix), prefix) == 0;
}

/* Pixel of the display window, 0-319 across and 0-199 down */
uint8_t px(const std::vector<uint8_t> & frame, int x, int y)
{
  return frame[static_cast<size_t>(y + kVicBorderY) * kVicFrameW + static_cast<size_t>(x + kVicBorderX)];
}

/* Machine in text mode: screen $0400, characters and bitmap at $2000, sprites at $3000, no ROMs */
void setup(Machine & m)
{
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 0);
  for (addr_t a = 0x2000; a < 0x4000; a++) m.ram().dma_write(a, 0);
  for (int i = 0; i < 1000; i++) m.ram().write_color(static_cast<addr_t>(i), 0);
  m.vic().io_write(0x11, 0x1b);
  m.vic().io_write(0x16, 0xc8);
  m.vic().io_write(0x18, 0x18);
  m.vic().io_write(0x15, 0);
  m.vic().io_write(0x20, 14);
  m.vic().io_write(0x21, 6);
  m.vic().io_write(0x22, 3);
  m.vic().io_write(0x23, 4);
  /* Opcode a late bad line halts the CPU on */
  m.cpu().pc(0xc000);
  m.ram().dma_write(0xc000, 0xff);
}

void test_display_off(void)
{
  Machine m;
  setup(m);
  m.vic().io_write(0x11, 0x0b);
  const std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(f.size(), static_cast<size_t>(kVicFrameW) * kVicFrameH, "frame size");
  bool all = true;
  for (uint8_t c : f) all = all && (c == 14);
  US_CHECK(all, "display off is all border");
}

void test_text_modes(void)
{
  Machine m;
  setup(m);
  const std::vector<uint8_t> blank = vic_render(m);
  US_CHECK_EQ_U(px(blank, 100, 100), 6u, "blank text is background");
  US_CHECK_EQ_U(blank[0], 14u, "border color");
  US_CHECK_EQ_U(blank[static_cast<size_t>(kVicBorderY) * kVicFrameW + kVicBorderX - 1], 14u, "border left of window");

  /* Standard text: glyph 1 line 0 has the leftmost pixel set */
  m.ram().dma_write(0x0400, 1);
  m.ram().dma_write(0x2008, 0x80);
  m.ram().write_color(0, 5);
  std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 5u, "text pixel set is color RAM color");
  US_CHECK_EQ_U(px(f, 1, 0), 6u, "text pixel clear is background");
  US_CHECK_EQ_U(px(f, 0, 1), 6u, "line 1 has no bits");

  /* Multicolor text: bit 3 of color RAM marks a multicolor cell */
  m.vic().io_write(0x16, 0xd8);
  m.ram().dma_write(0x2008, 0x6c);  /* pairs 01 10 11 00 */
  m.ram().write_color(0, 8 | 2);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 3u, "01 is $d022");
  US_CHECK_EQ_U(px(f, 1, 0), 3u, "pixels are two wide");
  US_CHECK_EQ_U(px(f, 2, 0), 4u, "10 is $d023");
  US_CHECK_EQ_U(px(f, 4, 0), 2u, "11 is color RAM low three bits");
  US_CHECK_EQ_U(px(f, 6, 0), 6u, "00 is $d021");
  m.ram().write_color(0, 2);
  m.ram().dma_write(0x2008, 0x80);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 2u, "cell with bit 3 clear stays hires");
  US_CHECK_EQ_U(px(f, 1, 0), 6u, "hires pixel clear");
  m.vic().io_write(0x16, 0xc8);

  /* ECM: code bits 6 and 7 pick the background */
  m.vic().io_write(0x11, 0x5b);
  m.ram().dma_write(0x0400, 0x41);  /* glyph 1, background $d022 */
  m.ram().write_color(0, 5);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 5u, "ECM glyph from 6 bits");
  US_CHECK_EQ_U(px(f, 1, 0), 3u, "ECM background 1");
  m.ram().dma_write(0x0400, 0xc1);  /* background $d024 */
  m.vic().io_write(0x24, 9);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 1, 0), 9u, "ECM background 3");
  m.vic().io_write(0x11, 0x1b);
}

void test_bitmap_modes(void)
{
  Machine m;
  setup(m);
  m.vic().io_write(0x11, 0x3b);
  m.ram().dma_write(0x0400, 0x52);  /* foreground 5, background 2 */
  m.ram().dma_write(0x2000, 0x80);
  std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 5u, "bitmap set pixel is high nybble");
  US_CHECK_EQ_U(px(f, 1, 0), 2u, "bitmap clear pixel is low nybble");

  m.vic().io_write(0x16, 0xd8);
  m.ram().dma_write(0x2000, 0x1b);  /* pairs 00 01 10 11 */
  m.ram().write_color(0, 7);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 6u, "multicolor 00 is $d021");
  US_CHECK_EQ_U(px(f, 2, 0), 5u, "multicolor 01 is high nybble");
  US_CHECK_EQ_U(px(f, 4, 0), 2u, "multicolor 10 is low nybble");
  US_CHECK_EQ_U(px(f, 6, 0), 7u, "multicolor 11 is color RAM");
  US_CHECK_EQ_U(px(f, 7, 0), 7u, "multicolor pixels are two wide");

  /* Invalid combinations draw black */
  const data_t invalid[][2] = { { 0x7b, 0xc8 }, { 0x5b, 0xd8 }, { 0x7b, 0xd8 } };
  for (const auto & mode : invalid) {
    m.vic().io_write(0x11, mode[0]);
    m.vic().io_write(0x16, mode[1]);
    f = vic_render(m);
    US_CHECK_EQ_U(px(f, 0, 0), 0u, "invalid mode first pixel black");
    US_CHECK_EQ_U(px(f, 200, 150), 0u, "invalid mode black everywhere");
  }
}

void sprite_on(Machine & m, int n, int x, int y)
{
  m.vic().io_write(0x15, static_cast<data_t>(m.vic().peek(0x15) | (1 << n)));
  m.vic().io_write(static_cast<uint8_t>(2 * n), static_cast<data_t>(x & 0xff));
  m.vic().io_write(static_cast<uint8_t>(2 * n + 1), static_cast<data_t>(y));
  m.vic().io_write(0x10, static_cast<data_t>((m.vic().peek(0x10) & ~(1 << n)) | ((x & 0x100) ? (1 << n) : 0)));
  m.ram().dma_write(static_cast<addr_t>(0x07f8 + n), static_cast<data_t>(0xc0 + n));  /* data at $3000 + n * 64 */
}

void test_sprites(void)
{
  Machine m;
  setup(m);
  sprite_on(m, 0, 24, 50);
  m.vic().io_write(0x27, 7);
  m.ram().dma_write(0x3000, 0x80);  /* row 0, leftmost pixel */
  m.ram().dma_write(0x3003, 0x80);  /* row 1 */
  std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 7u, "sprite at X 24 Y 50 starts the window");
  US_CHECK_EQ_U(px(f, 1, 0), 6u, "sprite pixel clear is transparent");
  US_CHECK_EQ_U(px(f, 0, 1), 7u, "sprite row 1");

  /* Expand */
  m.vic().io_write(0x1d, 1);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 1, 0), 7u, "X expand doubles width");
  US_CHECK_EQ_U(px(f, 2, 0), 6u, "X expand ends at two");
  m.vic().io_write(0x1d, 0);
  m.vic().io_write(0x17, 1);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 1), 7u, "Y expand doubles height");
  US_CHECK_EQ_U(px(f, 0, 2), 7u, "Y expand row 1 starts at line 2");
  US_CHECK_EQ_U(px(f, 0, 4), 6u, "Y expand ends");
  m.vic().io_write(0x17, 0);

  /* Multicolor: 01 is $d025, 10 own color, 11 $d026 */
  m.ram().dma_write(0x3000, 0x6c);
  m.vic().io_write(0x1c, 1);
  m.vic().io_write(0x25, 1);
  m.vic().io_write(0x26, 2);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 1u, "sprite 01");
  US_CHECK_EQ_U(px(f, 1, 0), 1u, "sprite pixels two wide");
  US_CHECK_EQ_U(px(f, 2, 0), 7u, "sprite 10 own color");
  US_CHECK_EQ_U(px(f, 4, 0), 2u, "sprite 11");
  US_CHECK_EQ_U(px(f, 6, 0), 6u, "sprite 00 transparent");
  m.vic().io_write(0x1c, 0);

  /* X over 255 uses $d010 */
  sprite_on(m, 1, 24 + 300, 50);
  m.vic().io_write(0x28, 8);
  m.ram().dma_write(0x3040, 0x80);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 300, 0), 8u, "sprite X from $d010 bit");
  US_CHECK_EQ_U(px(f, 300 - 256, 5), 6u, "no copy at X without the bit");

  /* Sprite 0 above sprite 1 where they overlap */
  sprite_on(m, 1, 24, 50);
  m.ram().dma_write(0x3040, 0x80);
  m.ram().dma_write(0x3000, 0x80);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 7u, "sprite 0 on top of sprite 1");
  m.vic().io_write(0x15, 0x02);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 8u, "sprite 1 alone");
  m.vic().io_write(0x15, 0x01);

  /* Priority: behind a foreground pixel, in front of background */
  m.ram().dma_write(0x0400, 1);
  m.ram().dma_write(0x2008, 0x80);
  m.ram().write_color(0, 5);
  m.vic().io_write(0x1b, 1);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 5u, "sprite behind foreground pixel");
  m.vic().io_write(0x1b, 0);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 7u, "sprite in front");
  /* Multicolor text 01 counts as background */
  m.vic().io_write(0x1b, 1);
  m.vic().io_write(0x16, 0xd8);
  m.ram().write_color(0, 8 | 2);
  m.ram().dma_write(0x2008, 0x40);  /* first pair 01 */
  m.ram().dma_write(0x3000, 0x80);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 7u, "sprite over multicolor 01 pixel");
}

void test_scroll_and_windows(void)
{
  Machine m;
  setup(m);
  m.ram().dma_write(0x0400, 1);
  m.ram().dma_write(0x2008, 0xff);
  m.ram().write_color(0, 5);
  std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 5u, "unscrolled glyph");

  m.vic().io_write(0x16, 0xca);  /* xscroll 2 */
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 1, 0), 6u, "x scroll leaves background on the left");
  US_CHECK_EQ_U(px(f, 2, 0), 5u, "x scroll moves graphics right");
  m.vic().io_write(0x16, 0xc8);

  m.vic().io_write(0x11, 0x1c);  /* yscroll 4, one line down */
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 0, 0), 6u, "y scroll leaves background on top");
  US_CHECK_EQ_U(px(f, 0, 1), 5u, "y scroll moves graphics down");
  m.vic().io_write(0x11, 0x1b);

  /* 38 columns hide 7 pixels left and 9 right, 24 rows hide 4 lines top and bottom */
  sprite_on(m, 0, 24, 50);
  m.ram().dma_write(0x3000, 0xff);
  m.vic().io_write(0x27, 7);
  m.vic().io_write(0x16, 0xc0);
  f = vic_render(m);
  US_CHECK_EQ_U(f[static_cast<size_t>(kVicBorderY) * kVicFrameW + kVicBorderX], 14u, "38 columns: left edge is border");
  US_CHECK_EQ_U(f[static_cast<size_t>(kVicBorderY) * kVicFrameW + kVicBorderX + 6], 14u, "38 columns: 7th pixel border");
  US_CHECK_EQ_U(px(f, 7, 0), 7u, "38 columns: sprite shows from pixel 7");
  m.vic().io_write(0x16, 0xc8);
  m.vic().io_write(0x11, 0x13);
  f = vic_render(m);
  US_CHECK_EQ_U(px(f, 8, 3) , 14u, "24 rows: line 3 is border");
  m.ram().dma_write(0x3000, 0x80);
  m.vic().io_write(0x11, 0x1b);
}

void test_output(void)
{
  Machine m;
  setup(m);
  m.ram().dma_write(0x0400, 1);
  m.ram().dma_write(0x2008, 0x80);
  m.ram().write_color(0, 1);
  const std::vector<uint8_t> f = vic_render(m);

  const std::string ppm = vic_frame_ppm(f);
  const std::string head = "P6\n384 272\n255\n";
  US_CHECK(ppm.compare(0, head.size(), head) == 0, "PPM header");
  US_CHECK_EQ_U(ppm.size(), head.size() + static_cast<size_t>(kVicFrameW) * kVicFrameH * 3, "PPM size");
  const uint8_t * border = c64_color_rgb(14);
  US_CHECK(static_cast<uint8_t>(ppm[head.size()]) == border[0] &&
           static_cast<uint8_t>(ppm[head.size() + 1]) == border[1] &&
           static_cast<uint8_t>(ppm[head.size() + 2]) == border[2], "PPM first pixel is border color");

  /* Half blocks: one pixel per column, then halved */
  std::vector<std::string> rows = vic_halfblock(f, 320, 6);
  US_CHECK_EQ_U(rows.size(), 100u, "320 columns rows");
  US_CHECK(rows[0].find("\xe2\x96\x80") != std::string::npos, "upper half block");
  US_CHECK(rows[0].compare(rows[0].size() - 4, 4, "\x1b[0m") == 0, "row ends with a reset");
  /* Pixel (0,0) white over pixel (0,1) background */
  US_CHECK(starts(rows[0], "\x1b[38;2;255;255;255m\x1b[48;2;53;40;121m"), "320 columns colors");
  rows = vic_halfblock(f, 160, 6);
  US_CHECK_EQ_U(rows.size(), 50u, "160 columns rows");
  /* One white pixel in a 2x2 block is a quarter: it still shows */
  US_CHECK(starts(rows[0], "\x1b[38;2;255;255;255m\x1b[48;2;53;40;121m"), "single pixel survives at half size");
  /* Two white pixels in the block: white wins */
  m.ram().dma_write(0x2008, 0x80);
  m.ram().dma_write(0x2009, 0x80);
  rows = vic_halfblock(vic_render(m), 160, 6);
  US_CHECK(starts(rows[0], "\x1b[38;2;255;255;255m\x1b[48;2;53;40;121m"), "line of two pixels survives");
  rows = vic_halfblock(f, 80, 6);
  US_CHECK_EQ_U(rows.size(), 25u, "80 columns rows");
  size_t blocks = 0;
  for (size_t at = rows[0].find("\xe2\x96\x80"); at != std::string::npos; at = rows[0].find("\xe2\x96\x80", at + 1)) blocks++;
  US_CHECK_EQ_U(blocks, 80u, "80 columns");
  /* One pixel in a 4x4 box is under a quarter: background wins */
  rows = vic_halfblock(f, 80, 6);
  US_CHECK(starts(rows[0], "\x1b[38;2;53;40;121m\x1b[48;2;53;40;121m"), "single pixel is lost at quarter size");
  rows = vic_halfblock(f, 144, 6);
  US_CHECK_EQ_U(rows.size(), 45u, "any width keeps the shape");
  US_CHECK_EQ_U(vic_halfblock(f, 8, 6).size(), 0u, "too narrow gives nothing");
  US_CHECK_EQ_U(vic_halfblock(f, 400, 6).size(), 0u, "too wide gives nothing");
}

void test_braille_kitty(void)
{
  Machine m;
  setup(m);
  m.ram().dma_write(0x0400, 1);
  m.ram().dma_write(0x2008, 0x80);
  m.ram().write_color(0, 1);
  const std::vector<uint8_t> f = vic_render(m);

  /* 160 columns show every pixel: white dot 1 over blue, U+2801 */
  std::vector<std::string> rows = vic_braille(f, 160, 6);
  US_CHECK_EQ_U(rows.size(), 50u, "braille 160 columns rows");
  US_CHECK(starts(rows[0], "\x1b[48;2;53;40;121m\x1b[38;2;255;255;255m\xe2\xa0\x81"), "single pixel is dot 1");
  US_CHECK(rows[0].compare(rows[0].size() - 4, 4, "\x1b[0m") == 0, "braille row ends with a reset");
  /* Pixel (1,3) sets the last dot of the first character: U+2881 */
  m.ram().dma_write(0x200b, 0x40);
  rows = vic_braille(vic_render(m), 160, 6);
  US_CHECK(rows[0].find("\xe2\xa2\x81") != std::string::npos, "pixel (1,3) adds dot 8");
  US_CHECK_EQ_U(vic_braille(f, 48, 6).size(), 15u, "braille 48 columns rows");
  US_CHECK_EQ_U(vic_braille(f, 8, 6).size(), 0u, "braille too narrow gives nothing");
  US_CHECK_EQ_U(vic_braille(f, 161, 6).size(), 0u, "braille too wide gives nothing");

  /* Kitty: image on the first row, spaces on all (inline form, shared memory is tested below) */
#ifdef TEST_KITTY_SHM
  setenv("USBSID_KITTY_SHM", "0", 1);
#endif
  rows = vic_kitty(f, 160, 2);
  US_CHECK_EQ_U(rows.size(), 50u, "kitty rows");
  US_CHECK(starts(rows[0], "\x1b_Ga=T,f=24,s=640,v=400,i=1,p=1,c=160,r=50,C=1,q=2,m=1;"), "kitty header");
  US_CHECK(rows[0].find("\x1b\\") != std::string::npos, "kitty terminator");
  US_CHECK(rows[0].compare(rows[0].size() - 160, 160, std::string(160, ' ')) == 0, "kitty row holds spaces");
  US_CHECK(rows[1] == std::string(160, ' '), "other rows are spaces");
  US_CHECK_EQ_U(vic_kitty(f, 160, 0).size(), 0u, "kitty scale 0 gives nothing");
#ifdef TEST_KITTY_SHM
  unsetenv("USBSID_KITTY_SHM");
  {
    /* Shared memory form: one APC with t=s, S=bytes and the base64 object name, no pixel data inline */
    unsetenv("SSH_CONNECTION");
    unsetenv("SSH_TTY");
    rows = vic_kitty(f, 160, 1);
    const std::string pre = "\x1b_Ga=T,f=24,t=s,s=320,v=200,S=192000,i=1,p=1,c=160,r=50,C=1,q=2;";
    US_CHECK_EQ_U(rows.size(), 50u, "kitty shm rows");
    if (!rows.empty() && starts(rows[0], pre.c_str())) {
      const size_t end = rows[0].find("\x1b\\", pre.size());
      US_CHECK(end != std::string::npos, "kitty shm terminator");
      std::string name;
      uint32_t acc = 0;
      int bits = 0;
      for (size_t i = pre.size(); end != std::string::npos && i < end; i++) {
        const char * k = strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", rows[0][i]);
        if (k == nullptr || rows[0][i] == '\0') break;
        acc = (acc << 6) | static_cast<uint32_t>(k - "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
        bits += 6;
        if (bits >= 8) { bits -= 8; name += static_cast<char>((acc >> bits) & 0xff); }
      }
      US_CHECK(starts(name, "/usbsid-kitty-"), "kitty shm object name");
      const int fd = shm_open(name.c_str(), O_RDONLY, 0);
      US_CHECK(fd >= 0, "kitty shm object exists");
      if (fd >= 0) {
        struct stat st;
        /* macOS reports the size rounded up to whole pages */
        US_CHECK(fstat(fd, &st) == 0 && st.st_size >= 192000, "kitty shm object size");
        void * map = mmap(nullptr, 192000, PROT_READ, MAP_SHARED, fd, 0);
        US_CHECK(map != MAP_FAILED, "kitty shm map");
        if (map != MAP_FAILED) {
          const uint8_t * rgb = static_cast<const uint8_t *>(map);
          const uint8_t * c = c64_color_rgb(px(f, 0, 0));
          US_CHECK(rgb[0] == c[0] && rgb[1] == c[1] && rgb[2] == c[2], "kitty shm first pixel");
          munmap(map, 192000);
        }
        close(fd);
        shm_unlink(name.c_str());
      }
    } else {
      US_CHECK(false, "kitty shm header");
    }
    /* Over SSH the terminal cannot reach the object, pixels go inline */
    setenv("SSH_CONNECTION", "1", 1);
    rows = vic_kitty(f, 160, 1);
    US_CHECK(!rows.empty() && rows[0].find("t=s") == std::string::npos && rows[0].find(",m=") != std::string::npos, "kitty ssh sends inline");
    unsetenv("SSH_CONNECTION");
  }
#endif
  US_CHECK(vic_kitty_clear().find("a=d") != std::string::npos, "kitty clear");

  PixelMode mode = PixelMode::Auto;
  US_CHECK(pixel_mode_parse("braille", mode) && mode == PixelMode::Braille, "parse braille");
  US_CHECK(!pixel_mode_parse("sixel", mode), "unknown mode refused");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_max_cols(PixelMode::Braille)), 160u, "braille cap");
}


/* ---- per raster line capture ---- */

/* Pixel of the whole frame: x 0-383, raster line */
uint8_t fpx(const std::vector<uint8_t> & frame, int x, int raster)
{
  return frame[static_cast<size_t>(raster - 15) * kVicFrameW + static_cast<size_t>(x)];
}

/* Run the VIC alone until (raster, cycle) is the cycle that runs first */
void run_to(Machine & m, int raster, int cycle)
{
  for (int guard = 0; guard < 400000; guard++) {
    if (m.vic().raster() == raster && m.vic().cycle_in_line() == cycle) return;
    m.vic().tick();
  }
}

struct Wr { int raster, cycle; uint8_t reg, value; };

/* Repeat writes at fixed positions for a number of frames, ends at the start of a frame */
void play(Machine & m, int frames, const std::vector<Wr> & writes)
{
  for (int f = 0; f < frames; f++) {
    for (const Wr & w : writes) {
      run_to(m, w.raster, w.cycle);
      m.vic().io_write(w.reg, w.value);
    }
    m.vic().tick();
    run_to(m, 0, 1);
  }
}

/* Capture on, then run until one complete frame exists */
void capture_frames(Machine & m)
{
  vic_line_capture(m, true);
  play(m, 3, {});
}

/* The captured picture of a setup equals the snapshot picture */
bool same_as_snapshot(Machine & m, const char * what)
{
  const std::vector<uint8_t> snap = vic_render(m);
  capture_frames(m);
  const std::vector<uint8_t> line = vic_render(m);
  vic_line_capture(m, false);
  if (snap == line) return true;
  size_t at = 0;
  while (at < snap.size() && snap[at] == line[at]) at++;
  printf("  mismatch in %s at x %zu y %zu: snapshot %u line %u\n", what, at % kVicFrameW, at / kVicFrameW,
         snap[at], line[at]);
  return false;
}

void test_lines_equal_snapshot(void)
{
  { Machine m; setup(m); US_CHECK(same_as_snapshot(m, "blank"), "blank text"); }
  {
    Machine m; setup(m);
    for (int i = 0; i < 1000; i++) {
      m.ram().dma_write(static_cast<addr_t>(0x0400 + i), static_cast<data_t>(i * 7));
      m.ram().write_color(static_cast<addr_t>(i), static_cast<data_t>(i & 15));
    }
    for (addr_t a = 0x2000; a < 0x2800; a++) m.ram().dma_write(a, static_cast<data_t>(a * 5));
    US_CHECK(same_as_snapshot(m, "text"), "text screen");
  }
  {
    Machine m; setup(m);
    for (int i = 0; i < 1000; i++) {
      m.ram().dma_write(static_cast<addr_t>(0x0400 + i), static_cast<data_t>(i * 7));
      m.ram().write_color(static_cast<addr_t>(i), static_cast<data_t>(i & 15));
    }
    for (addr_t a = 0x2000; a < 0x2800; a++) m.ram().dma_write(a, static_cast<data_t>(a * 5));
    m.vic().io_write(0x16, 0xd8);
    US_CHECK(same_as_snapshot(m, "multicolor text"), "multicolor text");
    m.vic().io_write(0x16, 0xc8);
    m.vic().io_write(0x11, 0x5b);
    US_CHECK(same_as_snapshot(m, "ecm"), "ecm text");
    m.vic().io_write(0x11, 0x3b);
    m.vic().io_write(0x18, 0x18);
    US_CHECK(same_as_snapshot(m, "bitmap"), "bitmap");
    m.vic().io_write(0x16, 0xd8);
    US_CHECK(same_as_snapshot(m, "multicolor bitmap"), "multicolor bitmap");
    m.vic().io_write(0x11, 0x7b);
    US_CHECK(same_as_snapshot(m, "invalid mode"), "invalid mode black");
  }
  {
    Machine m; setup(m);
    m.ram().dma_write(0x0400, 1);
    m.ram().dma_write(0x2008, 0xff);
    m.ram().write_color(0, 5);
    for (int i = 0; i < 8; i++) {
      m.vic().io_write(0x16, static_cast<data_t>(0xc8 | i));
      for (int y = 0; y < 8; y++) {
        m.vic().io_write(0x11, static_cast<data_t>(0x18 | y));
        US_CHECK(same_as_snapshot(m, "scroll"), "fine scroll");
      }
    }
    m.vic().io_write(0x11, 0x13);
    m.vic().io_write(0x16, 0xc0);
    US_CHECK(same_as_snapshot(m, "38 col 24 rows"), "38 columns 24 rows");
    m.vic().io_write(0x11, 0x0b);
    US_CHECK(same_as_snapshot(m, "display off"), "display off");
  }
  {
    Machine m; setup(m);
    m.ram().dma_write(0x0400, 1);
    m.ram().dma_write(0x2008, 0x80);
    m.ram().write_color(0, 5);
    sprite_on(m, 0, 24, 50);
    sprite_on(m, 1, 60, 70);
    sprite_on(m, 2, 24 + 300, 150);
    m.vic().io_write(0x27, 7);
    m.vic().io_write(0x28, 8);
    m.vic().io_write(0x29, 9);
    for (int i = 0; i < 63; i++) {
      m.ram().dma_write(static_cast<addr_t>(0x3000 + i), static_cast<data_t>(i * 29 + 3));
      m.ram().dma_write(static_cast<addr_t>(0x3040 + i), static_cast<data_t>(i * 17 + 5));
      m.ram().dma_write(static_cast<addr_t>(0x3080 + i), 0xff);
    }
    US_CHECK(same_as_snapshot(m, "sprites"), "three sprites");
    m.vic().io_write(0x1d, 0x05);
    m.vic().io_write(0x17, 0x03);
    US_CHECK(same_as_snapshot(m, "expanded sprites"), "expanded sprites");
    m.vic().io_write(0x1c, 0x03);
    m.vic().io_write(0x25, 1);
    m.vic().io_write(0x26, 2);
    US_CHECK(same_as_snapshot(m, "multicolor sprites"), "multicolor sprites");
    m.vic().io_write(0x1b, 0x07);
    US_CHECK(same_as_snapshot(m, "sprites behind"), "sprites behind graphics");
    m.vic().io_write(0x16, 0xc0);
    m.vic().io_write(0x11, 0x13);
    US_CHECK(same_as_snapshot(m, "sprites in small window"), "sprites in 38 columns 24 rows");
  }
}

void test_raster_bars(void)
{
  Machine m;
  setup(m);
  vic_line_capture(m, true);
  /* Border bar over raster 100-109, background change at 140 and a split in the middle of line 160 */
  play(m, 3, { { 100, 1, 0x20, 2 }, { 110, 1, 0x20, 14 }, { 140, 1, 0x21, 5 }, { 150, 1, 0x21, 6 },
               { 160, 30, 0x20, 8 }, { 161, 1, 0x20, 14 } });
  const std::vector<uint8_t> f = vic_render(m);
  US_CHECK(m.vic().line_frame() != nullptr, "a captured frame exists");
  US_CHECK_EQ_U(fpx(f, 0, 99), 14u, "border before the bar");
  US_CHECK_EQ_U(fpx(f, 0, 100), 2u, "border bar first line");
  US_CHECK_EQ_U(fpx(f, 383, 105), 2u, "border bar right edge");
  US_CHECK_EQ_U(fpx(f, 0, 110), 14u, "border bar ends");
  US_CHECK_EQ_U(px(f, 100, 139 - 51), 6u, "background before the change");
  US_CHECK_EQ_U(px(f, 100, 140 - 51), 5u, "background bar first line");
  US_CHECK_EQ_U(px(f, 100, 150 - 51), 6u, "background bar ends");
  /* Cycle 30 is chunk 18: pixel 144 on, border only shows left and right of the window */
  US_CHECK_EQ_U(fpx(f, 10, 160), 14u, "split line keeps old border left");
  US_CHECK_EQ_U(fpx(f, 370, 160), 8u, "split line has new border right");
  US_CHECK_EQ_U(fpx(f, 370, 161), 14u, "line after split");
  /* A border write takes effect one pixel into its chunk: cycle 58 is pixel 353 */
  play(m, 2, { { 170, 58, 0x20, 8 }, { 171, 1, 0x20, 14 } });
  const std::vector<uint8_t> late = vic_render(m);
  US_CHECK_EQ_U(fpx(late, 352, 170), 14u, "border write: pixel before");
  US_CHECK_EQ_U(fpx(late, 353, 170), 8u, "border write: first pixel");
  /* The same frame without capture shows none of it */
  vic_line_capture(m, false);
  const std::vector<uint8_t> snap = vic_render(m);
  US_CHECK_EQ_U(fpx(snap, 0, 105), 14u, "snapshot has no bar");

  /* NTSC: lines 0-11 of the frame show below line 262 */
  Machine n;
  n.vic().set_model(VideoModel::Ntsc6567R8);
  setup(n);
  vic_line_capture(n, true);
  play(n, 3, { { 5, 1, 0x20, 2 }, { 6, 1, 0x20, 14 } });
  const std::vector<uint8_t> ntsc = vic_render(n);
  US_CHECK_EQ_U(fpx(ntsc, 0, 262), 14u, "NTSC line 262");
  US_CHECK_EQ_U(fpx(ntsc, 0, 263 + 5), 2u, "NTSC line 5 below it");
  US_CHECK_EQ_U(fpx(ntsc, 0, 263 + 6), 14u, "NTSC line 6");
}

void test_fli(void)
{
  Machine m;
  setup(m);
  /* VIC bank 1 has no character ROM overlay: eight screens at $4000-$5c00, bitmap at $6000
   * Cell 3 of screen k holds foreground k + 1 */
  m.mmu().set_vic_bank(1);
  for (addr_t a = 0x4000; a < 0x8000; a++) m.ram().dma_write(a, 0);
  for (int k = 0; k < 8; k++) {
    for (int row = 0; row < 25; row++) {
      m.ram().dma_write(static_cast<addr_t>(0x4000 + k * 0x400 + row * 40 + 3), static_cast<data_t>((k + 1) << 4));
    }
  }
  for (int row = 0; row < 25; row++) {
    for (int line = 0; line < 8; line++) {
      m.ram().dma_write(static_cast<addr_t>(0x6000 + (row * 40 + 3) * 8 + line), 0x80);
    }
  }
  m.vic().io_write(0x11, 0x3b);
  m.vic().io_write(0x18, 0x08);
  vic_line_capture(m, true);
  std::vector<Wr> w;
  for (int l = 51; l < 251; l++) {
    w.push_back({ l, 10, 0x18, static_cast<uint8_t>((((l - 51) & 7) << 4) | 0x08) });
    w.push_back({ l, 15, 0x11, static_cast<uint8_t>(0x38 | (l & 7)) });
  }
  w.push_back({ 260, 1, 0x11, 0x3b });
  w.push_back({ 260, 2, 0x18, 0x08 });
  play(m, 3, w);
  const std::vector<uint8_t> f = vic_render(m);
  for (int y = 0; y < 16; y++) {
    US_CHECK_EQ_U(px(f, 24, y), static_cast<unsigned>((y & 7) + 1), "FLI: screen follows the line");
    US_CHECK_EQ_U(px(f, 25, y), 0u, "FLI: clear pixel is the low nybble");
    /* Line 0 starts as a natural bad line, no garbage there */
    if (y > 0) US_CHECK_EQ_U(px(f, 0, y), 15u, "FLI bug: first columns read garbage");
  }
  /* Last bad line is raster $f7 (line 196 of the window), later lines keep its matrix */
  US_CHECK_EQ_U(px(f, 24, 199), static_cast<unsigned>(((247 - 51) & 7) + 1), "FLI: lines after the last bad line");
  US_CHECK_EQ_U(px(f, 24, 196), static_cast<unsigned>(((247 - 51) & 7) + 1), "FLI: last bad line");
  /* Cell 3 of the second row, the row advances every 8 lines even though every line is a bad line */
  m.ram().dma_write(static_cast<addr_t>(0x6000 + (40 + 3) * 8 + 0), 0x00);
  m.ram().dma_write(static_cast<addr_t>(0x6000 + (40 + 3) * 8 + 1), 0x80);
  play(m, 2, w);
  const std::vector<uint8_t> g = vic_render(m);
  US_CHECK_EQ_U(px(g, 24, 8), 0u, "FLI: row 1 line 0 reads its own bitmap byte");
  US_CHECK_EQ_U(px(g, 24, 9), 2u, "FLI: row 1 line 1 reads its own bitmap byte");
}

/* Solid glyphs, every cell in a color of its own: 7-13 by cell number, idle black, $ff grey 15 */
void setup_cells(Machine & m)
{
  setup(m);
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 1);
  for (int i = 0; i < 1024; i++) m.ram().write_color(static_cast<addr_t>(i), static_cast<data_t>(7 + i % 7));
  for (addr_t a = 0x2008; a < 0x2010; a++) m.ram().dma_write(a, 0xff);
  for (addr_t a = 0x27f8; a < 0x2800; a++) m.ram().dma_write(a, 0xff);
  m.ram().dma_write(0x3fff, 0xff);
}

unsigned cell(int n) { return static_cast<unsigned>(7 + n % 7); }

/* Pixel of character column col on raster line */
unsigned col_at(const std::vector<uint8_t> & f, int col, int raster) { return px(f, col * 8, raster - 51); }

std::vector<uint8_t> cells_frame(const std::vector<Wr> & writes)
{
  Machine m;
  setup_cells(m);
  m.ram().dma_write(0x38ff, 0x00);
  vic_line_capture(m, true);
  play(m, 4, writes);
  return vic_render(m);
}

/* Keep YSCROLL one behind the line from $30 up to the line before last: no bad line */
std::vector<Wr> hold_off(int last)
{
  std::vector<Wr> w;
  for (int l = 48; l < last; l++) w.push_back({ l, 1, 0x11, static_cast<uint8_t>(0x18 | ((l - 1) & 7)) });
  return w;
}

void test_forced_bad_lines(void)
{
  /* DMA delay in line $30: condition for one cycle, 35 g-accesses follow, every row moves by 35 cells */
  std::vector<uint8_t> f = cells_frame({ { 48, 20, 0x11, 0x18 }, { 48, 21, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 0, 51), cell(35), "DMA delay: first row starts at cell 35");
  US_CHECK_EQ_U(col_at(f, 39, 51), cell(74), "DMA delay: first row runs on into the following cells");
  US_CHECK_EQ_U(col_at(f, 0, 59), cell(75), "DMA delay: second row keeps the shift");

  /* DMA delay inside the window at cycle 30, condition stays for the rest of line 60 */
  std::vector<Wr> w = hold_off(60);
  w.push_back({ 60, 1, 0x11, 0x1b });
  w.push_back({ 60, 30, 0x11, 0x1c });
  w.push_back({ 260, 1, 0x11, 0x1b });
  f = cells_frame(w);
  US_CHECK_EQ_U(col_at(f, 13, 60), 0u, "forced line: idle before the condition");
  US_CHECK_EQ_U(col_at(f, 14, 60), 6u, "forced line: idle byte $38ff in the cycle of the condition");
  US_CHECK_EQ_U(col_at(f, 15, 60), 15u, "forced line: first column reads $ff");
  US_CHECK_EQ_U(col_at(f, 17, 60), 15u, "forced line: third column reads $ff");
  US_CHECK_EQ_U(col_at(f, 18, 60), cell(3), "forced line: matrix from the fourth column on");
  US_CHECK_EQ_U(col_at(f, 39, 60), cell(24), "forced line: last column");
  US_CHECK_EQ_U(col_at(f, 0, 61), 15u, "line after: matrix line shows from its first entry");
  US_CHECK_EQ_U(col_at(f, 3, 61), cell(3), "line after: entry 3");
  US_CHECK_EQ_U(col_at(f, 0, 68), cell(25), "following row starts where the forced line stopped");
  US_CHECK_EQ_U(col_at(f, 0, 76), cell(65), "row after that counts on by 40");

  /* Condition for one cycle inside a displayed row: one $ff entry, RC and VC run on */
  f = cells_frame({ { 53, 40, 0x11, 0x1d }, { 53, 41, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 25, 52), cell(25), "cancelled line: row intact before it");
  US_CHECK_EQ_U(col_at(f, 24, 53), cell(24), "cancelled line: column before the condition");
  US_CHECK_EQ_U(col_at(f, 25, 53), 15u, "cancelled line: one column reads $ff");
  US_CHECK_EQ_U(col_at(f, 26, 53), cell(26), "cancelled line: column after keeps its matrix");
  US_CHECK_EQ_U(col_at(f, 0, 59), cell(40), "cancelled line: second row stays in place");
}

void test_fld_and_crunch(void)
{
  /* FLD: no bad line before line 61, idle until then, rows move down whole */
  std::vector<Wr> w = hold_off(61);
  w.push_back({ 61, 1, 0x11, 0x1d });
  w.push_back({ 260, 1, 0x11, 0x1b });
  std::vector<uint8_t> f = cells_frame(w);
  US_CHECK_EQ_U(col_at(f, 0, 51), 0u, "FLD: idle at the top");
  US_CHECK_EQ_U(col_at(f, 39, 60), 0u, "FLD: idle up to the first bad line");
  US_CHECK_EQ_U(col_at(f, 0, 61), cell(0), "FLD: first row");
  US_CHECK_EQ_U(col_at(f, 0, 69), cell(40), "FLD: second row");

  /* Line crunch: condition of line 59 gone before cycle 14, RC stays 7, row 1 is one line high */
  f = cells_frame({ { 59, 13, 0x11, 0x1c }, { 260, 1, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 0, 58), cell(0), "crunch: row 0 complete");
  US_CHECK_EQ_U(col_at(f, 0, 59), cell(0), "crunch: display state with the old matrix");
  US_CHECK_EQ_U(col_at(f, 0, 60), cell(80), "crunch: row 2 follows one line later");

  /* Condition still there in cycle 14: RC clears, row 1 stays */
  f = cells_frame({ { 59, 15, 0x11, 0x1c }, { 260, 1, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 39, 60), cell(39 + 40), "no crunch one step later: row 1 on the following line");
}

/* Open the right border from line first up to the line before last */
void open_side(std::vector<Wr> & w, int first, int last)
{
  for (int l = first; l < last; l++) {
    w.push_back({ l, 57, 0x16, 0xc0 });
    w.push_back({ l, 60, 0x16, 0xc8 });
  }
}

void test_open_borders(void)
{
  /* CSEL clear in cycle 56 hits the 38 column compare: border closes */
  {
    Machine m;
    setup(m);
    vic_line_capture(m, true);
    play(m, 3, { { 100, 56, 0x16, 0xc0 }, { 100, 60, 0x16, 0xc8 } });
    US_CHECK_EQ_U(fpx(vic_render(m), 360, 100), 14u, "CSEL clear in cycle 56 closes the border");
  }
  /* Side border in bitmap mode: no g-access, zero bits in the colors of the last column */
  {
    Machine m;
    setup(m);
    m.vic().io_write(0x11, 0x3b);
    for (int row = 0; row < 25; row++) m.ram().dma_write(static_cast<addr_t>(0x0400 + row * 40 + 39), 0x5a);
    vic_line_capture(m, true);
    std::vector<Wr> w;
    open_side(w, 98, 125);
    play(m, 3, w);
    const std::vector<uint8_t> f = vic_render(m);
    US_CHECK_EQ_U(fpx(f, 360, 105), 10u, "open right border holds the last matrix byte");
    US_CHECK_EQ_U(fpx(f, 5, 106), 10u, "open left border still holds it");
    US_CHECK_EQ_U(fpx(f, 40, 106), 0u, "window shows its own matrix");
  }
  /* Vertical border open first, sides after it: idle byte in cycles 16-55, background at the sides */
  for (int vertical = 0; vertical < 2; vertical++) {
    Machine m;
    setup(m);
    m.ram().dma_write(0x3fff, 0xf0);
    vic_line_capture(m, true);
    std::vector<Wr> w;
    if (vertical) w.push_back({ 249, 1, 0x11, 0x13 });
    open_side(w, 250, 262);
    if (vertical) w.push_back({ 262, 1, 0x11, 0x1b });
    play(m, 3, w);
    const std::vector<uint8_t> f = vic_render(m);
    US_CHECK_EQ_U(fpx(f, 32, 256), vertical ? 0u : 6u, vertical ? "open lower border: idle byte bit set"
                                                               : "closed vertical flip-flop: no idle byte");
    US_CHECK_EQ_U(fpx(f, 36, 256), 6u, "lower border: idle byte bit clear");
    US_CHECK_EQ_U(fpx(f, 344, 256), vertical ? 0u : 6u, "last column of the lower border");
    US_CHECK_EQ_U(fpx(f, 352, 256), 6u, "side of the lower border is background");
    US_CHECK_EQ_U(fpx(f, 8, 256), 6u, "left side too");
  }
}

void test_cycle_accuracy(void)
{
  /* Background write in cycle 30: pixel 129 on, as the border */
  Machine m;
  setup(m);
  vic_line_capture(m, true);
  play(m, 3, { { 140, 30, 0x21, 5 }, { 141, 1, 0x21, 6 } });
  std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(fpx(f, 128, 140), 6u, "background write: pixel before");
  US_CHECK_EQ_U(fpx(f, 129, 140), 5u, "background write: first pixel");

  /* Glyph byte changed in memory before cycle 36, column 20 is the first to read it */
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 1);
  for (int i = 0; i < 1000; i++) m.ram().write_color(static_cast<addr_t>(i), 5);
  run_to(m, 60, 36);
  m.ram().dma_write(0x2008 + ((60 - 51) & 7), 0xff);
  run_to(m, 61, 1);
  m.ram().dma_write(0x2008 + ((60 - 51) & 7), 0x00);
  run_to(m, 0, 1);
  f = vic_render(m);
  US_CHECK_EQ_U(col_at(f, 19, 60), 6u, "memory change: column read before it");
  US_CHECK_EQ_U(col_at(f, 20, 60), 5u, "memory change: column read after it");

  /* Columns fetched before the bus is free take their color from the opcode the CPU waits for */
  std::vector<Wr> w = hold_off(60);
  w.push_back({ 60, 1, 0x11, 0x1b });
  w.push_back({ 60, 30, 0x11, 0x1c });
  w.push_back({ 260, 1, 0x11, 0x1b });
  Machine n;
  setup_cells(n);
  n.ram().dma_write(0xc000, 0xa5);
  vic_line_capture(n, true);
  play(n, 3, w);
  f = vic_render(n);
  US_CHECK_EQ_U(col_at(f, 15, 60), 5u, "first $ff column has the opcode nibble");
  US_CHECK_EQ_U(col_at(f, 17, 60), 5u, "third $ff column too");
  US_CHECK_EQ_U(col_at(f, 18, 60), cell(3), "fourth column reads color RAM");

  /* Without a CPU on the bus the nibble is $f */
  Bus bus;
  Mos6569 vic(bus);
  vic.set_line_capture(true, &n.mmu(), &n.ram());
  vic.io_write(0x16, 0xc8);
  vic.io_write(0x18, 0x18);
  for (int frame = 0; frame < 3; frame++) {
    for (const Wr & x : w) {
      while (vic.raster() != x.raster || vic.cycle_in_line() != x.cycle) vic.tick();
      vic.io_write(x.reg, x.value);
    }
    while (vic.raster() != 0) vic.tick();
  }
  US_CHECK(vic.line_frame() != nullptr, "frame without a CPU");
  if (vic.line_frame() != nullptr) {
    US_CHECK_EQ_U(vic.line_frame()[(60 - 15) * kVicLineW + 32 + 15 * 8], 15u, "no CPU: $ff column has nibble $f");
  }
}

/* Memory changes by the cycle that reads first */
void test_memory_timing(void)
{
  Machine m;
  setup(m);
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 1);
  for (int i = 0; i < 1000; i++) m.ram().write_color(static_cast<addr_t>(i), 5);
  for (addr_t a = 0x2008; a < 0x2010; a++) m.ram().dma_write(a, 0xff);
  for (addr_t a = 0x4000; a < 0x8000; a++) m.ram().dma_write(a, 0);
  sprite_on(m, 0, 100, 99);
  m.vic().io_write(0x27, 7);
  for (addr_t a = 0x3000; a < 0x3040; a++) m.ram().dma_write(a, 0xff); /* pointer $c0 solid, $c1 empty */
  vic_line_capture(m, true);
  play(m, 2, {});

  /* VIC bank by data and by direction register, a g-access in cycle 16 + column */
  m.cia2().io_write(0x02, 0x03);
  m.cia2().io_write(0x00, 0x03);
  run_to(m, 60, 36);
  m.cia2().io_write(0x00, 0x02);
  run_to(m, 60, 40);
  m.cia2().io_write(0x02, 0x00);
  run_to(m, 60, 45);
  m.cia2().io_write(0x02, 0x03);
  run_to(m, 60, 47);
  m.cia2().io_write(0x00, 0x03);

  /* Matrix and color of row 2: c-access of column n in cycle 15 + n of line 67 */
  run_to(m, 67, 15);
  m.ram().write_color(80, 7);
  run_to(m, 67, 16);
  m.ram().write_color(80, 3);
  m.ram().write_color(81, 3);
  m.ram().dma_write(0x0400 + 81, 0);
  run_to(m, 67, 17);
  m.ram().dma_write(0x0400 + 81, 1);
  m.ram().dma_write(0x0400 + 82, 0);

  /* Sprite 0: pointer in cycle 58, middle byte in 59, last byte in the second phase of 59 */
  run_to(m, 105, 58);
  m.ram().dma_write(0x07f8, 0xc1);
  run_to(m, 105, 59);
  m.ram().dma_write(0x07f8, 0xc0);
  run_to(m, 107, 59);
  m.ram().dma_write(0x07f8, 0xc1);
  run_to(m, 108, 58);
  m.ram().dma_write(0x07f8, 0xc0);
  const addr_t row = static_cast<addr_t>(0x3000 + 3 * (111 - 100));
  run_to(m, 110, 59);
  m.ram().dma_write(static_cast<addr_t>(row + 1), 0);
  run_to(m, 110, 60);
  m.ram().dma_write(row, 0);
  m.ram().dma_write(static_cast<addr_t>(row + 1), 0xff);
  run_to(m, 111, 1);
  m.ram().dma_write(row, 0xff);

  run_to(m, 0, 1);
  const std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(col_at(f, 19, 60), 5u, "$dd00: column before the write");
  US_CHECK_EQ_U(col_at(f, 20, 60), 6u, "$dd00: first column of the new bank");
  US_CHECK_EQ_U(col_at(f, 23, 60), 6u, "$dd02: column before the write");
  US_CHECK_EQ_U(col_at(f, 24, 60), 5u, "$dd02: bits as input read high, bank 0");
  US_CHECK_EQ_U(col_at(f, 28, 60), 5u, "$dd02: output again, column before");
  US_CHECK_EQ_U(col_at(f, 29, 60), 6u, "$dd02: output again");
  US_CHECK_EQ_U(col_at(f, 31, 60), 5u, "$dd00: back to bank 0");
  US_CHECK_EQ_U(col_at(f, 0, 67), 7u, "color RAM: write ahead of its c-access");
  US_CHECK_EQ_U(col_at(f, 0, 74), 7u, "color RAM: a later write waits for the following bad line");
  US_CHECK_EQ_U(col_at(f, 1, 67), 6u, "matrix: write ahead of its c-access");
  US_CHECK_EQ_U(col_at(f, 1, 74), 6u, "matrix: a later write waits");
  US_CHECK_EQ_U(col_at(f, 2, 67), 6u, "matrix: column after it");
  US_CHECK_EQ_U(fpx(f, 110, 105), 7u, "sprite pointer: line of the write");
  US_CHECK_EQ_U(fpx(f, 110, 106), 5u, "sprite pointer: write ahead of the access");
  US_CHECK_EQ_U(fpx(f, 110, 107), 7u, "sprite pointer: written back after it");
  US_CHECK_EQ_U(fpx(f, 110, 108), 7u, "sprite pointer: write behind the access");
  US_CHECK_EQ_U(fpx(f, 110, 111), 7u, "sprite data: first byte read before the write");
  US_CHECK_EQ_U(fpx(f, 118, 111), 5u, "sprite data: middle byte written ahead");
  US_CHECK_EQ_U(fpx(f, 126, 111), 7u, "sprite data: last byte");
}

void test_den_edges(void)
{
  /* Cycle 1 of a line sees a write done in the last cycle of the line before */
  std::vector<uint8_t> f = cells_frame({ { 49, 1, 0x11, 0x1b }, { 260, 1, 0x11, 0x0b } });
  US_CHECK_EQ_U(col_at(f, 0, 51), cell(0), "DEN set in the last cycle of line $30 shows the screen");
  f = cells_frame({ { 49, 2, 0x11, 0x1b }, { 260, 1, 0x11, 0x0b } });
  US_CHECK_EQ_U(col_at(f, 0, 51), 0u, "DEN set in cycle 1 of line $31 is too late, idle");
  f = cells_frame({ { 48, 1, 0x11, 0x0b }, { 49, 2, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 0, 51), 0u, "DEN cleared in the last cycle of line $2f, idle");
  f = cells_frame({ { 48, 2, 0x11, 0x0b }, { 49, 2, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 0, 51), cell(0), "DEN cleared in cycle 1 of line $30 shows the screen");

  /* DEN for one cycle anywhere in line 51 opens the vertical border, from the following line when late */
  f = cells_frame({ { 49, 1, 0x11, 0x0b }, { 51, 19, 0x11, 0x1b }, { 51, 20, 0x11, 0x0b }, { 260, 1, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 0, 51), 14u, "DEN after the left compare of line 51: border");
  US_CHECK_EQ_U(col_at(f, 0, 52), cell(0), "DEN after the left compare of line 51: line 52 is open");
  f = cells_frame({ { 49, 1, 0x11, 0x0b }, { 260, 1, 0x11, 0x1b } });
  US_CHECK_EQ_U(col_at(f, 0, 52), 14u, "no DEN in line 51: border");
}

void test_sprites_lines(void)
{
  /* Multiplexed sprite: one sprite shows twice with other color, X, Y and shape */
  {
    Machine m;
    setup(m);
    for (int i = 0; i < 63; i++) {
      m.ram().dma_write(static_cast<addr_t>(0x3000 + i), 0xff);
      m.ram().dma_write(static_cast<addr_t>(0x3040 + i), 0x0f);
    }
    m.vic().io_write(0x15, 1);
    m.ram().dma_write(0x07f8, 0xc0);
    vic_line_capture(m, true);
    play(m, 3, { { 2, 1, 0x00, 24 + 40 }, { 2, 2, 0x01, 60 }, { 2, 3, 0x27, 3 },
                 { 2, 4, 0x1d, 0 },
                 { 90, 1, 0x00, 24 + 200 }, { 90, 2, 0x01, 120 }, { 90, 3, 0x27, 4 } });
    const std::vector<uint8_t> f = vic_render(m);
    US_CHECK_EQ_U(px(f, 40, 70 - 51), 3u, "multiplexed sprite, first use");
    US_CHECK_EQ_U(px(f, 200, 130 - 51), 4u, "multiplexed sprite, second use");
    US_CHECK_EQ_U(px(f, 40, 130 - 51), 6u, "first position is empty later");
    US_CHECK_EQ_U(px(f, 200, 70 - 51), 6u, "second position is empty earlier");
    US_CHECK_EQ_U(px(f, 40, 60 + 21 + 1 - 51), 6u, "sprite ends after 21 lines");
  }
  /* Sprite in the side border shows only when the border is open */
  for (int open = 0; open < 2; open++) {
    Machine m;
    setup(m);
    for (int i = 0; i < 63; i++) m.ram().dma_write(static_cast<addr_t>(0x3000 + i), 0xff);
    sprite_on(m, 0, 350, 99);
    m.vic().io_write(0x27, 7);
    vic_line_capture(m, true);
    std::vector<Wr> w;
    if (open) {
      for (int l = 98; l < 125; l++) {
        w.push_back({ l, 57, 0x16, 0xc0 }); /* after the 38 column compare, before the 40 column one */
        w.push_back({ l, 60, 0x16, 0xc8 });
      }
    }
    play(m, 3, w);
    const std::vector<uint8_t> f = vic_render(m);
    if (open) {
      US_CHECK_EQ_U(fpx(f, 362, 105), 7u, "sprite in open side border");
      US_CHECK_EQ_U(fpx(f, 383, 105), 6u, "open side border shows background");
      US_CHECK_EQ_U(fpx(f, 5, 106), 6u, "open side border reaches the following line");
      US_CHECK_EQ_U(fpx(f, 370, 130), 14u, "side border closed again");
    } else {
      US_CHECK_EQ_U(fpx(f, 362, 105), 14u, "closed border hides the sprite");
    }
  }
  /* Open bottom border: RSEL 0 after line 248 stops the flip-flop, a sprite lives in the open area */
  {
    Machine m;
    setup(m);
    for (int i = 0; i < 63; i++) m.ram().dma_write(static_cast<addr_t>(0x3000 + i), 0xff);
    sprite_on(m, 0, 24 + 100, 252);
    m.vic().io_write(0x27, 7);
    vic_line_capture(m, true);
    play(m, 3, { { 249, 5, 0x11, 0x13 }, { 300, 1, 0x11, 0x1b } });
    const std::vector<uint8_t> f = vic_render(m);
    US_CHECK_EQ_U(fpx(f, 10, 250), 6u + 8u, "bottom: last display lines under the border at the sides");
    US_CHECK_EQ_U(fpx(f, 200, 270), 6u, "open bottom border shows background");
    US_CHECK_EQ_U(fpx(f, 132 + 4, 260), 7u, "sprite in open bottom border");
    US_CHECK_EQ_U(fpx(f, 200, 51), 6u, "top line after the window is back");
  }
  /* Border open for good (Layers demo): RSEL 0 after line 248, RSEL 1 after line 51, both compares miss
   * and the vertical flip-flop stays clear over the frame wrap, top border shows background too */
  {
    Machine m;
    setup(m);
    m.ram().dma_write(0x3fff, 0);
    /* Capture runs through one normal frame first: the flip-flop opens at line 51 as on a real VIC */
    vic_line_capture(m, true);
    play(m, 2, {});
    play(m, 3, { { 53, 62, 0x11, 0x1b }, { 250, 31, 0x11, 0x13 } });
    const std::vector<uint8_t> f = vic_render(m);
    US_CHECK_EQ_U(fpx(f, 200, 30), 6u, "open top border over the frame wrap shows background");
    US_CHECK_EQ_U(fpx(f, 200, 270), 6u, "open bottom border stays open");
    US_CHECK_EQ_U(fpx(f, 10, 30), 14u, "side border stays closed");
    play(m, 3, { { 260, 1, 0x11, 0x1b } });
    const std::vector<uint8_t> g = vic_render(m);
    US_CHECK_EQ_U(fpx(g, 200, 30), 14u, "top border closes after a normal frame");
  }
}

/* One sprite in color 7 at line 100 with the given rows set, all borders open at the sides */
std::vector<uint8_t> sprite_frame(int n, int x, const std::vector<int> & bytes, std::vector<Wr> writes, uint8_t enable = 0xff,
                                  VideoModel model = VideoModel::Pal6569)
{
  Machine m;
  m.vic().set_model(model);
  setup(m);
  for (int b : bytes) m.ram().dma_write(static_cast<addr_t>(0x3000 + 64 * n + b), 0xff);
  sprite_on(m, n, x, 100);
  m.vic().io_write(static_cast<uint8_t>(0x27 + n), 7);
  m.vic().io_write(0x15, static_cast<uint8_t>((1 << n) & enable));
  vic_line_capture(m, true);
  open_side(writes, 98, 125);
  std::stable_sort(writes.begin(), writes.end(), [](const Wr & a, const Wr & b) {
    return a.raster != b.raster ? a.raster < b.raster : a.cycle < b.cycle;
  });
  play(m, 3, writes);
  return vic_render(m);
}

void test_sprite_rows(void)
{
  std::vector<int> all;
  for (int i = 0; i < 63; i++) all.push_back(i);

  /* Accesses past the X position: the row shows on the line that fetched it */
  std::vector<uint8_t> f = sprite_frame(0, 0x150, all, {});
  US_CHECK_EQ_U(fpx(f, 350, 100), 6u, "X before the accesses: nothing on the line of the match");
  US_CHECK_EQ_U(fpx(f, 350, 101), 7u, "first row one line below");
  US_CHECK_EQ_U(fpx(f, 350, 121), 7u, "last row");
  f = sprite_frame(0, 0x170, all, {});
  US_CHECK_EQ_U(fpx(f, 380, 100), 7u, "X behind the accesses: first row on the line of the match");
  US_CHECK_EQ_U(fpx(f, 380, 120), 7u, "last row one line higher");
  US_CHECK_EQ_U(fpx(f, 380, 121), 6u, "and gone after it");
  US_CHECK_EQ_U(fpx(f, 1, 101), 6u, "24 pixels end before the left edge");

  /* X runs to $1f7 on a line of 63 cycles */
  f = sprite_frame(0, 0x1f0, all, {});
  US_CHECK_EQ_U(fpx(f, 0, 105), 7u, "X $1f0 is the first column of the frame");
  US_CHECK_EQ_U(fpx(f, 24, 105), 6u, "24 pixels wide");
  f = sprite_frame(0, 0x1f8, all, {});
  US_CHECK_EQ_U(fpx(f, 0, 105), 6u, "X $1f8 never matches");
  US_CHECK_EQ_U(fpx(f, 10, 105), 6u, "nor wraps");

  /* Enabled between the two DMA checks: first byte is $ff, BA went low 2 cycles before it */
  f = sprite_frame(0, 100, {}, { { 99, 1, 0x15, 0 }, { 100, 56, 0x15, 1 } });
  US_CHECK_EQ_U(fpx(f, 108, 101), 7u, "late enable: first byte reads the open bus");
  US_CHECK_EQ_U(fpx(f, 116, 101), 6u, "late enable: second byte comes from memory");
  US_CHECK_EQ_U(fpx(f, 124, 101), 6u, "late enable: third too");
  US_CHECK_EQ_U(fpx(f, 108, 102), 6u, "late enable: second row is right");

  /* Y gone in the display cycle: DMA runs, no sprite */
  f = sprite_frame(0, 100, all, { { 99, 1, 0x01, 100 }, { 100, 57, 0x01, 200 } });
  US_CHECK_EQ_U(fpx(f, 110, 105), 6u, "no Y match in cycle 58: sprite stays hidden");

  /* Same on the line DMA restarts: display was on, stays on */
  f = sprite_frame(0, 100, all, { { 99, 1, 0x01, 100 }, { 121, 20, 0x01, 121 }, { 121, 57, 0x01, 200 } });
  US_CHECK_EQ_U(fpx(f, 110, 130), 7u, "restart without a match in cycle 58 shows");
  US_CHECK_EQ_U(fpx(f, 110, 142), 7u, "for 21 rows");
  US_CHECK_EQ_U(fpx(f, 110, 143), 6u, "and ends");

  /* Crunch: byte 1 leads the second row */
  f = sprite_frame(0, 100, { 1 }, { { 99, 1, 0x17, 1 }, { 101, 16, 0x17, 0 } });
  US_CHECK_EQ_U(fpx(f, 108, 101), 6u, "crunch: row 0 starts with byte 0");
  US_CHECK_EQ_U(fpx(f, 116, 101), 7u, "crunch: byte 1 in the middle");
  US_CHECK_EQ_U(fpx(f, 108, 102), 7u, "crunch: byte 1 at the left");
  US_CHECK_EQ_U(fpx(f, 116, 102), 6u, "crunch: byte 2 follows");

  /* Pointer read in cycle 58 */
  for (int cycle = 58; cycle <= 59; cycle++) {
    Machine m;
    setup(m);
    for (int i = 0; i < 63; i++) m.ram().dma_write(static_cast<addr_t>(0x3040 + i), 0xff);
    sprite_on(m, 0, 100, 100);
    m.vic().io_write(0x27, 7);
    vic_line_capture(m, true);
    play(m, 2, {});
    run_to(m, 100, cycle);
    m.ram().dma_write(0x07f8, 0xc1);
    run_to(m, 0, 1);
    f = vic_render(m);
    US_CHECK_EQ_U(fpx(f, 110, 101), cycle == 58 ? 7u : 6u, "pointer changed before or after its access");
    US_CHECK_EQ_U(fpx(f, 110, 102), 7u, "pointer changed: row after it");
  }
}

/* Colors of line 105 from frame column 104 on, one hex digit per pixel
 * Sprite 0 in color 7, $d025 2 and $d026 3, every byte holds the pattern, first pixel in column 108 at X 100 */
std::string split_row(uint8_t pattern, const std::vector<Wr> & start, std::vector<Wr> writes, int n, bool solid = false,
                      VideoModel model = VideoModel::Pal6569)
{
  Machine m;
  m.vic().set_model(model);
  setup(m);
  for (int i = 0; i < 63; i++) m.ram().dma_write(static_cast<addr_t>(0x3000 + i), pattern);
  for (int i = 0; solid && i < 40; i++) {
    m.ram().dma_write(static_cast<addr_t>(0x0400 + 6 * 40 + i), 1);
    m.ram().write_color(static_cast<addr_t>(6 * 40 + i), 5);
  }
  for (int i = 0; i < 8; i++) m.ram().dma_write(static_cast<addr_t>(0x2008 + i), 0xff);
  sprite_on(m, 0, 100, 100);
  m.vic().io_write(0x27, 7);
  m.vic().io_write(0x25, 2);
  m.vic().io_write(0x26, 3);
  for (const Wr & w : start) m.vic().io_write(w.reg, w.value);
  vic_line_capture(m, true);
  /* Back to the start values one line below */
  const size_t splits = writes.size();
  for (size_t i = 0; i < splits; i++) writes.push_back({ 106, 60, writes[i].reg, m.vic().peek(writes[i].reg) });
  play(m, 3, writes);
  const std::vector<uint8_t> f = vic_render(m);
  std::string row;
  for (int x = 104; x < 104 + n; x++) row += "0123456789abcdef"[fpx(f, x, 105) & 15];
  return row;
}

void check_row(const std::string & got, const std::string & want, const char * what)
{
  if (got != want) printf("  %s\n    got  %s\n    want %s\n", what, got.c_str(), want.c_str());
  US_CHECK(got == want, "row with a register split");
}

/* Eight pixels from frame column 128 on, mode bits change from one set to another at cycle 30 of line 60
 * Codes $21, color RAM 13, background 6, every fetch reads the pattern */
std::string mode_edge(VideoModel model, uint8_t from, uint8_t to, uint8_t pattern)
{
  Machine m;
  m.vic().set_model(model);
  setup(m);
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 0x21);
  for (addr_t a = 0x2000; a < 0x4000; a++) m.ram().dma_write(a, pattern);
  for (int i = 0; i < 1000; i++) m.ram().write_color(static_cast<addr_t>(i), 13);
  vic_line_capture(m, true);
  const auto d011 = [](uint8_t mode) { return static_cast<uint8_t>(0x1b | (mode & 0x60)); };
  const auto d016 = [](uint8_t mode) { return static_cast<uint8_t>(0xc8 | (mode & 0x10)); };
  play(m, 3, { { 60, 1, 0x11, d011(from) }, { 60, 1, 0x16, d016(from) },
               { 60, 30, 0x11, d011(to) }, { 60, 30, 0x16, d016(to) },
               { 61, 1, 0x11, 0x1b }, { 61, 1, 0x16, 0xc8 } });
  const std::vector<uint8_t> f = vic_render(m);
  std::string row;
  for (int x = 128; x < 136; x++) row += "0123456789abcdef"[fpx(f, x, 60) & 15];
  return row;
}

/* Mode bits: 40 is ECM, 20 BMM, 10 MCM */
void test_mode_splits(void)
{
  const VideoModel pal = VideoModel::Pal6569, ntsc = VideoModel::Ntsc6567R8;
  check_row(mode_edge(pal, 0x00, 0x60, 0xff), "dddd0000", "ECM and BMM set");
  check_row(mode_edge(ntsc, 0x00, 0x60, 0xff), "dddd0000", "ECM and BMM set, NTSC");
  check_row(mode_edge(pal, 0x20, 0x00, 0xff), "222222dd", "bitmap to text");
  check_row(mode_edge(ntsc, 0x20, 0x00, 0xff), "222222dd", "bitmap to text, NTSC");
  check_row(mode_edge(pal, 0x60, 0x40, 0xff), "00000ddd", "BMM clears in an invalid mode");
  check_row(mode_edge(ntsc, 0x60, 0x40, 0xff), "000000dd", "BMM clears in an invalid mode, NTSC");
  check_row(mode_edge(pal, 0x30, 0x10, 0xff), "ddddd555", "BMM clears in a multicolor bitmap");
  check_row(mode_edge(ntsc, 0x30, 0x10, 0xff), "dddddd55", "BMM clears in a multicolor bitmap, NTSC");
  /* Pairs 00 01 10 11: pixel 5 is in the pair 10, its own bit is clear */
  check_row(mode_edge(pal, 0x50, 0x40, 0x1b), "00000ddd", "MCM clears in an invalid mode");
  check_row(mode_edge(ntsc, 0x50, 0x40, 0x1b), "0000dddd", "MCM clears in an invalid mode, NTSC");

  /* g-access of column 14 is in cycle 30: a cleared BMM reaches the address one cycle late, a set one at once */
  for (int set = 0; set < 2; set++) {
    Machine m;
    setup(m);
    for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 0x21);
    for (int i = 0; i < 1000; i++) m.ram().write_color(static_cast<addr_t>(i), 13);
    for (int col = 0; col < 40; col++) m.ram().dma_write(static_cast<addr_t>(0x2000 + (40 + col) * 8 + 1), 0xff);
    m.ram().dma_write(0x2000 + 0x21 * 8 + 1, 0x00);
    vic_line_capture(m, true);
    /* Columns 13-15 draw after the edge: colors of a new mode, bits of either fetch */
    const uint8_t from = set ? 0x1b : 0x3b, to = set ? 0x3b : 0x1b;
    play(m, 3, { { 60, 1, 0x11, from }, { 60, 30, 0x11, to }, { 61, 1, 0x11, 0x1b } });
    const std::vector<uint8_t> f = vic_render(m);
    US_CHECK_EQ_U(col_at(f, 13, 60), set ? 1u : 13u, set ? "BMM set: glyph before it" : "BMM cleared: bitmap before it");
    US_CHECK_EQ_U(col_at(f, 14, 60), set ? 2u : 13u, set ? "BMM set: bitmap at once" : "BMM cleared: bitmap once more");
    US_CHECK_EQ_U(col_at(f, 15, 60), set ? 2u : 6u, set ? "BMM set: bitmap" : "BMM cleared: glyph after it");
  }

  /* Bitmap in RAM to glyphs in character ROM: low byte of bitmap address $01b1, page of glyph $21 */
  std::vector<data_t> rom(0x1000, 0);
  rom[0x01b1] = 0xff;
  Machine m;
  setup(m);
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 0x21);
  for (int i = 0; i < 1000; i++) m.ram().write_color(static_cast<addr_t>(i), 13);
  m.mmu().roms.chargen = rom.data();
  m.vic().io_write(0x18, 0x14);
  vic_line_capture(m, true);
  play(m, 3, { { 60, 1, 0x11, 0x3b }, { 60, 30, 0x11, 0x1b } });
  const std::vector<uint8_t> f = vic_render(m);
  US_CHECK_EQ_U(col_at(f, 14, 60), 13u, "RAM to character ROM: mixed address");
  US_CHECK_EQ_U(col_at(f, 15, 60), 6u, "column after it reads its glyph");
}

/* A write at cycle 29 meets the sprite in columns 120-127 */
void test_sprite_splits(void)
{
  const std::string gap = "6666";
  const auto rep = [](const char * part, int n) { std::string r; while (n-- > 0) r += part; return r; };

  /* Colors: from pixel 1 */
  check_row(split_row(0xff, {}, { { 105, 29, 0x27, 5 } }, 32), gap + rep("7", 13) + rep("5", 11) + gap, "split of $d027");
  check_row(split_row(0x55, { { 0, 0, 0x1c, 1 } }, { { 105, 29, 0x25, 5 } }, 32), gap + rep("2", 13) + rep("5", 11) + gap,
            "split of $d025");
  check_row(split_row(0xff, { { 0, 0, 0x1c, 1 } }, { { 105, 29, 0x26, 5 } }, 32), gap + rep("3", 13) + rep("5", 11) + gap,
            "split of $d026");

  /* Priority: from pixel 6 */
  check_row(split_row(0xff, {}, { { 105, 29, 0x1b, 1 } }, 32, true), "5555" + rep("7", 18) + rep("5", 10),
            "sprite goes behind graphics");
  check_row(split_row(0xff, { { 0, 0, 0x1b, 1 } }, { { 105, 29, 0x1b, 0 } }, 32, true), rep("5", 22) + rep("7", 6) + "5555",
            "sprite comes to the front");

  /* X expansion: from pixel 6, the flip-flop carries on */
  check_row(split_row(0xaa, {}, { { 105, 29, 0x1d, 1 } }, 38), gap + rep("76", 9) + rep("7766", 3) + gap, "narrow to wide");
  check_row(split_row(0xaa, { { 0, 0, 0x1d, 1 } }, { { 105, 29, 0x1d, 0 } }, 41), gap + rep("7766", 4) + "776" + rep("76", 7) + gap,
            "wide to narrow");
  check_row(split_row(0xaa, { { 0, 0, 0x1d, 1 }, { 0, 0, 0x00, 101 } }, { { 105, 29, 0x1d, 0 } }, 42),
            "6" + gap + rep("7766", 4) + "776" + rep("76", 7) + gap, "wide to narrow in the second half of a step");

  /* Multicolor: from pixel 7, the change clears the flip-flop and the pair after it starts one pixel later */
  check_row(split_row(0xff, {}, { { 105, 29, 0x1c, 1 } }, 32), gap + rep("7", 20) + rep("3", 4) + gap, "hires to multicolor");
  check_row(split_row(0x1b, { { 0, 0, 0x1c, 1 } }, { { 105, 29, 0x1c, 0 } }, 32), gap + rep("66227733", 2) + "662" + "77677" + gap,
            "multicolor to hires");

  /* X position: the compare sees a write one cycle later, a sprite in flight runs on */
  check_row(split_row(0xff, { { 0, 0, 0x00, 200 } }, { { 105, 26, 0x00, 100 } }, 32), gap + rep("7", 24) + gap, "X in time");
  check_row(split_row(0xff, { { 0, 0, 0x00, 200 } }, { { 105, 27, 0x00, 100 } }, 32), rep("6", 32), "X one cycle late");
  check_row(split_row(0xff, {}, { { 105, 29, 0x00, 150 } }, 80), gap + rep("7", 24) + rep("6", 52),
            "X moved ahead: register is empty at the second match");
  check_row(split_row(0xff, { { 0, 0, 0x1d, 1 } }, { { 105, 29, 0x00, 116 } }, 56), gap + rep("7", 48) + gap,
            "second match inside the sprite does nothing");

  /* Second match behind the own accesses shows the row of the line below, that line stays empty */
  std::vector<int> all;
  for (int i = 0; i < 63; i++) all.push_back(i);
  const std::vector<uint8_t> f = sprite_frame(0, 100, all, { { 105, 40, 0x00, 0x70 }, { 105, 40, 0x10, 1 },
                                                             { 106, 10, 0x00, 100 }, { 106, 10, 0x10, 0 } });
  US_CHECK_EQ_U(fpx(f, 110, 105), 7u, "first match draws");
  US_CHECK_EQ_U(fpx(f, 380, 105), 7u, "second match on the same line draws");
  US_CHECK_EQ_U(fpx(f, 110, 106), 6u, "row is used up on the line below");
  US_CHECK_EQ_U(fpx(f, 110, 107), 7u, "and back after it");
}

/* 8565 and 8562: modes, colors and sprite multicolor change at other pixels than on 6569 and 6567 */
void test_hmos_splits(void)
{
  const std::string gap = "6666";
  const auto rep = [](const char * part, int n) { std::string r; while (n-- > 0) r += part; return r; };
  for (const VideoModel model : { VideoModel::Pal8565, VideoModel::Ntsc8562 }) {
    check_row(mode_edge(model, 0x00, 0x60, 0xff), "dddddddd", "8565: ECM and BMM change behind pixel 7");
    check_row(mode_edge(model, 0x20, 0x00, 0xff), "22222222", "8565: a cleared BMM as well");
    check_row(mode_edge(model, 0x50, 0x40, 0x1b), "0000dddd", "8565: MCM clears at pixel 4");
  }

  /* A written color is light grey for one pixel, the same value too */
  const VideoModel c64c = VideoModel::Pal8565;
  check_row(split_row(0xff, {}, { { 105, 29, 0x27, 5 } }, 32, false, c64c), gap + rep("7", 12) + "f" + rep("5", 11) + gap,
            "8565: split of $d027");
  check_row(split_row(0xff, {}, { { 105, 29, 0x27, 7 } }, 32, false, c64c), gap + rep("7", 12) + "f" + rep("7", 11) + gap,
            "8565: $d027 written with its own value");
  check_row(split_row(0x00, {}, { { 105, 29, 0x21, 5 } }, 32), rep("6", 17) + rep("5", 15), "6569: split of $d021");
  check_row(split_row(0x00, {}, { { 105, 29, 0x21, 5 } }, 32, false, c64c), rep("6", 16) + "f" + rep("5", 15),
            "8565: split of $d021");
  check_row(split_row(0x00, {}, { { 105, 29, 0x22, 5 } }, 32, false, c64c), rep("6", 32), "8565: no dot in other colors");

  /* Multicolor: from pixel 6 */
  check_row(split_row(0x1b, { { 0, 0, 0x1c, 1 } }, { { 105, 29, 0x1c, 0 } }, 32, false, c64c),
            gap + rep("66227733", 2) + "66677677" + gap, "8565: multicolor to hires");
  check_row(split_row(0x1b, { { 0, 0, 0x1c, 1 }, { 0, 0, 0x00, 103 } }, { { 105, 29, 0x1c, 0 } }, 35, false, c64c),
            "666" + gap + rep("66227733", 2) + "66677677" + gap, "8565: multicolor to hires inside a pair, its color stays");
}

/* 8565 and 8562: a multicolor pair that starts as its sprite reads data shows bit 7 of the pointer */
void test_pointer_race(void)
{
  const auto row = [](VideoModel model, int x, uint8_t pointer, uint8_t byte) {
    Machine m;
    m.vic().set_model(model);
    setup(m);
    for (int i = 0; i < 63; i++) m.ram().dma_write(static_cast<addr_t>(64 * pointer + i), byte);
    sprite_on(m, 0, x, 100);
    m.ram().dma_write(0x07f8, pointer);
    for (const Wr & w : { Wr{ 0, 0, 0x27, 7 }, Wr{ 0, 0, 0x25, 2 }, Wr{ 0, 0, 0x26, 3 }, Wr{ 0, 0, 0x1c, 1 }, Wr{ 0, 0, 0x15, 1 } }) {
      m.vic().io_write(w.reg, w.value);
    }
    vic_line_capture(m, true);
    std::vector<Wr> writes;
    open_side(writes, 98, 125);
    play(m, 3, writes);
    const std::vector<uint8_t> f = vic_render(m);
    std::string s;
    for (int i = x + 8; i < 372; i++) s += "0123456789abcdef"[fpx(f, i, 110)];
    return s;
  };
  const std::string end = "66", threes(18, '3'), sevens(18, '7');
  check_row(row(VideoModel::Pal6569, 0x150, 0x30, 0xff), threes + "33333333" + end, "6569: held pair stays 11");
  check_row(row(VideoModel::Pal6569, 0x150, 0xc0, 0xaa), sevens + "77777777" + end, "6569: held pair stays 10");
  check_row(row(VideoModel::Pal8565, 0x150, 0x30, 0xff), threes + "77777777" + end, "8565: 11 turns 10, pointer below $80");
  check_row(row(VideoModel::Pal8565, 0x150, 0xc0, 0xaa), sevens + "33333333" + end, "8565: 10 turns 11, pointer from $80");
  check_row(row(VideoModel::Pal8565, 0x150, 0x30, 0xaa), sevens + "77777777" + end, "8565: 10 stays, pointer below $80");
  check_row(row(VideoModel::Pal8565, 0x151, 0x30, 0xff), threes.substr(1) + "33333333" + end, "8565: pair that started a pixel earlier");
  /* Accesses of a 65 cycle line are one cycle later */
  check_row(row(VideoModel::Ntsc8562, 0x158, 0x30, 0xff), threes + "77", "8562: 11 turns 10");
  check_row(row(VideoModel::Ntsc6567R8, 0x158, 0x30, 0xff), threes + "33", "6567R8: held pair stays 11");
}

/* 6569R1 switches sprite display on in time for a match at X $163: open bus bytes one line above it */
void test_first_6569_sprite(void)
{
  std::vector<int> all;
  for (int i = 0; i < 63; i++) all.push_back(i);
  for (const VideoModel model : { VideoModel::Pal6569, VideoModel::Pal6569R1 }) {
    const uint8_t want = (model == VideoModel::Pal6569) ? 6 : 7;
    const std::vector<uint8_t> f = sprite_frame(3, 0x163, all, {}, 0xff, model);
    US_CHECK_EQ_U(fpx(f, 0x16b, 100), 6u, "X $163: line above the sprite, first pixel");
    US_CHECK_EQ_U(fpx(f, 0x16c, 100), want, "X $163: one pixel later");
    US_CHECK_EQ_U(fpx(f, 0x16b, 101), 7u, "X $163: sprite itself");
    US_CHECK_EQ_U(fpx(sprite_frame(3, 0x162, all, {}, 0xff, model), 0x16c, 100), 6u, "X $162: nothing above");
  }
}

void test_split_collisions(void)
{
  /* Widened in flight, sprite 0 reaches sprite 1 */
  for (int wide = 0; wide <= 1; wide++) {
    Machine m;
    setup(m);
    for (int i = 0; i < 128; i++) m.ram().dma_write(static_cast<addr_t>(0x3000 + i), 0xff);
    sprite_on(m, 0, 100, 100);
    sprite_on(m, 1, 128, 100);
    vic_line_capture(m, true);
    play(m, 3, { { 105, 29, 0x1d, static_cast<uint8_t>(wide) }, { 106, 10, 0x1d, 0 } });
    US_CHECK_EQ_U(m.vic().io_read(0x1e), wide ? 3u : 0u, "collision follows a split of $d01d");
  }

  /* A read holds the register clear for 12 pixels: one dot at X 99 or 100, columns 107 and 108 */
  for (int reg = 0x1e; reg <= 0x1f; reg++) {
    for (int x = 99; x <= 100; x++) {
      for (int cycle = 25; cycle <= 27; cycle++) {
        Machine m;
        setup(m);
        for (int i = 0; i < 128; i++) m.ram().dma_write(static_cast<addr_t>(0x3000 + i), (i & 63) == 12 ? 0x80 : 0);
        for (int i = 0; i < 8; i++) m.ram().dma_write(static_cast<addr_t>(0x2008 + i), 0xff);
        for (int i = 0; i < 40; i++) m.ram().dma_write(static_cast<addr_t>(0x0400 + 6 * 40 + i), 1);
        sprite_on(m, 0, x, 100);
        sprite_on(m, 1, x, 100);
        vic_line_capture(m, true);
        play(m, 3, {});
        run_to(m, 105, cycle);
        m.vic().io_read(static_cast<uint8_t>(reg));
        run_to(m, 105, 40);
        const bool lost = cycle == 27 || (cycle == 26 && x == 99);
        US_CHECK_EQ_U(m.vic().io_read(static_cast<uint8_t>(reg)), lost ? 0u : 3u, "hit after a read of the register");
      }
    }
  }
}

void test_collisions(void)
{
  Machine m;
  setup(m);
  for (int i = 0; i < 63; i++) {
    m.ram().dma_write(static_cast<addr_t>(0x3000 + i), 0xff);
    m.ram().dma_write(static_cast<addr_t>(0x3040 + i), 0xff);
  }
  sprite_on(m, 0, 24, 100);
  sprite_on(m, 1, 30, 105);
  /* Capture off: registers never change */
  play(m, 2, {});
  US_CHECK_EQ_U(m.vic().io_read(0x1e), 0u, "no sprite collision without capture");
  vic_line_capture(m, true);
  play(m, 3, {});
  US_CHECK((m.vic().irq_flags() & 0x04) != 0, "sprite-sprite IRQ flag set");
  US_CHECK_EQ_U(m.vic().io_read(0x1e), 3u, "sprites 0 and 1 collide");
  US_CHECK_EQ_U(m.vic().io_read(0x1e), 0u, "register clears on read");
  US_CHECK_EQ_U(m.vic().io_read(0x1f), 0u, "no sprite-data collision on empty background");
  /* IRQ once: the register was read (zero), a later frame raises the flag again */
  m.vic().io_write(0x19, 0x0f);
  US_CHECK_EQ_U(m.vic().irq_flags() & 0x0f, 0u, "IRQ flag acknowledged");
  play(m, 1, {});
  US_CHECK((m.vic().irq_flags() & 0x04) != 0, "IRQ again after the register was read");
  /* Register holds bits: more collisions raise nothing until it is read */
  m.vic().io_write(0x19, 0x0f);
  play(m, 2, {});
  US_CHECK_EQ_U(m.vic().irq_flags() & 0x04, 0u, "no new IRQ while the register holds bits");
  US_CHECK_EQ_U(m.vic().io_read(0x1e), 3u, "collision bits stay set meanwhile");

  /* Set in the cycle of the pixel */
  run_to(m, 106, 18);
  US_CHECK_EQ_U(m.vic().io_read(0x1e), 0u, "no hit before X 30");
  run_to(m, 106, 22);
  US_CHECK_EQ_U(m.vic().io_read(0x1e), 3u, "hit on the same line");
  run_to(m, 0, 1);

  /* Sprite against foreground graphics */
  m.vic().io_write(0x15, 0x01);
  m.vic().io_write(0x01, 50);
  m.ram().dma_write(0x0400, 1);
  m.ram().dma_write(0x2008, 0x80);
  m.ram().write_color(0, 5);
  play(m, 2, {});
  US_CHECK((m.vic().io_read(0x1f) & 1) != 0, "sprite on foreground sets $d01f");
  US_CHECK((m.vic().irq_flags() & 0x02) != 0, "sprite-data IRQ flag set");
  m.vic().io_write(0x01, 150);
  m.vic().io_read(0x1f);
  play(m, 2, {});
  US_CHECK_EQ_U(m.vic().io_read(0x1f), 0u, "sprite on background only");
}

/* Opt in picture check: US_VIC_PRG=file.prg US_VIC_OUT=out.ppm [US_VIC_FRAMES=n] writes the captured
 * picture to out.ppm and the snapshot picture to out.ppm.snap.ppm for a look with an image viewer */
void test_dump_env(void)
{
  const char * prg_path = getenv("US_VIC_PRG");
  const char * out = getenv("US_VIC_OUT");
  if (prg_path == nullptr || out == nullptr) return;
  const char * frames_env = getenv("US_VIC_FRAMES");
  const unsigned frames = frames_env ? static_cast<unsigned>(atoi(frames_env)) : 300;
  std::vector<data_t> prg;
  US_CHECK(load_binary(prg_path, prg), "picture check: PRG file reads");
  TestC64 c64;
  NullSidBackend backend;
  c64.machine.set_sid_backend(backend);
  Player player(c64.machine);
  US_CHECK(player.load_prg(prg.data(), prg.size()), "picture check: PRG loads");
  vic_line_capture(c64.machine, true);
  US_CHECK(player.init_prg(), "picture check: PRG starts");
  player.run_frames(frames);
  const std::vector<uint8_t> line = vic_render(c64.machine);
  /* Cost of capture: 200 more frames with it on and off */
  const auto timed = [&](bool on) {
    vic_line_capture(c64.machine, on);
    const auto t0 = std::chrono::steady_clock::now();
    player.run_frames(200);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  };
  const double on_ms = timed(true);
  const double off_ms = timed(false);
  printf("  picture check: 200 frames %.1f ms with capture, %.1f ms without\n", on_ms, off_ms);
  const std::vector<uint8_t> snap = vic_render(c64.machine);
  for (int i = 0; i < 2; i++) {
    const std::string name = i == 0 ? std::string(out) : std::string(out) + ".snap.ppm";
    FILE * f = fopen(name.c_str(), "wb");
    US_CHECK(f != nullptr, "picture check: output opens");
    if (f == nullptr) continue;
    const std::string ppm = vic_frame_ppm(i == 0 ? line : snap);
    fwrite(ppm.data(), 1, ppm.size(), f);
    fclose(f);
  }
  printf("  picture check: %s after %u frames, $d011 %02x $d016 %02x $d018 %02x\n", prg_path, frames,
         c64.machine.vic().peek(0x11), c64.machine.vic().peek(0x16), c64.machine.vic().peek(0x18));
}

} /* namespace */

int us_test_vic_render(void)
{
  US_TEST_BEGIN("util/vic_render");

  test_display_off();
  test_text_modes();
  test_bitmap_modes();
  test_sprites();
  test_scroll_and_windows();
  test_output();
  test_braille_kitty();
  test_lines_equal_snapshot();
  test_raster_bars();
  test_fli();
  test_forced_bad_lines();
  test_fld_and_crunch();
  test_open_borders();
  test_cycle_accuracy();
  test_memory_timing();
  test_den_edges();
  test_sprites_lines();
  test_sprite_rows();
  test_mode_splits();
  test_sprite_splits();
  test_hmos_splits();
  test_pointer_race();
  test_first_6569_sprite();
  test_split_collisions();
  test_collisions();
  test_dump_env();

  US_TEST_END("util/vic_render");
}

US_TEST_MAIN(us_test_vic_render)

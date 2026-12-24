/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_vic.cpp
 * Cycles per frame for all four video models, raster interrupt cycle,
 * cycles stolen by bad lines and sprites, and the Acid800 timing tests
 * (machine timing through the raster counter)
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

#include <vector>
#include <cstdio>

#include "core/bus.h"
#include "machine_harness.h"
#include "mos6569.h"
#include "test_common.h"
#include "tests.h"
#include "vic_fetch.h"
#include "vic_timing.h"
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#include "vic_render.h"
#endif

#ifndef US_ASSET_DIR
#define US_ASSET_DIR "assets"
#endif

using namespace usbsid;
using namespace us_test;

namespace {

/* A VIC on a bus with nothing else on it */
struct VicRig {
  Bus bus;
  Mos6569 vic;

  explicit VicRig(VideoModel model = VideoModel::Pal6569) : vic(bus, model) {}

  void run(unsigned cycles) { for (unsigned i = 0; i < cycles; i++) vic.tick(); }
  void write(uint8_t reg, data_t v) { vic.io_write(reg, v); }
  data_t read(uint8_t reg) { return vic.io_read(reg); }

  /* advance to the first cycle of a raster line */
  void goto_line(uint16_t line)
  {
    for (unsigned i = 0; i < 400000; i++) {
      if (vic.raster() == line && vic.cycle_in_line() == 1) return;
      vic.tick();
    }
  }
};

/* ---- the frame ---------------------------------------------------------- */

int test_frame_timing(void)
{
  const VideoModel models[] = {
    VideoModel::Pal6569, VideoModel::Ntsc6567R8,
    VideoModel::Ntsc6567R56A, VideoModel::PalN6572,
    VideoModel::Pal8565, VideoModel::Ntsc8562,
    VideoModel::Pal6569R1, VideoModel::Pal6569R5,
  };

  for (VideoModel model : models) {
    const VicTiming & t = vic_timing(model);
    VicRig r(model);

    /* count the cycles between two frame boundaries */
    while (!(r.vic.raster() == 0 && r.vic.cycle_in_line() == 1)) r.run(1);
    const uint64_t frame_before = r.vic.frames();
    unsigned cycles = 0;
    do {
      r.run(1);
      ++cycles;
    } while (r.vic.frames() == frame_before);

    US_CHECK(vic_is_pal(model) == (t.lines_per_frame == 312), "%s has the lines of its standard", t.name);
    ++us_test_checks;
    const unsigned expected = vic_cycles_per_frame(model);
    if (cycles != expected) {
      ++us_test_failures;
      printf("  FAIL %s: %u cycles per frame, expected %u\n",
             t.name, cycles, expected);
    } else {
      printf("  %-16s %2u cycles x %3u lines = %u per frame, %.2f Hz\n",
             t.name, t.cycles_per_line, t.lines_per_frame, expected,
             static_cast<double>(t.clock_hz) / expected);
    }

    /* the raster register follows the line, including the ninth bit */
    r.goto_line(0x100);
    r.run(1);                     /* read after the VIC phase of cycle 1 */
    US_CHECK_EQ_U(r.read(0x12), 0x00u, "raster low byte wraps");
    US_CHECK_EQ_U(r.read(0x11) & 0x80, 0x80u, "raster bit 8 in $d011");
    r.goto_line(0x37);
    r.run(1);
    US_CHECK_EQ_U(r.read(0x12), 0x37u, "raster low byte");
    US_CHECK_EQ_U(r.read(0x11) & 0x80, 0x00u, "raster bit 8 clear again");
  }

  return 0;
}

/* ---- the raster interrupt ---------------------------------------------- */

int test_raster_irq(void)
{
  {
    VicRig r;
    r.write(0x1a, 0x01);          /* enable the raster interrupt */
    r.write(0x12, 0x64);          /* on line 100 */
    r.write(0x11, 0x1b);          /* raster bit 8 clear */

    r.goto_line(99);
    US_CHECK(r.bus.irq_asserted() == false, "no interrupt before the line");

    /* the compare happens in the first cycle of the line */
    r.run(1);
    while (r.vic.raster() != 100) r.run(1);
    US_CHECK_EQ_U(r.vic.cycle_in_line(), 1u, "stopped at the start of line 100");
    r.run(1);
    US_CHECK(r.bus.irq_asserted(), "the raster interrupt fired on cycle 1");
    US_CHECK_EQ_U(r.read(0x19) & 0x81, 0x81u, "$d019 reports raster and bit 7");

    /* writing a one to the flag acknowledges it */
    r.write(0x19, 0x01);
    US_CHECK(r.bus.irq_asserted() == false, "acknowledged");
    US_CHECK_EQ_U(r.read(0x19) & 0x0f, 0x00u, "flag cleared");
  }

  {
    /* a masked interrupt still records its flag but does not pull the line */
    VicRig r;
    r.write(0x1a, 0x00);
    r.write(0x12, 0x10);
    r.goto_line(0x11);
    US_CHECK(r.bus.irq_asserted() == false, "masked raster does not interrupt");
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x01u, "but the flag is set");

    /* unmasking it delivers immediately */
    r.write(0x1a, 0x01);
    US_CHECK(r.bus.irq_asserted(), "unmasking delivers the pending flag");
  }

  {
    /* line 0 is compared one cycle later, because the counter wraps there */
    VicRig r;
    r.write(0x1a, 0x01);
    r.write(0x12, 0x00);
    r.write(0x11, 0x1b);
    /* stop on the last line of the frame and clear anything pending, the following line 0 is observed */
    r.goto_line(static_cast<uint16_t>(r.vic.timing().lines_per_frame - 1));
    r.write(0x19, 0x01);
    while (r.vic.raster() != 0) r.run(1);
    US_CHECK_EQ_U(r.vic.cycle_in_line(), 1u, "at the first cycle of line 0");
    US_CHECK(r.bus.irq_asserted() == false, "nothing yet");
    r.run(1);                     /* cycle 1 is processed */
    US_CHECK(r.bus.irq_asserted() == false, "line 0 does not fire on cycle 1");
    r.run(1);                     /* cycle 2 is processed */
    US_CHECK(r.bus.irq_asserted(), "line 0 fires on cycle 2");
  }

  return 0;
}

/* ---- bad lines and the cycles they steal -------------------------------- */

int test_badlines(void)
{
  {
    /* with the display off there are no bad lines at all */
    VicRig r;
    r.write(0x11, 0x0b);          /* DEN clear, yscroll 3 */
    r.goto_line(0);
    unsigned ba_low = 0;
    for (unsigned i = 0; i < vic_cycles_per_frame(VideoModel::Pal6569); i++) {
      r.run(1);
      if (!r.bus.ba()) ba_low++;
    }
    US_CHECK_EQ_U(ba_low, 0u, "a blanked screen steals nothing");
  }

  {
    /* with the display on, one bad line every eight raster lines in the display window, each holding BA low for 43 cycles */
    VicRig r;
    r.write(0x11, 0x1b);          /* DEN set, yscroll 3 */
    r.goto_line(0);

    unsigned ba_low = 0;
    unsigned badlines = 0;
    uint16_t last_line = 0xffff;
    for (unsigned i = 0; i < vic_cycles_per_frame(VideoModel::Pal6569); i++) {
      r.run(1);
      if (!r.bus.ba()) ba_low++;
      if (r.vic.badline() && r.vic.raster() != last_line) {
        last_line = r.vic.raster();
        badlines++;
      }
    }
    US_CHECK_EQ_U(badlines, 25u, "25 bad lines in a PAL frame");
    US_CHECK_EQ_U(ba_low, 25u * 43u, "each bad line holds BA low for 43 cycles");
  }

  {
    /* the vertical scroll picks which line of each block is the bad one */
    VicRig r;
    r.write(0x11, 0x18);          /* DEN set, yscroll 0 */
    r.goto_line(0x30);
    US_CHECK(r.vic.badline(), "line $30 is a bad line with yscroll 0");
    r.goto_line(0x31);
    US_CHECK(r.vic.badline() == false, "line $31 is not");
    r.goto_line(0x38);
    US_CHECK(r.vic.badline(), "line $38 is, eight lines later");
  }

  {
    /* DEN edges of line $30: a write in the last cycle of a line shows in cycle 1 of the following one */
    struct Case { const char * what; uint16_t line; unsigned cycle; data_t before, after; bool on; };
    const Case cases[] = {
      { "DEN set in the last cycle of line $30",     0x31, 1, 0x0b, 0x1b, true },
      { "DEN set in cycle 1 of line $31",            0x31, 2, 0x0b, 0x1b, false },
      { "DEN cleared in the last cycle of line $2f", 0x30, 1, 0x1b, 0x0b, false },
      { "DEN cleared in cycle 1 of line $30",        0x30, 2, 0x1b, 0x0b, true },
    };
    for (const Case & c : cases) {
      VicRig r;
      r.write(0x11, c.before);
      r.goto_line(c.line);
      r.run(c.cycle - 1);
      r.write(0x11, c.after);
      unsigned ba_low = 0;
      for (unsigned i = 0; i < 210u * 63u; i++) {
        r.run(1);
        if (!r.bus.ba()) ba_low++;
      }
      US_CHECK(ba_low == (c.on ? 25u * 43u : 0u), "%s: BA low for %u cycles", c.what, ba_low);
    }
  }

  {
    /* a condition made late pulls BA at once and lets go when it is taken away */
    VicRig r;
    r.write(0x11, 0x1b);
    r.goto_line(0x34);
    r.run(19);
    US_CHECK(r.bus.ba(), "line $34 is no bad line with yscroll 3");
    r.write(0x11, 0x1c);
    US_CHECK(!r.bus.ba(), "yscroll 4 in cycle 19 makes it one");
    r.run(1);
    US_CHECK(!r.bus.ba(), "BA stays low");
    r.write(0x11, 0x1b);
    US_CHECK(r.bus.ba(), "yscroll 3 takes the condition away");
    r.run(30);
    US_CHECK(r.bus.ba(), "and BA stays high");
  }

  return 0;
}

/* ---- light pen ---------------------------------------------------------- */

int test_light_pen(void)
{
  struct Case { VideoModel model; unsigned cycle; data_t x; };
  const Case cases[] = {
    { VideoModel::Pal6569, 14, 0x02 },     { VideoModel::Pal6569, 13, 0xfa },
    { VideoModel::Pal6569, 63, 0xc6 },     { VideoModel::Pal6569, 1, 0xca },
    { VideoModel::Ntsc6567R8, 13, 0xfe },  { VideoModel::Ntsc6567R8, 62, 0xc2 },
    { VideoModel::Ntsc6567R8, 63, 0xc2 },  { VideoModel::Ntsc6567R8, 65, 0xca },
    { VideoModel::PalN6572, 63, 0xc2 },    { VideoModel::PalN6572, 65, 0xca },
    { VideoModel::Ntsc6567R56A, 13, 0xfe }, { VideoModel::Ntsc6567R56A, 64, 0xca },
    { VideoModel::Pal8565, 14, 0x01 },     { VideoModel::Pal8565, 63, 0xc5 },
    { VideoModel::Ntsc8562, 13, 0xfd },    { VideoModel::Ntsc8562, 65, 0xc9 },
  };
  for (const Case & c : cases) {
    VicRig r(c.model);
    r.goto_line(100);
    r.run(c.cycle - 1);
    r.vic.set_light_pen(false);
    US_CHECK(r.read(0x13) == c.x, "%s cycle %u: X $%02x want $%02x", r.vic.timing().name, c.cycle,
             r.read(0x13), c.x);
    US_CHECK_EQ_U(r.read(0x14), 100u, "latched line");
  }

  VicRig r;
  r.write(0x1a, 0x08);
  r.goto_line(100);
  r.run(29);
  r.vic.set_light_pen(true);
  US_CHECK_EQ_U(r.read(0x19) & 0x08, 0u, "a high line does nothing");
  r.vic.set_light_pen(false);
  const data_t x = r.read(0x13);
  US_CHECK_EQ_U(x, 4u * (30 - 14) + 2, "X in cycle 30");
  US_CHECK_EQ_U(r.read(0x19) & 0x88, 0x88u, "light pen interrupt flag");
  US_CHECK(r.bus.irq_asserted(), "and the line");
  r.write(0x19, 0x08);
  US_CHECK(!r.bus.irq_asserted(), "acknowledged");
  r.write(0x13, 0x55);
  r.write(0x14, 0x55);
  US_CHECK_EQ_U(r.read(0x13), x, "the CPU does not write $d013");
  US_CHECK_EQ_U(r.read(0x14), 100u, "nor $d014");

  /* Once per frame */
  r.vic.set_light_pen(true);
  r.goto_line(150);
  r.vic.set_light_pen(false);
  US_CHECK_EQ_U(r.read(0x14), 100u, "second edge in a frame latches nothing");
  US_CHECK(!r.bus.irq_asserted(), "and interrupts nothing");
  r.vic.set_light_pen(true);
  r.goto_line(0);
  r.goto_line(150);
  r.vic.set_light_pen(false);
  US_CHECK_EQ_U(r.read(0x14), 150u, "the following frame latches again");
  r.write(0x19, 0x08);

  /* Held low over the frame end: latches in cycle 2 of line 0 */
  r.goto_line(0);
  r.run(1);
  US_CHECK_EQ_U(r.read(0x14), 150u, "held low: nothing in cycle 1");
  r.run(1);
  US_CHECK_EQ_U(r.read(0x13), 0xd1u, "held low: X at the top of the frame");
  US_CHECK_EQ_U(r.read(0x14), 0u, "held low: line 0");
  US_CHECK(r.bus.irq_asserted(), "held low: interrupt");

  /* Falling edge around frame start: a latch in cycle 2 belongs to a line held low */
  for (const VideoModel model : { VideoModel::Pal6569, VideoModel::Ntsc6567R8 }) {
    const bool pal = model == VideoModel::Pal6569;
    VicRig t(model);
    t.goto_line(100);
    t.goto_line(0);
    t.run(1);
    t.vic.set_light_pen(false);
    US_CHECK_EQ_U(t.read(0x19) & 0x08, 0u, "edge in cycle 1 of line 0 waits");
    t.run(1);
    US_CHECK_EQ_U(t.read(0x13), pal ? 0xd1u : 0xd5u, "and latches as held low");
    VicRig u(model);
    u.goto_line(100);
    u.goto_line(0);
    u.run(2);
    u.vic.set_light_pen(false);
    US_CHECK_EQ_U(u.read(0x13), pal ? 0xd2u : 0xd6u, "edge in cycle 2 latches its own X");
  }

  /* 6569R1 and 6567R56A latch every edge, only a line held low interrupts */
  for (const VideoModel model : { VideoModel::Pal6569R1, VideoModel::Ntsc6567R56A }) {
    VicRig t(model);
    t.goto_line(100);
    t.vic.set_light_pen(false);
    US_CHECK_EQ_U(t.read(0x14), 100u, "old chip: edge latches");
    US_CHECK_EQ_U(t.read(0x19) & 0x08, 0u, "old chip: edge does not interrupt");
    t.goto_line(0);
    t.run(2);
    US_CHECK_EQ_U(t.read(0x14), 0u, "old chip: held low latches");
    US_CHECK_EQ_U(t.read(0x19) & 0x08, 0x08u, "old chip: held low interrupts");
  }

  /* Last line of the frame */
  {
    VicRig l;
    l.goto_line(311);
    l.run(20);
    l.vic.set_light_pen(false);
    US_CHECK_EQ_U(l.read(0x19) & 0x08, 0u, "last line latches nothing past cycle 1");
    l.vic.set_light_pen(true);
    l.goto_line(0);
    l.goto_line(311);
    l.vic.set_light_pen(false);
    US_CHECK_EQ_U(l.read(0x14), 311u & 0xff, "last line latches in cycle 1");
  }

  /* CIA1 port B bit 4 drives the input, as output only. Keys leave it alone and still scan */
  Machine m;
  m.run(5000);
  m.cia1().io_write(0x01, 0x00);
  US_CHECK_EQ_U(m.vic().peek(0x19) & 0x08, 0u, "port B as input: no edge");
  m.cia1().io_write(0x01, 0xff);
  m.cia1().io_write(0x02, 0xff);
  m.cia1().io_write(0x03, 0x00);
  m.cia1().set_key(3, 4, true);
  m.cia1().io_write(0x00, 0xf7);
  US_CHECK_EQ_U(m.cia1().io_read(0x01), 0xefu, "key on column 4 scans");
  US_CHECK_EQ_U(m.vic().peek(0x19) & 0x08, 0u, "and does not latch");
  m.cia1().io_write(0x03, 0xff);
  m.cia1().io_write(0x01, 0xef);
  US_CHECK_EQ_U(m.vic().peek(0x19) & 0x08, 0x08u, "bit 4 driven low latches");
  US_CHECK_EQ_U(m.vic().peek(0x14), m.vic().raster(), "the current line");
  US_CHECK_EQ_U(m.mmu().vic_bank(), 0u, "the VIC bank stays");
  return 0;
}

/* ---- sprites ------------------------------------------------------------ */

int test_sprite_dma(void)
{
  VicRig r;
  r.write(0x11, 0x0b);            /* display off ~ only sprites steal */
  r.write(0x00 + 1, 0x64);        /* sprite 0 Y = 100 */
  r.write(0x15, 0x01);            /* enable sprite 0 */

  r.goto_line(0);
  unsigned ba_low = 0;
  unsigned dma_lines = 0;
  uint16_t last_line = 0xffff;
  for (unsigned i = 0; i < vic_cycles_per_frame(VideoModel::Pal6569); i++) {
    r.run(1);
    if (!r.bus.ba()) ba_low++;
    /* count the lines the sprite is fetched on (DMA state at cycle 55). cycle_in_line() has moved on
       when run() returns, 56 is the state after cycle 55 where the DMA is decided */
    if (r.vic.cycle_in_line() == 56 && r.vic.sprite_dma(0) &&
        r.vic.raster() != last_line) {
      last_line = r.vic.raster();
      dma_lines++;
    }
  }

  US_CHECK_EQ_U(dma_lines, 21u, "a sprite is fetched for 21 lines");
  US_CHECK_EQ_U(ba_low, 21u * 5u, "and holds BA low for five cycles each");

  {
    /* a disabled sprite steals nothing */
    VicRig r2;
    r2.write(0x11, 0x0b);
    r2.write(0x01, 0x64);
    r2.write(0x15, 0x00);
    r2.goto_line(0);
    unsigned low = 0;
    for (unsigned i = 0; i < vic_cycles_per_frame(VideoModel::Pal6569); i++) {
      r2.run(1);
      if (!r2.bus.ba()) low++;
    }
    US_CHECK_EQ_U(low, 0u, "a disabled sprite steals nothing");
  }

  return 0;
}

/* Register write in a cycle of a line, cycle 1 is the first */
struct LineWrite { uint16_t line; unsigned cycle; uint8_t reg; data_t value; };

/* DMA of sprite 0 over one frame: lines it runs on and BA low cycles, display off */
struct DmaCount { unsigned lines, ba_low; };

DmaCount count_dma(VideoModel model, data_t enable, data_t expand, const std::vector<LineWrite> & writes)
{
  VicRig r(model);
  r.write(0x11, 0x0b);
  r.write(0x01, 100);
  r.write(0x15, enable);
  r.write(0x17, expand);
  r.goto_line(0);
  DmaCount count = { 0, 0 };
  size_t at = 0;
  const unsigned frame = vic_cycles_per_frame(model);
  const unsigned cpl = vic_timing(model).cycles_per_line;
  for (unsigned i = 0; i < frame; i++) {
    r.run(1);
    if (!r.bus.ba()) count.ba_low++;
    if (i % cpl == 57 && r.vic.sprite_dma(0)) count.lines++;
    while (at < writes.size() && writes[at].line * cpl + writes[at].cycle - 1 == i) {
      r.write(writes[at].reg, writes[at].value);
      at++;
    }
  }
  return count;
}

int test_sprite_logic(void)
{
  const VideoModel pal = VideoModel::Pal6569;

  /* BA of one sprite per model, cycles in line order, sprites past the line end run on into cycle 1 */
  struct Window { VideoModel model; uint8_t sprite; unsigned first, last; };
  const Window windows[] = {
    { pal, 0, 55, 59 },                      { pal, 3, 61, 2 },                      { pal, 7, 6, 10 },
    { VideoModel::Ntsc6567R8, 0, 56, 60 },   { VideoModel::Ntsc6567R8, 3, 62, 1 },   { VideoModel::Ntsc6567R8, 7, 5, 9 },
    { VideoModel::Ntsc6567R56A, 0, 56, 60 }, { VideoModel::Ntsc6567R56A, 3, 62, 2 }, { VideoModel::Ntsc6567R56A, 7, 6, 10 },
    { VideoModel::PalN6572, 0, 56, 60 },     { VideoModel::PalN6572, 3, 62, 1 },     { VideoModel::PalN6572, 7, 5, 9 },
  };
  for (const Window & w : windows) {
    VicRig r(w.model);
    r.write(0x11, 0x0b);
    r.write(static_cast<uint8_t>(1 + 2 * w.sprite), 100);
    r.write(0x15, static_cast<data_t>(1u << w.sprite));
    r.goto_line(103);
    const unsigned cpl = r.vic.timing().cycles_per_line;
    bool right = true;
    for (unsigned c = 1; c <= cpl; c++) {
      r.run(1);
      const bool want = (w.first <= w.last) ? (c >= w.first && c <= w.last) : (c >= w.first || c <= w.last);
      if (r.bus.ba() == want) right = false;
    }
    US_CHECK(right, "%s: sprite %u holds BA in cycles %u-%u", r.vic.timing().name, w.sprite, w.first, w.last);
  }

  /* Late enable: two checks, the second one gives BA one cycle less on the first line */
  struct Late { VideoModel model; unsigned cycle, lines, ba_low; };
  const Late late[] = {
    { pal, 54, 21, 105 },                    { pal, 55, 21, 104 },                    { pal, 56, 0, 0 },
    { VideoModel::Ntsc6567R8, 55, 21, 105 }, { VideoModel::Ntsc6567R8, 56, 21, 104 }, { VideoModel::Ntsc6567R8, 57, 0, 0 },
  };
  for (const Late & l : late) {
    const DmaCount n = count_dma(l.model, 0, 0, { { 100, l.cycle, 0x15, 1 } });
    US_CHECK(n.lines == l.lines && n.ba_low == l.ba_low, "%s: enable in cycle %u: %u lines, BA low %u, want %u and %u",
             vic_timing(l.model).name, l.cycle, n.lines, n.ba_low, l.lines, l.ba_low);
  }
  US_CHECK_EQ_U(count_dma(pal, 1, 0, { { 100, 54, 0x01, 90 } }).lines, 0u, "Y moved away before both checks");
  US_CHECK_EQ_U(count_dma(pal, 1, 0, { { 100, 55, 0x01, 90 } }).lines, 21u, "Y moved away after the first check");
  US_CHECK_EQ_U(count_dma(pal, 1, 0, { { 105, 20, 0x15, 0 } }).lines, 21u, "disable does not stop DMA");

  /* Expansion */
  US_CHECK_EQ_U(count_dma(pal, 1, 1, {}).lines, 42u, "expanded sprite");
  US_CHECK_EQ_U(count_dma(pal, 1, 0, { { 100, 55, 0x17, 1 }, { 101, 20, 0x17, 0 } }).lines, 22u,
                "expanded in cycle 56 of the first line only: one line more");
  US_CHECK_EQ_U(count_dma(pal, 1, 0, { { 100, 56, 0x17, 1 }, { 101, 20, 0x17, 0 } }).lines, 21u,
                "expanded one cycle later: flip-flop stays");
  std::vector<LineWrite> stretch;
  for (uint16_t l = 101; l <= 110; l++) {
    stretch.push_back({ l, 20, 0x17, 0 });
    stretch.push_back({ l, 24, 0x17, 1 });
  }
  US_CHECK_EQ_U(count_dma(pal, 1, 1, stretch).lines, 52u, "stretch: ten lines repeat the first row");

  /* Crunch: MCBASE 0 and MC 3 give 1, the counter misses 63 once and wraps */
  US_CHECK_EQ_U(count_dma(pal, 1, 1, { { 101, 14, 0x17, 0 } }).lines, 21u, "expansion cleared in cycle 14: plain sprite");
  US_CHECK_EQ_U(count_dma(pal, 1, 1, { { 101, 15, 0x17, 0 } }).lines, 43u, "cleared in cycle 15: crunch");
  US_CHECK_EQ_U(count_dma(pal, 1, 1, { { 101, 16, 0x17, 0 } }).lines, 22u, "cleared in cycle 16: row 0 repeats once");
  US_CHECK_EQ_U(count_dma(VideoModel::Ntsc6567R8, 1, 1, { { 101, 15, 0x17, 0 } }).lines, 43u, "NTSC crunches in cycle 15 too");

  /* DMA ends in cycle 16 of line 121 and starts again in cycle 55 of that line */
  US_CHECK_EQ_U(count_dma(pal, 1, 0, { { 110, 20, 0x01, 121 } }).lines, 42u, "restart on the line DMA ends");
  US_CHECK_EQ_U(count_dma(pal, 1, 0, { { 110, 20, 0x01, 120 } }).lines, 21u, "a match while DMA runs does nothing");
  return 0;
}

/* ---- what the CPU actually loses ---------------------------------------- */

int test_cpu_cycles_per_frame(void)
{
  /* A frame is always the same number of cycles, what changes is how many the CPU gets,
     every SID write timestamp in the frame depends on that number */
  struct Case { const char * what; data_t d011; data_t sprites; };
  const Case cases[] = {
    { "screen off",          0x0b, 0x00 },
    { "screen on",           0x1b, 0x00 },
    { "screen on, 8 sprites", 0x1b, 0xff },
  };

  for (const Case & c : cases) {
    TestC64 c64;
    if (!c64.boot()) {
      ++us_test_failures; ++us_test_checks;
      printf("  FAIL %s: machine did not boot\n", c.what);
      continue;
    }
    /* park the CPU in a tight loop ~ it only ever does read cycles */
    c64.machine.ram().dma_write(0x0340, 0x4c);
    c64.machine.ram().dma_write(0x0341, 0x40);
    c64.machine.ram().dma_write(0x0342, 0x03);
    c64.sync_to_instruction();
    c64.machine.cpu().pc(0x0340);
    c64.machine.mmu().write(0xd011, c.d011);
    c64.machine.mmu().write(0xd015, c.sprites);
    for (uint8_t n = 0; n < 8; n++) {
      c64.machine.mmu().write(static_cast<addr_t>(0xd001 + 2 * n), 0x64);
    }

    /* count the cycles in which the CPU was allowed to run */
    while (!(c64.machine.vic().raster() == 0 &&
             c64.machine.vic().cycle_in_line() == 1)) c64.machine.tick();

    unsigned cpu_cycles = 0;
    const unsigned frame = vic_cycles_per_frame(VideoModel::Pal6569);
    for (unsigned i = 0; i < frame; i++) {
      const addr_t before = c64.machine.cpu().pc();
      const unsigned insn = c64.machine.cpu().insn_cycle();
      c64.machine.tick();
      if (c64.machine.cpu().pc() != before ||
          c64.machine.cpu().insn_cycle() != insn) cpu_cycles++;
    }

    ++us_test_checks;
    printf("  %-21s cpu ran %u of %u cycles (%u stolen)\n",
           c.what, cpu_cycles, frame, frame - cpu_cycles);
  }

  return 0;
}

/* ---- the Acid800 timing tests ------------------------------------------- */

int run_timing_test(const char * label, const char * path, VideoModel model)
{
  TestC64 c64(model);
  if (!c64.boot()) {
    ++us_test_failures; ++us_test_checks;
    printf("  FAIL %s: the machine did not boot\n", label);
    return 1;
  }

  uint64_t cycles = 0;
  addr_t stopped = 0;
  const TestC64::RunResult r =
    c64.run_prg(path, 60ull * 1000ull * 1000ull, cycles, stopped);

  ++us_test_checks;
  if (r == TestC64::RunResult::Passed) {
    printf("  %-16s passed (%llu cycles)\n", label,
           static_cast<unsigned long long>(cycles));
    return 0;
  }
  ++us_test_failures;
  printf("  FAIL %-11s %s at $%04x after %llu cycles\n",
         label, result_name(r), stopped,
         static_cast<unsigned long long>(cycles));
  return 1;
}

int test_acid800_timing(void)
{
  run_timing_test("cpu_timing", US_ASSET_DIR "/tests/Acid800/cpu_timing.prg",
                  VideoModel::Pal6569);
  run_timing_test("cpu_timing_ntsc",
                  US_ASSET_DIR "/tests/Acid800/cpu_timing_ntsc.prg",
                  VideoModel::Ntsc6567R8);
  return 0;
}

/* ---- the KERNAL against the real chip ----------------------------------- */

int test_kernal_boot_with_vic(void)
{
  /* the KERNAL boot check with the raster stub gone */
  TestC64 c64;
  const bool booted = c64.boot();
  US_CHECK(booted, "the KERNAL boots against the real VIC");
  if (booted) {
    printf("  kernal booted to READY, raster line %u, frame %llu\n",
           c64.machine.vic().raster(),
           static_cast<unsigned long long>(c64.machine.vic().frames()));
  }
  return 0;
}


/* ---- raster compare writes ---------------------------------------------- */

int test_raster_compare_write(void)
{
  {
    VicRig r;
    r.write(0x1a, 0x01);
    r.write(0x12, 0x20);
    r.goto_line(0x64);
    r.run(10);
    r.write(0x19, 0x0f);
    r.write(0x12, 0x64);
    US_CHECK(r.bus.irq_asserted(), "compare written to the current line fires at once");
    r.write(0x19, 0x01);
    r.write(0x12, 0x64);
    US_CHECK(r.bus.irq_asserted() == false, "same value again is no edge");
    r.run(40);
    US_CHECK(r.bus.irq_asserted() == false, "no second interrupt in the line");
    r.write(0x12, 0x20);
    US_CHECK(r.bus.irq_asserted() == false, "another line does not fire");
  }

  {
    /* bit 8 of the compare through $d011 */
    VicRig r;
    r.write(0x12, 0x04);
    r.goto_line(0x104);
    r.run(10);
    r.write(0x19, 0x0f);
    r.write(0x11, 0x9b);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x01u, "$d011 bit 7 completes the match");
    r.write(0x19, 0x01);
    r.write(0x11, 0x9b);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x00u, "unchanged $d011 is no edge");
  }

  {
    /* a write around the line start fires once */
    VicRig r;
    r.write(0x12, 0x20);
    r.goto_line(0x64);
    r.write(0x19, 0x0f);
    r.write(0x12, 0x64);          /* still reads as line $63 */
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x00u, "not ahead of the line");
    r.run(1);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x01u, "cycle 1 fires");
    r.write(0x19, 0x01);
    r.run(30);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x00u, "once only");
  }

  {
    /* line 0 before its compare in cycle 2 */
    VicRig r;
    r.write(0x12, 0x20);
    r.goto_line(0);
    r.run(1);
    r.write(0x19, 0x0f);
    r.write(0x12, 0x00);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x00u, "counter still shows the last line");
    r.run(1);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x01u, "cycle 2 fires for line 0");
    r.write(0x19, 0x01);
    r.write(0x12, 0x00);
    r.run(30);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x00u, "line 0 once only");
  }

  {
    /* Compare moved along with the counter in every line: one match without an edge */
    VicRig r;
    r.write(0x12, 0x64);
    r.goto_line(0x65);            /* a write at this point belongs to the last cycle of line $64 */
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x01u, "first line fires");
    r.write(0x19, 0x01);
    for (uint16_t line = 0x65; line < 0x70; line++) {
      r.goto_line(line);
      r.write(0x12, static_cast<data_t>(line));
      r.run(20);
      US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x00u, "held match does not fire");
    }
    r.goto_line(0x70);
    r.run(1);
    r.write(0x12, 0x70);          /* one cycle late: the match was gone in cycle 1 */
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x01u, "a gap of one cycle fires");
  }

  {
    /* Written in the last cycle of its own line, counter is past it at compare time */
    VicRig r;
    r.write(0x12, 0x20);
    r.goto_line(0x65);
    r.write(0x19, 0x0f);
    r.write(0x12, 0x64);
    r.run(20);
    US_CHECK_EQ_U(r.read(0x19) & 0x01, 0x00u, "too late for its line");
  }

  return 0;
}

/* ---- byte on the VIC bus ------------------------------------------------ */

/* Tick VIC alone until the CPU phase of (line, cycle) */
void goto_cycle(Machine & m, uint16_t line, uint16_t cycle)
{
  for (unsigned i = 0; i < 400000; i++) {
    if (m.vic().raster() == line && m.vic().cycle_in_line() == cycle) break;
    m.vic().tick();
  }
  m.vic().tick();
}

/* Screen $0400 with code n in cell n, glyph and bitmap bytes by address, refresh page by its low byte */
void setup_bus(Machine & m)
{
  for (unsigned a = 0; a < 0x4000; a++) m.ram().dma_write(static_cast<addr_t>(a), static_cast<data_t>(a * 7 + (a >> 8) * 3));
  for (unsigned i = 0; i < 1000; i++) m.ram().dma_write(static_cast<addr_t>(0x0400 + i), static_cast<data_t>(i));
  for (unsigned n = 0; n < 8; n++) m.ram().dma_write(static_cast<addr_t>(0x07f8 + n), static_cast<data_t>(0x10 + n));
  m.vic().io_write(0x11, 0x1b);
  m.vic().io_write(0x18, 0x18);
}

int test_bus_byte(void)
{
  /* All accesses of a line above the window, ECM moves idle graphics to $39ff only */
  for (const VideoModel model : { VideoModel::Pal6569, VideoModel::Ntsc6567R8 }) {
    Machine m;
    m.set_video_model(model);
    setup_bus(m);
    m.vic().io_write(0x11, 0x5b);
    const uint16_t line = 20, last = m.vic().timing().cycles_per_line;
    const uint16_t sprite0 = (model == VideoModel::Pal6569) ? 58 : 59;
    unsigned wrong = 0;
    for (uint16_t c = 1; c <= last; c++) {
      addr_t want = 0x3fff;
      if (c >= 16 && c <= 55) want = 0x39ff;
      if (c >= 11 && c <= 15) want = static_cast<addr_t>(0x3f00 + 0xff - 5 * line - (c - 11));
      for (uint16_t n = 0; n < 8; n++) {
        uint16_t at = static_cast<uint16_t>(sprite0 + 2 * n);
        if (at > last) at = static_cast<uint16_t>(at - last);
        if (c == at) want = static_cast<addr_t>(0x07f8 + n);
      }
      goto_cycle(m, line, c);
      if (m.vic().bus_byte(m.mmu()) != m.ram().dma_read(want)) wrong++;
    }
    US_CHECK(wrong == 0, "%s: %u cycles with a wrong byte", m.vic().timing().name, wrong);
  }

  const auto at = [](Machine & m, uint16_t line, uint16_t col) {
    goto_cycle(m, line, static_cast<uint16_t>(16 + col));
    return m.vic().bus_byte(m.mmu());
  };
  const auto glyph = [](Machine & m, unsigned code, unsigned row) {
    return m.ram().dma_read(static_cast<addr_t>(0x2000 + (code & 0xff) * 8 + row));
  };

  {
    /* Text: the matrix line stays as its bad line read it */
    Machine m;
    setup_bus(m);
    goto_cycle(m, 200, 1);
    US_CHECK_EQ_U(at(m, 51, 5), glyph(m, 5, 0), "text, first line");
    goto_cycle(m, 51, 56);
    m.ram().dma_write(0x0400 + 5, 0x80);
    US_CHECK_EQ_U(at(m, 52, 5), glyph(m, 5, 1), "screen write shows from the following bad line on");
    US_CHECK_EQ_U(at(m, 58, 39), glyph(m, 39, 7), "last column and line of a row");
    US_CHECK_EQ_U(at(m, 59, 0), glyph(m, 40, 0), "second row");
    goto_cycle(m, 200, 1);
    US_CHECK_EQ_U(at(m, 52, 5), glyph(m, 0x80, 1), "new code a frame later");
    m.vic().io_write(0x18, 0x1a);
    US_CHECK_EQ_U(at(m, 53, 0), m.ram().dma_read(0x2800 + 2), "character base works at once");
    m.vic().io_write(0x18, 0x18);
    m.vic().io_write(0x11, 0x3b);
    US_CHECK_EQ_U(at(m, 62, 3), m.ram().dma_read(0x2000 + 43 * 8 + 3), "bitmap");
    m.vic().io_write(0x11, 0x1b);
    US_CHECK_EQ_U(at(m, 251, 3), m.ram().dma_read(0x3fff), "idle below the window");
  }

  {
    /* DMA delay in line $30 moves the columns, no bad line at all leaves display idle */
    Machine m;
    setup_bus(m);
    goto_cycle(m, 200, 1);
    goto_cycle(m, 48, 19);
    m.vic().io_write(0x11, 0x18);
    goto_cycle(m, 48, 20);
    m.vic().io_write(0x11, 0x1b);
    US_CHECK_EQ_U(at(m, 51, 0), glyph(m, 35, 0), "DMA delay: row starts at cell 35");
    goto_cycle(m, 200, 1);
    m.vic().io_write(0x11, 0x0b);
    US_CHECK_EQ_U(at(m, 60, 7), m.ram().dma_read(0x3fff), "display off reads idle");
  }

  {
    /* Row state does not depend on how often it is read, nor on line capture */
    Machine a, b;
    for (Machine * m : { &a, &b }) {
      setup_bus(*m);
      /* sei / loop: inc $d011 / lda #$1b / sta $d011 / inc $0400 / jmp loop */
      const data_t code[] = { 0x78, 0xee, 0x11, 0xd0, 0xa9, 0x1b, 0x8d, 0x11, 0xd0, 0xee, 0x00, 0x04, 0x4c, 0x41, 0x03 };
      for (size_t i = 0; i < sizeof(code); i++) m->ram().dma_write(static_cast<addr_t>(0x0340 + i), code[i]);
      while (!m->cpu().instruction_done()) m->tick();
      m->mmu().write(0x0000, 0x2f);
      m->mmu().write(0x0001, 0x37);
      m->cpu().pc(0x0340);
    }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    b.vic().set_line_capture(true, &b.mmu(), &b.ram());
#endif
    unsigned wrong = 0;
    for (unsigned i = 0; i < 200000; i++) {
      a.tick();
      b.tick();
      const data_t every = a.vic().bus_byte(a.mmu());
      if (i % 101 == 0 && b.vic().bus_byte(b.mmu()) != every) wrong++;
    }
    US_CHECK_EQ_U(wrong, 0u, "seldom read equals read in every cycle");
  }

  return 0;
}

/* ---- fetch addresses per chip ------------------------------------------- */

int test_chip_fetches(void)
{
  Machine m;
  setup_bus(m);
  const Mmu & mmu = m.mmu();
  const auto ram = [&](addr_t a) { return m.ram().dma_read(a); };
  const auto idle = [&](VideoModel model, data_t d011, data_t late, bool bad) {
    return vic_fetch_idle_graphics(mmu, vic_timing(model), d011, late, bad);
  };
  const VideoModel nmos = VideoModel::Pal6569, hmos = VideoModel::Pal8565, r5 = VideoModel::Pal6569R5;
  US_CHECK_EQ_U(idle(nmos, 0x1b, 0x1b, true), ram(0x38ff), "6569: idle byte as a bad line rises");
  US_CHECK_EQ_U(idle(hmos, 0x1b, 0x1b, true), ram(0x3807), "8565: idle byte as a bad line rises");
  US_CHECK_EQ_U(idle(nmos, 0x5b, 0x1b, false), ram(0x39ff), "6569: idle byte, ECM at once");
  US_CHECK_EQ_U(idle(hmos, 0x5b, 0x1b, false), ram(0x3fff), "8565: idle byte, ECM one cycle late");

  /* Bitmap at $2000, cell $155, row 2 */
  const auto display = [&](VideoModel model, data_t d011, data_t late) {
    return vic_fetch_graphics(mmu, vic_timing(model), d011, late, 0x18, 0x21, 0x155, 2);
  };
  const data_t bitmap = ram(0x2000 + 0x155 * 8 + 2), held = ram((0x2000 + 0x155 * 8 + 2) & 0x39ff);
  const data_t glyph = ram(0x2000 + 0x21 * 8 + 2);
  US_CHECK(bitmap != held && bitmap != glyph, "test bytes differ");
  US_CHECK_EQ_U(display(nmos, 0x3b, 0x7b), bitmap, "6569: ECM clears at once");
  US_CHECK_EQ_U(display(r5, 0x3b, 0x7b), held, "6569R5: ECM clears one cycle late in a bitmap");
  US_CHECK_EQ_U(display(hmos, 0x3b, 0x7b), held, "8565: ECM clears one cycle late");
  US_CHECK_EQ_U(display(nmos, 0x3b, 0x1b), bitmap, "6569: BMM sets at once");
  US_CHECK_EQ_U(display(hmos, 0x3b, 0x1b), glyph, "8565: BMM sets one cycle late");
  return 0;
}

/* ---- register read back ------------------------------------------------- */

int test_register_reads(void)
{
  VicRig r;
  const uint8_t ro[] = { 0x13, 0x14, 0x1e, 0x1f };
  for (uint8_t reg : ro) {
    r.write(reg, 0xff);
    US_CHECK_EQ_U(r.read(reg), 0x00u, "read only register ignores writes");
  }

  r.write(0x16, 0x00);
  US_CHECK_EQ_U(r.read(0x16), 0xc0u, "$d016 bits 6 and 7 read 1");
  r.write(0x18, 0x14);
  US_CHECK_EQ_U(r.read(0x18), 0x15u, "$d018 bit 0 reads 1");
  for (uint8_t reg = 0x20; reg <= 0x2e; reg++) {
    r.write(reg, 0x05);
    US_CHECK_EQ_U(r.read(reg), 0xf5u, "color upper nybble reads 1");
    US_CHECK_EQ_U(r.vic.peek(reg), 0xf5u, "peek matches the read");
  }
  r.write(0x15, 0x00);
  US_CHECK_EQ_U(r.read(0x15), 0x00u, "other registers read as written");

  return 0;
}

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
/* ---- picture: sprite priority and invalid modes ------------------------- */

/* Text screen of glyph 1 (left half set) with color 5, two solid sprites at the top left of the window */
void setup_picture(Machine & m)
{
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 1);
  for (addr_t a = 0x2000; a < 0x4000; a++) m.ram().dma_write(a, 0);
  for (addr_t a = 0x2008; a < 0x2010; a++) m.ram().dma_write(a, 0xf0);
  for (addr_t a = 0x3000; a < 0x3080; a++) m.ram().dma_write(a, 0xff);
  for (int i = 0; i < 1000; i++) m.ram().write_color(static_cast<addr_t>(i), 5);
  m.ram().dma_write(0x07f8, 0xc0);
  m.ram().dma_write(0x07f9, 0xc1);
  m.vic().io_write(0x11, 0x1b);
  m.vic().io_write(0x16, 0xc8);
  m.vic().io_write(0x18, 0x18);
  m.vic().io_write(0x21, 6);
  m.vic().io_write(0x00, 24);
  m.vic().io_write(0x01, 50);
  m.vic().io_write(0x02, 24);
  m.vic().io_write(0x03, 50);
  m.vic().io_write(0x27, 7);
  m.vic().io_write(0x28, 8);
  m.vic().io_write(0x15, 0x03);
}

/* Pixel of the display window */
uint8_t pic(const std::vector<uint8_t> & f, int x, int y)
{
  return f[static_cast<size_t>(y + kVicBorderY) * kVicFrameW + static_cast<size_t>(x + kVicBorderX)];
}

/* Snapshot renderer first, then three frames of line capture */
std::vector<uint8_t> picture(Machine & m, bool capture)
{
  vic_line_capture(m, false);
  if (capture) {
    vic_line_capture(m, true);
    for (int f = 0; f < 3; f++) {
      const uint64_t target = m.vic().frames() + 1;
      while (m.vic().frames() < target) m.vic().tick();
    }
  }
  return vic_render(m);
}

int test_sprite_priority(void)
{
  for (int capture = 0; capture < 2; capture++) {
    Machine m;
    setup_picture(m);
    m.vic().io_write(0x1b, 0x01); /* sprite 0 behind, sprite 1 in front */
    std::vector<uint8_t> f = picture(m, capture != 0);
    US_CHECK_EQ_U(pic(f, 0, 0), 5u, "sprite 0 behind hides sprite 1, graphics show");
    US_CHECK_EQ_U(pic(f, 4, 0), 7u, "sprite 0 over background");
    m.vic().io_write(0x1b, 0x02);
    f = picture(m, capture != 0);
    US_CHECK_EQ_U(pic(f, 0, 0), 7u, "sprite 0 in front decides alone");
    m.vic().io_write(0x15, 0x02);
    f = picture(m, capture != 0);
    US_CHECK_EQ_U(pic(f, 0, 0), 5u, "sprite 1 alone behind foreground");
    US_CHECK_EQ_U(pic(f, 4, 0), 8u, "sprite 1 alone over background");
  }

  return 0;
}

int test_invalid_modes(void)
{
  Machine m;
  setup_picture(m);
  m.vic().io_write(0x15, 0x01);

  /* ECM + MCM text: hires cell, bit 1 is foreground */
  m.vic().io_write(0x11, 0x5b);
  m.vic().io_write(0x16, 0xd8);
  m.vic().io_write(0x1b, 0x01);
  std::vector<uint8_t> f = picture(m, false);
  US_CHECK_EQ_U(pic(f, 0, 0), 0u, "foreground hides the sprite in black");
  US_CHECK_EQ_U(pic(f, 4, 0), 7u, "sprite over background");
  US_CHECK_EQ_U(pic(f, 100, 100), 0u, "graphics are black");
  picture(m, true);
  m.vic().io_read(0x1f);
  picture(m, false);

  /* collisions, one mode at a time: sprite pixels over graphics columns 0-23 */
  struct Case { const char * what; data_t d011, d016, color, bits; bool hit; };
  const Case cases[] = {
    { "ECM MCM text hires bit",    0x5b, 0xd8, 5,  0xf0, true },
    { "ECM MCM text hires empty",  0x5b, 0xd8, 5,  0x00, false },
    { "ECM MCM text pair 01",      0x5b, 0xd8, 13, 0x55, false },
    { "ECM MCM text pair 10",      0x5b, 0xd8, 13, 0xaa, true },
    { "ECM BMM bit",               0x7b, 0xc8, 5,  0x80, true },
    { "ECM BMM MCM pair 01",       0x7b, 0xd8, 5,  0x55, false },
    { "ECM BMM MCM pair 11",       0x7b, 0xd8, 5,  0xff, true },
  };
  for (const Case & c : cases) {
    Machine n;
    setup_picture(n);
    n.vic().io_write(0x15, 0x01);
    const bool bitmap = (c.d011 & 0x20) != 0;
    const addr_t from = bitmap ? 0x2000 : 0x2008;
    const addr_t to = bitmap ? 0x3000 : 0x2010;
    for (addr_t a = from; a < to; a++) n.ram().dma_write(a, c.bits);
    for (int i = 0; i < 1000; i++) n.ram().write_color(static_cast<addr_t>(i), c.color);
    n.vic().io_write(0x11, c.d011);
    n.vic().io_write(0x16, c.d016);
    f = picture(n, true);
    US_CHECK(((n.vic().io_read(0x1f) & 1) != 0) == c.hit, "%s: sprite data collision", c.what);
    US_CHECK(pic(f, 100, 100) == 0, "%s: black", c.what);
  }

  /* ECM bitmap: address bits 9 and 10 stay low, cell 64 reads the data of cell 0 */
  for (int capture = 0; capture < 2; capture++) {
    Machine n;
    setup_picture(n);
    n.vic().io_write(0x15, 0x01);
    for (addr_t a = 0x2000; a < 0x2008; a++) n.ram().dma_write(a, 0xff);
    for (addr_t a = 0x2008; a < 0x2010; a++) n.ram().dma_write(a, 0x00);
    n.vic().io_write(0x11, 0x7b);
    n.vic().io_write(0x1b, 0x01);
    n.vic().io_write(0x00, 24 + 24 * 8); /* cell 64: row 1, column 24 */
    n.vic().io_write(0x01, 58);
    f = picture(n, capture != 0);
    US_CHECK_EQ_U(pic(f, 24 * 8, 8), 0u, "ECM bitmap foreground from the wrapped address");
  }

  return 0;
}
#endif

/* ---- skipping equals stepping ------------------------------------------- */

/**
 * @brief Scheduled and stepped VIC give equal results
 *
 * A raster line is 63 cycles and about 4 of them do anything: BA dropping for a bad line,
 * BA coming back, the raster compare and the line boundary ~ the chip is left alone in between.
 * Two machines run side by side, one scheduled and one walking every cycle, and everything
 * visible to the rest of the machine is compared each cycle: raster line, place in the line,
 * BA line and interrupt line
 */
int lockstep(const char * what, void (*setup)(Machine &), unsigned max_percent)
{
  TestC64 scheduled;
  TestC64 stepped;
  stepped.machine.bus().attach_fast(nullptr, nullptr, nullptr, nullptr);

  NullSidBackend sink_a, sink_b;
  scheduled.machine.set_sid_backend(sink_a);
  stepped.machine.set_sid_backend(sink_b);

  if (setup != nullptr) { setup(scheduled.machine); setup(stepped.machine); }

  constexpr uint64_t kCycles = 2ull * 1000ull * 1000ull; /* two seconds */
  uint64_t diverged_at = 0;
  /* Which sprites were seen fetching ~ sampled, a sprite DMA lasts 21 lines and this is the inner
     loop of a two million cycle comparison */
  unsigned dma_seen = 0;

  for (uint64_t i = 0; i < kCycles && diverged_at == 0; i++) {
    scheduled.machine.tick();
    stepped.machine.tick();

    if (scheduled.machine.vic().raster() != stepped.machine.vic().raster() ||
        scheduled.machine.vic().cycle_in_line() !=
          stepped.machine.vic().cycle_in_line() ||
        scheduled.machine.bus().ba() != stepped.machine.bus().ba() ||
        scheduled.machine.bus().irq_asserted() !=
          stepped.machine.bus().irq_asserted()) {
      diverged_at = i + 1;
    }
    if ((i & 0x3f) == 0) {
      for (uint8_t n = 0; n < 8; n++) {
        if (scheduled.machine.vic().sprite_dma(n)) dma_seen |= (1u << n);
      }
    }
  }

  US_CHECK(diverged_at == 0, "%s: the two machines never differ (cycle %llu)",
           what, static_cast<unsigned long long>(diverged_at));
  US_CHECK_EQ_U(scheduled.machine.vic().frames(),
                stepped.machine.vic().frames(), "and agree on the frame count");

  /* Every sprite that was switched on has to have been seen fetching, else this retests the case with no sprites */
  const unsigned enabled = scheduled.machine.vic().peek(0x15);
  US_CHECK_EQ_U(dma_seen, enabled,
                "every enabled sprite was seen fetching");

  const cycle_t walked = scheduled.machine.vic().real_ticks();
  const cycle_t stepped_walked = stepped.machine.vic().real_ticks();
  const double percent = 100.0 * static_cast<double>(walked) /
                                 static_cast<double>(stepped_walked);
  printf("  %-22s vic walked %8llu of %llu cycles (%.1f%%)\n", what,
         static_cast<unsigned long long>(walked),
         static_cast<unsigned long long>(stepped_walked), percent);
  US_CHECK(percent < static_cast<double>(max_percent),
           "%s: and the scheduled one walked far fewer of them (%.1f%%, "
           "allowed %u%%)", what, percent, max_percent);

  return 0;
}

/**
 * @brief Switch on all eight sprites, spread down the screen
 *
 * Sprite 7 fetch window starts at cycle 69, past the end of a 63 cycle line,
 * and wraps into the following one ~ neighbouring windows overlap.
 * Y positions are 11 lines apart, every other sprite is vertically expanded
 * (DMA runs 42 lines, normally 21)
 */
void setup_sprites(Machine & m)
{
  m.vic().io_write(0xd011, 0x1b); /* screen on, DEN set */
  for (uint8_t n = 0; n < 8; n++) {
    m.vic().io_write(static_cast<addr_t>(0xd001 + 2 * n),
                     static_cast<data_t>(0x32 + 11 * n));
  }
  m.vic().io_write(0xd017, 0xaa); /* every other one vertically expanded */
  m.vic().io_write(0xd015, 0xff); /* and all of them enabled */
}

/** @brief One sprite, as in a PRG that is no demo */
void setup_one_sprite(Machine & m)
{
  m.vic().io_write(0xd011, 0x1b);
  m.vic().io_write(0xd001, 0x64);
  m.vic().io_write(0xd015, 0x01);
}

/** @brief Eight sprites and a CPU loop writing $d017 at moving cycles: stretch and crunch */
void setup_crunch(Machine & m)
{
  setup_sprites(m);
  /* sei / loop: lda #0 / sta $d017 / lda #$ff / sta $d017 / jmp loop */
  const data_t code[] = { 0x78, 0xa9, 0x00, 0x8d, 0x17, 0xd0, 0xa9, 0xff, 0x8d, 0x17, 0xd0, 0x4c, 0x41, 0x03 };
  for (size_t i = 0; i < sizeof(code); i++) m.ram().dma_write(static_cast<addr_t>(0x0340 + i), code[i]);
  m.cpu().pc(0x0340);
}

#if US_VIC_VSP
/* A bad line that rises in an idle graphics access disturbs RAM, only with the option on */
int test_vsp_bug(void)
{
  const auto triggers = [](bool on, uint16_t line, uint16_t cycle, data_t before, data_t after) {
    Machine m;
    setup_bus(m);
    goto_cycle(m, 200, 1);
    if (on) m.vic().set_vsp_bug(&m.ram(), 1);
    goto_cycle(m, line, static_cast<uint16_t>(cycle - 1));
    m.vic().io_write(0x11, before);
    goto_cycle(m, line, cycle);
    m.vic().io_write(0x11, after);
    return m.vic().vsp_bug().counts().triggers;
  };
  US_CHECK_EQ_U(triggers(true, 48, 20, 0x1b, 0x1b), 0u, "write that makes no bad line");
  US_CHECK_EQ_U(triggers(true, 48, 20, 0x1b, 0x18), 1u, "DMA delay in an idle line");
  US_CHECK_EQ_U(triggers(false, 48, 20, 0x1b, 0x18), 0u, "not without the option");
  US_CHECK_EQ_U(triggers(true, 48, 8, 0x1b, 0x18), 0u, "bad line before the graphics accesses");
  US_CHECK_EQ_U(triggers(true, 48, 58, 0x1b, 0x18), 0u, "bad line behind them");
  US_CHECK_EQ_U(triggers(true, 53, 20, 0x1b, 0x1d), 0u, "bad line in a displayed row");

  /* Damage: addresses ending in 7 or f, bits of the same page, one seed gives one result */
  const auto damage = [](uint32_t seed, unsigned & bytes) {
    Machine m;
    for (unsigned a = 0; a < 0x10000; a++) m.ram().dma_write(static_cast<addr_t>(a), static_cast<data_t>((a >> 8) & 0xf0));
    for (unsigned a = 7; a < 0x10000; a += 16) m.ram().dma_write(static_cast<addr_t>(a), static_cast<data_t>(((a >> 8) & 0xf0) | 5));
    std::vector<data_t> before(0x10000), after(0x10000);
    for (unsigned a = 0; a < 0x10000; a++) before[a] = m.ram().dma_read(static_cast<addr_t>(a));
    VicVspBug bug;
    bug.enable(&m.ram(), seed);
    for (int i = 0; i < 2000; i++) bug.trigger();
    bytes = bug.counts().bytes;
    unsigned changed = 0, elsewhere = 0, foreign = 0;
    for (unsigned a = 0; a < 0x10000; a++) {
      after[a] = m.ram().dma_read(static_cast<addr_t>(a));
      if (after[a] == before[a]) continue;
      changed++;
      if ((a & 7) != 7) elsewhere++;
      if (((after[a] ^ before[a]) & ~5u) != 0) foreign++;
    }
    US_CHECK(changed > 0, "seed %u changes RAM", seed);
    US_CHECK_EQ_U(elsewhere, 0u, "only addresses ending in 7 or f");
    US_CHECK_EQ_U(foreign, 0u, "bits come from the same page");
    US_CHECK_EQ_U(bug.counts().triggers, 2000u, "all triggers counted");
    US_CHECK(bug.counts().hits > 60 && bug.counts().hits < 200, "%u of 2000 hit", bug.counts().hits);
    return after;
  };
  unsigned bytes[3] = {};
  const std::vector<data_t> one = damage(1, bytes[0]), again = damage(1, bytes[1]), two = damage(2, bytes[2]);
  US_CHECK(one == again && bytes[0] == bytes[1], "a seed repeats its damage");
  US_CHECK(one != two, "another seed gives other damage");
  return 0;
}
#endif

int test_skipping_matches_stepping(void)
{
  /* No sprites: four cycles of a 63 cycle line do anything */
  lockstep("no sprites", nullptr, 5);

  /* One sprite is fetched on 21 of 312 lines, the cost should be close to nothing,
    this case matters: a single sprite made the VIC walk every cycle, up from 1.8% */
  lockstep("one sprite", setup_one_sprite, 10);

  /* Eight sprites, half expanded, overlapping and wrapping windows ~ the scheduler
     stops where the union of the windows changes and walks 5.2%. 10 is the tripwire:
     windows are 5 cycles wide and 2 apart, per sprite edges would stop every 2 cycles */
  lockstep("eight sprites", setup_sprites, 10);
  lockstep("sprite crunch", setup_crunch, 100);

  return 0;
}

} /* namespace */

int us_test_vic(void)
{
  US_NEEDS_STOCK_ROMS("vic/mos6569");
  US_TEST_BEGIN("vic/mos6569");

  test_frame_timing();
  test_raster_irq();
  test_raster_compare_write();
  test_bus_byte();
  test_chip_fetches();
  test_register_reads();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  test_sprite_priority();
  test_invalid_modes();
#endif
  test_badlines();
  test_light_pen();
  test_sprite_dma();
  test_sprite_logic();
  test_kernal_boot_with_vic();
  test_cpu_cycles_per_frame();
  test_acid800_timing();
#if US_VIC_VSP
  test_vsp_bug();
#endif
  test_skipping_matches_stepping();

  US_TEST_END("vic/mos6569");
}

US_TEST_MAIN(us_test_vic)

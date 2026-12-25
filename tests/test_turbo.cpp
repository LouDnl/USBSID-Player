/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_turbo.cpp
 * CPU turbo: speeds, registers, I/O pace, interrupts, bad lines, RAM expansion, SID timing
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

#include <memory>
#include <vector>

#include "machine.h"
#include "player.h"
#include "turbo_option.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

TurboConfig setting(TurboMode mode, unsigned mhz, bool badlines = true)
{
  TurboConfig c;
  c.mode = mode;
  c.mhz = static_cast<uint8_t>(mhz);
  c.badlines = badlines;
  return c;
}

struct Recorder final : public SidBackend
{
  explicit Recorder(Machine & machine) : m(machine) {}
  void write(addr_t reg, data_t value, uint16_t cycles) override
  {
    regs.push_back(reg);
    values.push_back(value);
    at.push_back(m.cycles());
    deltas.push_back(cycles);
    sum += waited + cycles;
    waited = 0;
    sums.push_back(sum);
  }
  data_t read(addr_t, uint16_t cycles) override { sum += cycles; return 0; }
  void wait(uint16_t cycles) override { waited += cycles; }
  void reset(void) override {}
  void flush(void) override {}
  void clear(void) { regs.clear(); values.clear(); at.clear(); deltas.clear(); sums.clear(); }

  Machine & m;
  std::vector<addr_t> regs;
  std::vector<data_t> values;
  std::vector<cycle_t> at;
  std::vector<uint16_t> deltas;
  std::vector<uint64_t> sums;
  uint64_t sum = 0, waited = 0;
};

/* C64 with interrupts masked and screen off, code goes to $c000 */
struct Rig {
  Machine m;
  Recorder sid{m};

  explicit Rig(const TurboConfig & config)
  {
    US_CHECK(m.set_turbo(config), "%u MHz is a speed", static_cast<unsigned>(config.mhz));
    m.turbo().hold(true);
    m.set_sid_backend(sid);
    m.power_on();
    m.run(100);
    m.mmu().write(0x0000, 0x2f);
    m.mmu().write(0x0001, 0x35);
    m.mmu().write(0xd011, 0x0b);
    load(0xcf00, { 0x78, 0x4c, 0x01, 0xcf }); /* idle, interrupts masked */
    while (!m.cpu().instruction_done()) m.tick();
    m.cpu().pc(0xcf00);
  }

  data_t peek(addr_t a) { return m.ram().dma_read(a); }
  void poke(addr_t a, data_t v) { m.ram().dma_write(a, v); }
  void load(addr_t a, const std::vector<data_t> & code) { m.ram().load(a, code.data(), code.size()); }

  /* Start code at the top of a line without a bad line */
  void start(const std::vector<data_t> & code)
  {
    load(0xc000, code);
    m.turbo().hold(true);
    while (m.vic().raster() != 0x10 || !m.cpu().instruction_done()) m.tick();
    m.cpu().pc(0xc000);
    sid.clear();
    m.turbo().hold(false);
  }
};

/* sta $d418, n nops, repeated, jmp to itself at the end */
std::vector<data_t> marks(std::initializer_list<unsigned> nops)
{
  std::vector<data_t> code;
  const auto mark = [&code]() { for (const data_t b : { 0x8d, 0x18, 0xd4 }) code.push_back(b); };
  mark();
  for (const unsigned n : nops) {
    code.insert(code.end(), n, 0xea);
    mark();
  }
  const addr_t at = static_cast<addr_t>(0xc000 + code.size());
  code.push_back(0x4c); code.push_back(static_cast<data_t>(at)); code.push_back(static_cast<data_t>(at >> 8));
  return code;
}

/* ---- speed -------------------------------------------------------------- */

int test_speeds(void)
{
  for (const unsigned mhz : kTurboSpeeds) {
    Rig r(setting(TurboMode::Manual, mhz));
    US_CHECK_EQ_U(r.m.turbo().mhz(), 1u, "held");
    r.start(marks({ 0, 1, 10, 100, 1000 }));
    US_CHECK_EQ_U(r.m.turbo().mhz(), mhz, "released");
    r.m.run(5000);
    US_CHECK_EQ_U(r.sid.at.size(), 6u, "all writes");
    if (r.sid.at.size() != 6) continue;
    unsigned i = 0;
    for (const unsigned nops : { 0u, 1u, 10u, 100u, 1000u }) {
      /* 2 clocks per nop, 3 for fetches of a store, then a cycle for its write */
      const unsigned clocks = 2 * nops + 3;
      US_CHECK_EQ_U(r.sid.at[i + 1] - r.sid.at[i], (clocks + mhz - 1) / mhz + 1, "cycles between two writes");
      i++;
    }
  }

  Machine m;
  US_CHECK(m.turbo().config().mode == TurboMode::Off && m.bus().turbo_slots() == 0, "off by default");
  for (const unsigned bad : { 0u, 5u, 7u, 63u, 65u, 255u }) {
    US_CHECK(!m.set_turbo(setting(TurboMode::Manual, bad)), "%u MHz is no speed", bad);
  }
  US_CHECK(m.turbo().config().mode == TurboMode::Off, "a wrong speed changes nothing");
  m.set_turbo(setting(TurboMode::Manual, 1));
  US_CHECK_EQ_U(m.bus().turbo_slots(), 0u, "1 MHz with bad lines is a plain CPU");
  m.set_turbo(setting(TurboMode::Manual, 64));
  US_CHECK_EQ_U(m.bus().turbo_slots(), 64u, "64 MHz");
  m.set_turbo(TurboConfig());
  US_CHECK_EQ_U(m.bus().turbo_slots(), 0u, "and off again");
  return 0;
}

int test_option(void)
{
  const struct { const char * text; TurboMode mode; unsigned mhz; } good[] = {
    { "1", TurboMode::Manual, 1 },         { "64", TurboMode::Manual, 64 },
    { "regs", TurboMode::Registers, 1 },   { "regs:20", TurboMode::Registers, 20 },
    { "bit", TurboMode::EnableBit, 64 },   { "bit:8", TurboMode::EnableBit, 8 },
  };
  for (const auto & g : good) {
    TurboConfig c;
    c.badlines = false;
    US_CHECK(turbo_parse(g.text, c) && c.mode == g.mode && c.mhz == g.mhz && !c.badlines, "%s is a mode", g.text);
  }
  for (const char * bad : { "", "0", "5", "65", "-1", " 8", "8x", "off", "regs:", "regs:5", "regs20", "bit:", "bits",
                            "bit:x", "320", "99999999999999999999" }) {
    TurboConfig c;
    US_CHECK(!turbo_parse(bad, c) && c.mode == TurboMode::Off && c.mhz == 1, "'%s' is no mode", bad);
  }
  return 0;
}

/* ---- I/O pace ----------------------------------------------------------- */

int test_io(void)
{
  Rig r(setting(TurboMode::Manual, 64));
  /* inc $d418 reads and writes twice: three cycles in a row, a fetch cycle between two of them */
  r.start({ 0xee, 0x18, 0xd4, 0xee, 0x18, 0xd4, 0x4c, 0x06, 0xc0 });
  r.m.run(50);
  US_CHECK_EQ_U(r.sid.at.size(), 4u, "two writes each");
  if (r.sid.at.size() == 4) {
    US_CHECK_EQ_U(r.sid.at[1] - r.sid.at[0], 1u, "one per cycle");
    US_CHECK_EQ_U(r.sid.at[2] - r.sid.at[1], 3u, "fetch, read, write");
  }

  /* 8 reads of $dc04, a timer counting cycles: 2 cycles each */
  r.m.mmu().write(0xdc04, 0xff); r.m.mmu().write(0xdc05, 0xff);
  std::vector<data_t> code = { 0xa9, 0x11, 0x8d, 0x0e, 0xdc };
  for (data_t i = 0; i < 8; i++) for (const data_t b : { 0xad, 0x04, 0xdc, 0x85, static_cast<int>(0x40 + i) }) code.push_back(static_cast<data_t>(b));
  const unsigned end = static_cast<unsigned>(0xc000 + code.size());
  for (const unsigned b : { 0x4cu, end & 0xffu, end >> 8u }) code.push_back(static_cast<data_t>(b));
  r.start(code);
  r.m.run(100);
  bool even = true;
  for (addr_t i = 0x43; i < 0x48; i++) even &= static_cast<data_t>(r.peek(static_cast<addr_t>(i - 1)) - r.peek(i)) == 2;
  US_CHECK(even, "timer reads are two cycles apart");

  /* RAM below the I/O block runs at full speed */
  const std::vector<data_t> under = {
    0xa9, 0x30, 0x85, 0x01,              /* all RAM */
    0xa2, 0x00, 0x8a, 0x9d, 0x00, 0xd4,  /* x to $d400,x */
    0xe8, 0xd0, 0xf9,
    0xa9, 0x35, 0x85, 0x01, 0x8d, 0x18, 0xd4, 0x4c, 0x14, 0xc0,
  };
  r.start(under);
  const cycle_t from = r.m.cycles();
  r.m.run(400);
  US_CHECK_EQ_U(r.sid.at.size(), 1u, "only the last store is a SID write");
  US_CHECK_EQ_U(r.peek(0xd4ff), 0xffu, "RAM is written");
  /* 256 * (2 + 5 + 2 + 3) - 1 clocks in the loop, 21 around it */
  if (r.sid.at.size() == 1) US_CHECK_EQ_U(r.sid.at[0] - from, 49u, "at 64 clocks per cycle");
  return 0;
}

/* ---- registers ---------------------------------------------------------- */

int test_registers(void)
{
  for (const TurboMode mode : { TurboMode::Off, TurboMode::Manual }) {
    Rig r(setting(mode, 4));
    Mmu & io = r.m.mmu();
    const uint8_t slots = r.m.bus().turbo_slots();
    io.write(0xd030, 0x01); io.write(0xd031, 0x0f); io.write(0xd07b, 0x00);
    US_CHECK(io.read(0xd030) == 0xff && io.read(0xd031) == 0xff, "no registers");
    US_CHECK_EQ_U(r.m.bus().turbo_slots(), slots, "and no way to change speed");
  }

  Rig r(setting(TurboMode::Registers, 1));
  Mmu & io = r.m.mmu();
  r.m.turbo().hold(false);
  US_CHECK_EQ_U(io.read(0xd031), 0x00u, "1 MHz, bad lines");
  US_CHECK_EQ_U(io.read(0xd030), 0xffu, "no enable bit");
  US_CHECK(io.read(0xd071) == 0xff && io.read(0xd07a) == 0xff && io.read(0xd07b) == 0xff, "not at a mirror, SuperCPU ones are write only");
  for (unsigned i = 0; i < 16; i++) {
    io.write(0xd031, static_cast<data_t>(0x70 | i));
    US_CHECK_EQ_U(io.read(0xd031), i, "index reads back");
    US_CHECK_EQ_U(r.m.turbo().mhz(), kTurboSpeeds[i], "speed of the index");
    US_CHECK(r.m.bus().turbo_badlines(), "with bad lines");
  }
  io.write(0xd031, 0x80);
  US_CHECK_EQ_U(io.read(0xd031), 0x80u, "bit 7 reads back");
  US_CHECK(!r.m.bus().turbo_badlines() && r.m.bus().turbo_slots() == 1, "1 MHz without bad lines");
  io.write(0xd07b, 0x00);
  US_CHECK_EQ_U(io.read(0xd031), 0x8au, "$d07b: 20 MHz");
  io.write(0xd07a, 0xff);
  US_CHECK_EQ_U(io.read(0xd031), 0x80u, "$d07a: 1 MHz");
  io.write(0xd030, 0x00);
  io.write(0xd031, 0x0f);
  US_CHECK_EQ_U(r.m.turbo().mhz(), 64u, "$d030 has no say");
  io.write(0x0001, 0x30);
  io.write(0xd031, 0x01);
  io.write(0x0001, 0x35);
  US_CHECK_EQ_U(io.read(0xd031), 0x0fu, "RAM below is no register");
  r.m.reset();
  US_CHECK_EQ_U(io.read(0xd031), 0x00u, "reset goes back to the setting");

  Rig e(setting(TurboMode::EnableBit, 8, false));
  Mmu & bit = e.m.mmu();
  e.m.turbo().hold(false);
  US_CHECK_EQ_U(bit.read(0xd030), 0xfeu, "off at start");
  US_CHECK_EQ_U(bit.read(0xd031), 0x85u, "setting shows");
  US_CHECK_EQ_U(e.m.bus().turbo_slots(), 0u, "1 MHz with bad lines");
  bit.write(0xd030, 0x01);
  US_CHECK_EQ_U(bit.read(0xd030), 0xffu, "on");
  US_CHECK(e.m.turbo().mhz() == 8 && !e.m.bus().turbo_badlines(), "speed of the setting");
  bit.write(0xd031, 0x0e);
  US_CHECK_EQ_U(e.m.turbo().mhz(), 48u, "$d031 changes it");
  bit.write(0xd030, 0xfe);
  US_CHECK_EQ_U(e.m.turbo().mhz(), 1u, "off");
  US_CHECK_EQ_U(bit.read(0xd031), 0x0eu, "speed stays");
  bit.write(0xd07b, 0x00);
  US_CHECK_EQ_U(e.m.turbo().mhz(), 20u, "$d07b switches on");
  return 0;
}

int test_switch(void)
{
  /* 100 nops at 1 MHz, at 64, at 1 again */
  std::vector<data_t> code = { 0xa9, 0x0f, 0xa2, 0x00 };
  const auto put = [&code](std::initializer_list<unsigned> b) { for (const unsigned v : b) code.push_back(static_cast<data_t>(v)); };
  const auto wait = [&]() { put({ 0x8d, 0x18, 0xd4 }); code.insert(code.end(), 100, 0xea); put({ 0x8d, 0x18, 0xd4 }); };
  wait();
  put({ 0x8d, 0x31, 0xd0 });
  wait();
  put({ 0x8e, 0x31, 0xd0 });
  wait();
  const unsigned at = static_cast<unsigned>(0xc000 + code.size());
  put({ 0x4c, at & 0xffu, at >> 8u });
  Rig r(setting(TurboMode::Registers, 1));
  r.start(code);
  r.m.run(1000);
  US_CHECK_EQ_U(r.sid.at.size(), 6u, "all writes");
  if (r.sid.at.size() != 6) return 0;
  US_CHECK_EQ_U(r.sid.at[1] - r.sid.at[0], 204u, "1 MHz");
  US_CHECK_EQ_U(r.sid.at[2] - r.sid.at[1], 6u, "store of the speed takes 4, following fetches are fast");
  US_CHECK_EQ_U(r.sid.at[3] - r.sid.at[2], 5u, "64 MHz");
  US_CHECK_EQ_U(r.sid.at[4] - r.sid.at[3], 6u, "back: a fetch cycle, the store, 4 at 1 MHz");
  US_CHECK_EQ_U(r.sid.at[5] - r.sid.at[4], 204u, "1 MHz");
  return 0;
}

/* ---- interrupts --------------------------------------------------------- */

/* Main loop counts at $40-$42, handler at $c100 counts at $50 and writes the SID */
struct IrqRig : Rig {
  IrqRig(const TurboConfig & config, bool nmi) : Rig(config)
  {
    const data_t cia = nmi ? 0xdd : 0xdc;
    load(0xc100, { 0x48, 0xe6, 0x50, 0xd0, 0x02, 0xe6, 0x51, 0xad, 0x0d, cia, 0x8d, 0x18, 0xd4, 0x68, 0x40 });
    for (const addr_t v : { 0xfffa, 0xfffe }) { poke(v, 0x00); poke(static_cast<addr_t>(v + 1), 0xc1); }
    for (addr_t a = 0x40; a < 0x54; a++) poke(a, 0);
    const addr_t base = static_cast<addr_t>(cia << 8);
    m.mmu().write(static_cast<addr_t>(base + 4), 0xe7); /* 1000 cycles */
    m.mmu().write(static_cast<addr_t>(base + 5), 0x03);
    m.mmu().write(static_cast<addr_t>(base + 13), 0x81);
    start({ 0x58, 0xa2, 0xfb, 0x9a,                    /* cli, stack */
            0xa9, 0x11, 0x8d, 0x0e, cia,               /* timer on */
            0xe6, 0x40, 0xd0, 0xfc, 0xe6, 0x41, 0xd0, 0xf8, 0xe6, 0x42, 0x4c, 0x09, 0xc0 });
  }
};

int test_interrupts(void)
{
  for (const bool nmi : { false, true }) {
    unsigned plain = 0;
    for (const unsigned mhz : { 1u, 2u, 3u, 8u, 20u, 64u }) {
      IrqRig r(setting(TurboMode::Manual, mhz), nmi);
      r.m.run(100500);
      US_CHECK_EQ_U(r.peek(0x50) | (r.peek(0x51) << 8), 100u, nmi ? "one NMI per underflow" : "one IRQ per underflow");
      US_CHECK_EQ_U(r.sid.at.size(), 100u, "handler ran to its end");
      /* Handler starts at once: at most an instruction, the sequence and its own code later */
      bool steady = true;
      for (size_t i = 1; i < r.sid.at.size(); i++) {
        const long d = static_cast<long>(r.sid.at[i] - r.sid.at[i - 1]) - 1000;
        steady &= d >= -8 && d <= 8;
        if (mhz == 64) steady &= d >= -1 && d <= 1;
      }
      US_CHECK(steady, "in time at %u MHz", mhz);
      const unsigned count = r.peek(0x40) | (r.peek(0x41) << 8) | (static_cast<unsigned>(r.peek(0x42)) << 16);
      if (mhz == 1) plain = count;
      US_CHECK(count > plain * mhz * 95 / 100 && count < plain * mhz * 107 / 100, "main loop at %u MHz: %u for %u", mhz, count, plain);
      US_CHECK_EQ_U(r.m.cpu().sp() >= 0xf4 ? 1 : 0, 1u, "stack is level");
    }
  }

  /* Raster interrupt acknowledged by its handler */
  Rig v(setting(TurboMode::Manual, 64));
  v.load(0xc100, { 0xe6, 0x50, 0x0e, 0x19, 0xd0, 0x40 });
  v.poke(0xfffe, 0x00); v.poke(0xffff, 0xc1); v.poke(0x50, 0);
  v.m.mmu().write(0xd012, 0x80);
  v.m.mmu().write(0xd019, 0x0f);
  v.m.mmu().write(0xd01a, 0x01);
  v.start({ 0x58, 0x4c, 0x01, 0xc0 });
  v.m.run(63 * 312 * 10);
  US_CHECK_EQ_U(v.peek(0x50), 10u, "one raster interrupt per frame");
  return 0;
}

/* ---- bad lines ---------------------------------------------------------- */

/* Count in RAM through one frame, screen on, sprites on request */
unsigned frame_count(const TurboConfig & config, data_t d011, data_t sprites, unsigned io = 0)
{
  Rig r(config);
  r.m.mmu().write(0xd011, d011);
  r.m.mmu().write(0xd015, sprites);
  for (addr_t a = 0xd001; a < 0xd010; a = static_cast<addr_t>(a + 2)) r.m.mmu().write(a, 100);
  std::vector<data_t> code = { 0xe6, 0x40, 0xd0, 0xfc, 0xe6, 0x41, 0xd0, 0xf8, 0xe6, 0x42, 0x4c, 0x00, 0xc0 };
  if (io != 0) code = { 0x8d, 0x18, 0xd4, 0x4c, 0x00, 0xc0 };
  for (addr_t a = 0x40; a < 0x43; a++) r.poke(a, 0);
  r.start(code);
  r.m.run(63 * 312);
  if (io != 0) return static_cast<unsigned>(r.sid.at.size());
  return r.peek(0x40) | (r.peek(0x41) << 8) | (static_cast<unsigned>(r.peek(0x42)) << 16);
}

bool near(unsigned got, double want) { return got > want * 0.997 - 2 && got < want * 1.003 + 2; }

int test_badlines(void)
{
  constexpr double kFrame = 63 * 312, kBad = 25 * 43;
  for (const unsigned mhz : { 1u, 2u, 16u, 64u }) {
    const unsigned dark = frame_count(setting(TurboMode::Manual, mhz), 0x0b, 0);
    const unsigned on = frame_count(setting(TurboMode::Manual, mhz), 0x1b, 0);
    const unsigned off = frame_count(setting(TurboMode::Manual, mhz, false), 0x1b, 0);
    /* 8 clocks per count, 7 more for a carry */
    US_CHECK(near(dark, kFrame * mhz / (8 + 7 / 256.0)), "%u MHz, screen off: %u", mhz, dark);
    US_CHECK(near(on, dark * (kFrame - kBad) / kFrame), "%u MHz, bad lines stop the CPU: %u of %u", mhz, on, dark);
    US_CHECK(near(off, dark), "%u MHz, no bad line timing: %u of %u", mhz, off, dark);
  }

  const unsigned plain = frame_count(setting(TurboMode::Manual, 64), 0x0b, 0);
  const unsigned with = frame_count(setting(TurboMode::Manual, 64), 0x0b, 0xff);
  const unsigned without = frame_count(setting(TurboMode::Manual, 64, false), 0x0b, 0xff);
  US_CHECK(near(with, plain * (kFrame - 21 * 19) / kFrame), "sprites stop the CPU: %u of %u", with, plain);
  US_CHECK(near(without, plain), "not without the timing: %u of %u", without, plain);

  /* A store every second cycle, I/O waits for BA with either timing */
  const unsigned io_dark = frame_count(setting(TurboMode::Manual, 64), 0x0b, 0, 1);
  const unsigned io_on = frame_count(setting(TurboMode::Manual, 64), 0x1b, 0, 1);
  const unsigned io_off = frame_count(setting(TurboMode::Manual, 64, false), 0x1b, 0, 1);
  US_CHECK(io_dark >= 9827 && io_dark <= 9828, "two cycles per store: %u", io_dark);
  US_CHECK(near(io_on, (kFrame - kBad) / 2), "bad lines hold I/O: %u", io_on);
  US_CHECK(near(io_off, (kFrame - kBad) / 2), "without bad line timing too: %u", io_off);
  return 0;
}

/* ---- RAM expansion ------------------------------------------------------ */

int test_reu(void)
{
#if US_REU
  for (const unsigned mhz : { 1u, 2u, 7u + 1u, 64u }) {
    Rig r(setting(TurboMode::Manual, mhz));
    US_CHECK(r.m.set_reu(512), "fitted");
    for (unsigned i = 0; i < 256; i++) r.poke(static_cast<addr_t>(0x2000 + i), static_cast<data_t>(i ^ 0x33));
    /* 256 bytes at once, then again by $ff00, a mark behind each */
    const std::vector<data_t> code = {
      0xa2, 0x08, 0xbd, 0x40, 0xc0, 0x9d, 0x01, 0xdf, 0xca, 0xd0, 0xf7, /* registers */
      0x8d, 0x18, 0xd4,
      0xa9, 0xb0, 0x8d, 0x01, 0xdf,                                     /* start */
      0x8d, 0x18, 0xd4,
      0xa9, 0xa0, 0x8d, 0x01, 0xdf,                                     /* arm */
      0xad, 0x00, 0xff, 0xad, 0x00, 0xff,                               /* reads do not start it */
      0x8d, 0x18, 0xd4,
      0x8d, 0x00, 0xff, 0xe6, 0x60,                                     /* start */
      0x8d, 0x18, 0xd4, 0x4c, 0x2b, 0xc0,
    };
    r.load(0xc040, { 0x00, 0x00, 0x20, 0x00, 0x10, 0x00, 0x00, 0x01, 0x00 });
    r.poke(0x60, 0);
    r.start(code);
    /* Stop inside the second transfer */
    while (r.sid.at.size() < 3) r.m.tick();
    US_CHECK(!r.m.reu()->active(), "armed only");
    while (!r.m.reu()->active()) r.m.tick();
    r.m.run(100);
    US_CHECK_EQ_U(r.peek(0x60), 0u, "CPU stopped at the write to $ff00");
    r.m.run(400);
    US_CHECK_EQ_U(r.peek(0x60), 1u, "and went on");
    US_CHECK(memcmp(r.m.reu()->ram() + 0x1000, r.m.ram().data() + 0x2000, 256) == 0, "copied");
    US_CHECK_EQ_U(r.sid.at.size(), 4u, "all marks");
    if (r.sid.at.size() != 4) continue;
    const auto up = [mhz](unsigned clocks) { return (clocks + mhz - 1) / mhz; };
    US_CHECK_EQ_U(r.sid.at[1] - r.sid.at[0], up(5) + 1 + 256 + up(3) + 1, "a cycle per byte at once");
    US_CHECK_EQ_U(r.sid.at[3] - r.sid.at[2], up(4) + 256 + up(8) + 1, "and by $ff00");
  }
#endif
  return 0;
}

/* ---- SID timing --------------------------------------------------------- */

int test_sid_timing(void)
{
  /* All registers in a row, INC of the volume, a gap over 65535 cycles */
  std::vector<data_t> code;
  const auto put = [&code](std::initializer_list<unsigned> b) { for (const unsigned v : b) code.push_back(static_cast<data_t>(v)); };
  for (unsigned i = 0; i < 0x19; i++) put({ 0x8d, i, 0xd4 });
  put({ 0xee, 0x18, 0xd4, 0x91, 0x20, 0xa9, 0x05, 0xa2, 0x00, 0xa0, 0x00 });
  put({ 0xca, 0xd0, 0xfd, 0x88, 0xd0, 0xfa, 0x38, 0xe9, 0x01, 0xd0, 0xf5, 0x4c, 0x00, 0xc0 });
  for (const uint32_t overhead : { 0u, 1u }) {
    for (const unsigned mhz : { 1u, 2u, 6u, 64u }) {
      Rig r(setting(TurboMode::Manual, mhz));
      r.m.sid().config().access_overhead = static_cast<uint8_t>(overhead);
      r.poke(0x20, 0x00); r.poke(0x21, 0xd4);
      r.start(code);
      r.m.sid().resync();
      r.sid.sum = r.sid.waited = 0;
      const cycle_t from = r.m.cycles();
      r.m.run(1000000);
      US_CHECK(r.sid.at.size() >= 28, "%u writes", static_cast<unsigned>(r.sid.at.size()));
      bool apart = true, real = true;
      for (size_t i = 0; i < r.sid.at.size(); i++) {
        const cycle_t before = (i == 0) ? from : r.sid.at[i - 1];
        apart &= r.sid.at[i] > before && r.sid.deltas[i] >= 1 - overhead;
        /* Sum of all deltas with a cycle per access is time on the clock */
        real &= r.sid.sums[i] + (i + 1) * overhead == r.sid.at[i] - from;
      }
      US_CHECK(apart, "%u MHz: one write per cycle", mhz);
      US_CHECK(real, "%u MHz: deltas add up to real time", mhz);
    }
  }
  return 0;
}

/* ---- same as before ----------------------------------------------------- */

/* Everything two machines show after each cycle */
bool same_state(Machine & a, Machine & b)
{
  Mos6510 & x = a.cpu();
  Mos6510 & y = b.cpu();
  return x.pc() == y.pc() && x.a() == y.a() && x.x() == y.x() && x.y() == y.y() && x.sp() == y.sp() &&
         x.p() == y.p() && x.insn_cycle() == y.insn_cycle() && a.bus().irq_sources() == b.bus().irq_sources();
}

int test_plain(void)
{
  /* One clock per cycle through turbo_cycle() is a plain CPU, interrupts and I/O included */
  for (const bool nmi : { false, true }) {
    IrqRig plain(TurboConfig(), nmi);
    IrqRig one(setting(TurboMode::Manual, 1, false), nmi);
    US_CHECK_EQ_U(one.m.bus().turbo_slots(), 1u, "turbo path");
    US_CHECK_EQ_U(plain.m.bus().turbo_slots(), 0u, "plain path");
    US_CHECK_EQ_U(plain.m.cycles(), one.m.cycles(), "both start together");
    unsigned good = 0;
    for (unsigned i = 0; i < 50000; i++) {
      plain.m.tick();
      one.m.tick();
      if (same_state(plain.m, one.m)) good++;
    }
    US_CHECK_EQ_U(good, 50000u, "same in every cycle");
    US_CHECK(plain.sid.at == one.sid.at && plain.sid.deltas == one.sid.deltas, "same SID writes");
    US_CHECK(memcmp(plain.m.ram().data(), one.m.ram().data(), kC64RamSize) == 0, "same memory");
  }
  return 0;
}

int test_random(void)
{
  /* Random code in RAM, interrupts at random: 64 clocks of one CPU are 64 cycles of the other */
  uint32_t seed = 1;
  const auto random = [&seed]() {
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return seed;
  };
  Rig slow(TurboConfig{});
  Rig fast(setting(TurboMode::Manual, 64));
  uint64_t rounds = 0;
  unsigned wrong = 0;
  for (unsigned run = 0; run < 1500; run++) {
    std::vector<data_t> code(kC64RamSize);
    for (data_t & b : code) b = static_cast<data_t>(random());
    if ((run & 1) != 0) {
      /* Zero page points at RAM, fewer opcodes that jam */
      for (size_t i = 0; i < code.size(); i++) if ((code[i] & 0x1f) == 0x12 || (code[i] & 0x9f) == 0x02) code[i] = 0xea;
    }
    for (Rig * r : { &slow, &fast }) {
      Machine & m = r->m;
      m.turbo().hold(true);
      m.cpu().reset();
      m.mmu().write(0x0000, 0x2f);
      m.mmu().write(0x0001, 0x30);
      m.ram().load(2, code.data() + 2, code.size() - 2);
      m.cpu().hot_reset();
      m.cpu().pc(0x3456);
      m.bus().set_irq(IrqSource::Expansion, false);
      m.bus().set_nmi(NmiSource::Restore, false);
      m.bus().clear_nmi_edge();
      m.turbo().hold(false);
    }
    for (unsigned i = 0; i < 400; i++) {
      const uint32_t event = random();
      for (Rig * r : { &slow, &fast }) {
        if ((event & 7) == 0) r->m.bus().set_irq(IrqSource::Expansion, (event & 8) != 0);
        if ((event & 0x70) == 0) r->m.bus().set_nmi(NmiSource::Restore, (event & 0x80) != 0);
      }
      slow.m.run(64);
      fast.m.tick();
      /* Program may switch the I/O block in, its pace differs from there on */
      if (slow.m.mmu().is_io(0xd000) || fast.m.mmu().is_io(0xd000)) break;
      rounds++;
      if (!same_state(slow.m, fast.m)) { wrong++; break; }
      if (slow.m.cpu().jammed()) break;
    }
    if (!slow.m.mmu().is_io(0xd000) && memcmp(slow.m.ram().data(), fast.m.ram().data(), kC64RamSize) != 0) wrong++;
  }
  US_CHECK_EQ_U(wrong, 0u, "same registers and memory");
  US_CHECK(rounds > 50000, "%u rounds of 64 clocks", static_cast<unsigned>(rounds));
  return 0;
}

int test_boot(void)
{
  US_NEEDS_STOCK_ROMS("turbo boot");
  static const data_t kReady[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2e };
  const auto booted = [](Machine & m) { return memcmp(m.ram().data() + 0x0400 + 5 * 40, kReady, sizeof(kReady)) == 0; };
  for (const unsigned mhz : { 2u, 64u }) {
    Machine m;
    m.set_turbo(setting(TurboMode::Manual, mhz));
    m.power_on();
    unsigned ms = 0;
    while (!booted(m) && ms < 5000) { m.run(1000); ms++; }
    US_CHECK(ms < 2600 / mhz + 60, "%u MHz: BASIC is ready after %u ms", mhz, ms);
  }

  /* Player starts a program at the speed set, with turbo in and with it off again */
  const std::vector<data_t> prg = { 0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x9e, 0x32, 0x30, 0x36, 0x31, 0x00, 0x00, 0x00,
                                    0x78, 0xe6, 0x40, 0xd0, 0xfc, 0xe6, 0x41, 0x4c, 0x0e, 0x08 };
  Machine m;
  Player p(m);
  unsigned counts[3] = { 0, 0, 0 };
  for (unsigned i = 0; i < 3; i++) {
    m.set_turbo(i == 1 ? setting(TurboMode::Manual, 10) : TurboConfig());
    US_CHECK(p.load_prg(prg.data(), prg.size()) && p.init_prg(), "starts");
    const auto count = [&m]() { return static_cast<uint16_t>(m.ram().dma_read(0x40) | (m.ram().dma_read(0x41) << 8)); };
    p.run_frame();
    const uint16_t before = count();
    p.run_frame();
    counts[i] = static_cast<uint16_t>(count() - before);
  }
  US_CHECK(counts[1] > counts[0] * 99 / 10 && counts[1] < counts[0] * 101 / 10, "10 MHz: %u for %u", counts[1], counts[0]);
  US_CHECK(counts[2] <= counts[0] + 1 && counts[2] + 1 >= counts[0], "off again: %u for %u", counts[2], counts[0]);
  return 0;
}

} /* namespace */

int us_test_turbo(void)
{
  US_TEST_BEGIN("core/turbo");
  test_speeds();
  test_option();
  test_io();
  test_registers();
  test_switch();
  test_interrupts();
  test_badlines();
  test_reu();
  test_sid_timing();
  test_plain();
  test_random();
  test_boot();
  US_TEST_END("core/turbo");
}

US_TEST_MAIN(us_test_turbo)

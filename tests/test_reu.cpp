/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_reu.cpp
 * RAM expansion unit: registers, transfers, cycles taken from the CPU, neighbours in the I/O area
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
#include "reu_option.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

/* Commands: start at once, mode in the low bits */
constexpr data_t kToReu = 0x90, kFromReu = 0x91, kSwap = 0x92, kVerify = 0x93;
constexpr data_t kAutoload = 0x20;

/* C64 on NOPs at $c000, screen off, no interrupts */
struct Rig {
  Machine m;

  explicit Rig(uint32_t kb = 512, VideoModel model = VideoModel::Pal6569, ReuImage image = nullptr)
  {
    m.set_video_model(model);
    US_CHECK(m.set_reu(kb, std::move(image)), "%u KB fitted", static_cast<unsigned>(kb));
    m.power_on();
    m.run(100);
    m.mmu().write(0x0000, 0x2f);
    m.mmu().write(0x0001, 0x37);
    m.mmu().write(0xd011, 0x0b);
    for (addr_t a = 0xc000; a < 0xd000; a++) poke(a, 0xea);
    poke(0xce00, 0x24); /* bit $ea: odd cycles, for to() */
    go(0xc000);
  }

  void go(addr_t pc)
  {
    while (!m.cpu().instruction_done()) m.tick();
    m.cpu().pc(pc);
  }
  data_t peek(addr_t a) { return m.ram().dma_read(a); }
  void poke(addr_t a, data_t v) { m.ram().dma_write(a, v); }
  data_t reg(uint8_t r) { return m.mmu().read(static_cast<addr_t>(0xdf00 + r)); }
  void reg(uint8_t r, data_t v) { m.mmu().write(static_cast<addr_t>(0xdf00 + r), v); }
  data_t * reu(void) { return m.reu()->ram(); }

  void setup(addr_t c64, uint32_t at, uint16_t len)
  {
    reg(2, static_cast<data_t>(c64)); reg(3, static_cast<data_t>(c64 >> 8));
    reg(4, static_cast<data_t>(at));  reg(5, static_cast<data_t>(at >> 8)); reg(6, static_cast<data_t>(at >> 16));
    reg(7, static_cast<data_t>(len)); reg(8, static_cast<data_t>(len >> 8));
  }

  /* Cycles of one instruction */
  unsigned step(void)
  {
    const cycle_t before = m.cycles();
    do m.tick(); while (m.cpu().instruction_done()); /* halted at its fetch */
    while (!m.cpu().instruction_done()) m.tick();
    return static_cast<unsigned>(m.cycles() - before);
  }

  /* Run a command, cycles it takes from the NOP behind it */
  unsigned run(data_t command)
  {
    go(0xc000);
    reg(1, command);
    return step() - 2;
  }
  unsigned move(data_t command, addr_t c64, uint32_t at, uint16_t len)
  {
    setup(c64, at, len);
    return run(command);
  }

  uint32_t c64_reg(void) { return reg(2) | (reg(3) << 8); }
  uint32_t reu_reg(void) { return reg(4) | (reg(5) << 8) | ((reg(6) & 7u) << 16); }
  uint32_t len_reg(void) { return reg(7) | (reg(8) << 8); }

  /* The following cycle is this one, as VIC and BA count it */
  void to(uint16_t line, uint8_t cycle)
  {
    go(0xc000);
    do {
      m.tick();
      if (m.cpu().pc() > 0xcf00) m.cpu().pc(0xc000);
    } while (m.vic().raster() != line || m.vic().cycle_in_line() != cycle || !m.cpu().instruction_done());
  }
};

/* ---- registers ---------------------------------------------------------- */

int test_registers(void)
{
  Rig r;
  const data_t start[] = { 0x10, 0x10, 0, 0, 0, 0, 0xf8, 0xff, 0xff, 0x1f, 0x3f };
  for (uint8_t i = 0; i < sizeof(start); i++) US_CHECK_EQ_U(r.reg(i), start[i], "power on value");
  for (uint8_t i = 0x0b; i < 0x18; i++) US_CHECK_EQ_U(r.reg(i), 0xffu, "no register");

  r.reg(0, 0xff);
  US_CHECK_EQ_U(r.reg(0), 0x10u, "status is read only");
  r.reg(1, 0x4f);
  US_CHECK_EQ_U(r.reg(1), 0x4fu, "command reads back");
  r.reg(1, 0x10);
  r.setup(0x1234, 0x056789, 0xabcd);
  US_CHECK_EQ_U(r.c64_reg(), 0x1234u, "C64 address");
  US_CHECK_EQ_U(r.reu_reg(), 0x056789u, "REU address");
  US_CHECK_EQ_U(r.reg(6), 0xfdu, "unused bank bits read 1");
  US_CHECK_EQ_U(r.len_reg(), 0xabcdu, "length");
  r.reg(9, 0x00); r.reg(10, 0x00);
  US_CHECK_EQ_U(r.reg(9), 0x1fu, "unused bits of interrupt mask read 1");
  US_CHECK_EQ_U(r.reg(10), 0x3fu, "unused bits of address control read 1");
  r.reg(9, 0xe0); r.reg(10, 0xc0);
  US_CHECK_EQ_U(r.reg(9), 0xffu, "interrupt mask");
  US_CHECK_EQ_U(r.reg(10), 0xffu, "address control");

  r.m.reset();
  for (uint8_t i = 0; i < sizeof(start); i++) US_CHECK_EQ_U(r.reg(i), start[i], "value after reset");

  Rig small(128);
  US_CHECK_EQ_U(small.reg(0), 0x00u, "size bit is clear with 128 KB");
  Rig mid(256);
  US_CHECK_EQ_U(mid.reg(0), 0x10u, "and set from 256 KB up");
  return 0;
}

/* ---- transfers ---------------------------------------------------------- */

int test_transfers(void)
{
  Rig r;
  for (unsigned i = 0; i < 256; i++) {
    r.poke(static_cast<addr_t>(0x2000 + i), static_cast<data_t>(i ^ 0x5a));
    r.reu()[0x30000 + i] = static_cast<data_t>(i + 7);
  }

  US_CHECK_EQ_U(r.move(kToReu, 0x2000, 0x12345, 256), 256u, "C64 to REU takes a cycle per byte");
  US_CHECK(memcmp(r.reu() + 0x12345, r.m.ram().data() + 0x2000, 256) == 0, "C64 to REU copies");
  US_CHECK_EQ_U(r.reg(1), 0x10u, "command is done");
  US_CHECK_EQ_U(r.c64_reg(), 0x2100u, "C64 address is behind the block");
  US_CHECK_EQ_U(r.reu_reg(), 0x12445u, "REU address too");
  US_CHECK_EQ_U(r.len_reg(), 1u, "length ends at 1");
  US_CHECK_EQ_U(r.reg(0), 0x50u, "end of block");
  US_CHECK_EQ_U(r.reg(0), 0x10u, "reading status clears it");

  US_CHECK_EQ_U(r.move(kFromReu, 0x4000, 0x30000, 256), 256u, "REU to C64 takes a cycle per byte");
  US_CHECK(memcmp(r.reu() + 0x30000, r.m.ram().data() + 0x4000, 256) == 0, "REU to C64 copies");

  US_CHECK_EQ_U(r.move(kSwap, 0x2000, 0x30000, 256), 512u, "swap takes two");
  bool swapped = true;
  for (unsigned i = 0; i < 256; i++) {
    swapped &= r.peek(static_cast<addr_t>(0x2000 + i)) == static_cast<data_t>(i + 7);
    swapped &= r.reu()[0x30000 + i] == static_cast<data_t>(i ^ 0x5a);
  }
  US_CHECK(swapped, "both sides change places");

  US_CHECK_EQ_U(r.move(kToReu, 0x0800, 0, 1), 1u, "one byte");
  r.poke(0xffff, 0x11); r.poke(0x0002, 0x22);
  US_CHECK_EQ_U(r.move(kToReu, 0x0000, 0, 0), 65536u, "length 0 is 64 KB");
  US_CHECK_EQ_U(r.c64_reg(), 0u, "C64 address goes round");
  US_CHECK_EQ_U(r.reu_reg(), 0x10000u, "into the next bank");
  US_CHECK_EQ_U(r.reu()[2], 0x22u, "first bytes");
  return 0;
}

int test_verify(void)
{
  Rig r;
  for (unsigned i = 0; i < 16; i++) {
    r.poke(static_cast<addr_t>(0x2000 + i), static_cast<data_t>(i));
    r.reu()[i] = static_cast<data_t>(i);
  }
  US_CHECK_EQ_U(r.move(kVerify, 0x2000, 0, 16), 16u, "equal blocks");
  US_CHECK_EQ_U(r.reg(0), 0x50u, "end of block only");

  r.reu()[5] = 0xff;
  US_CHECK_EQ_U(r.move(kVerify, 0x2000, 0, 16), 7u, "stops a cycle past a difference");
  US_CHECK_EQ_U(r.c64_reg(), 0x2006u, "behind the byte that differs");
  US_CHECK_EQ_U(r.reu_reg(), 6u, "on both sides");
  US_CHECK_EQ_U(r.len_reg(), 10u, "bytes left");
  US_CHECK_EQ_U(r.reg(0), 0x30u, "verify error, no end of block");
  r.reu()[5] = 5;

  r.reu()[15] = 0xff;
  US_CHECK_EQ_U(r.move(kVerify, 0x2000, 0, 16), 16u, "no extra cycle for the last byte");
  US_CHECK_EQ_U(r.reg(0), 0x70u, "error and end of block");
  US_CHECK_EQ_U(r.len_reg(), 1u, "length ends at 1");

  r.reu()[14] = 0xff;
  US_CHECK_EQ_U(r.move(kVerify, 0x2000, 0, 16), 16u, "last but one differs");
  US_CHECK_EQ_U(r.reg(0), 0x30u, "last one differs too: error only");
  r.reu()[15] = 15;
  r.move(kVerify, 0x2000, 0, 16);
  US_CHECK_EQ_U(r.reg(0), 0x70u, "last one is equal: end of block as well");
  return 0;
}

int test_autoload(void)
{
  Rig r;
  r.move(kToReu | kAutoload, 0x2000, 0x20100, 0x40);
  US_CHECK_EQ_U(r.c64_reg(), 0x2000u, "C64 address is back");
  US_CHECK_EQ_U(r.reu_reg(), 0x20100u, "REU address too");
  US_CHECK_EQ_U(r.len_reg(), 0x40u, "and the length");
  US_CHECK_EQ_U(r.reg(1), 0x30u, "autoload bit stays");

  /* Other half of a register comes from the last value written */
  r.move(kToReu, 0x2080, 0x201c0, 0x80);
  US_CHECK_EQ_U(r.c64_reg(), 0x2100u, "counted into the next page");
  r.reg(2, 0x55);
  r.reg(4, 0x66);
  r.reg(7, 0x77);
  US_CHECK_EQ_U(r.c64_reg(), 0x2055u, "low byte brings the high byte back");
  US_CHECK_EQ_U(r.reu_reg(), 0x20166u, "for the REU address");
  US_CHECK_EQ_U(r.len_reg(), 0x0077u, "and the length");
  return 0;
}

int test_fixed(void)
{
  Rig r;
  for (unsigned i = 0; i < 8; i++) r.poke(static_cast<addr_t>(0x2000 + i), static_cast<data_t>(0x80 + i));

  r.reg(10, 0x80);
  r.move(kToReu, 0x2003, 0x100, 8);
  bool same = true;
  for (unsigned i = 0; i < 8; i++) same &= r.reu()[0x100 + i] == 0x83;
  US_CHECK(same, "fixed C64 address fills");
  US_CHECK_EQ_U(r.c64_reg(), 0x2003u, "and does not move");
  US_CHECK_EQ_U(r.reu_reg(), 0x108u, "REU address does");

  r.reg(10, 0x40);
  r.reu()[0x201] = 0x33;
  r.move(kToReu, 0x2000, 0x200, 8);
  US_CHECK_EQ_U(r.reu()[0x200], 0x87u, "fixed REU address keeps the last byte");
  US_CHECK_EQ_U(r.reu()[0x201], 0x33u, "its neighbour stays");
  US_CHECK_EQ_U(r.reu_reg(), 0x200u, "and does not move");

  r.reg(10, 0xc0);
  r.move(kFromReu, 0x3000, 0x200, 8);
  US_CHECK_EQ_U(r.peek(0x3000), 0x87u, "both fixed");
  US_CHECK_EQ_U(r.c64_reg(), 0x3000u, "nothing moves");
  return 0;
}

int test_sizes(void)
{
  const uint32_t sizes[] = { 128, 256, 512, 1024, 2048, 4096, 8192, 16384 };
  for (const uint32_t kb : sizes) {
    Rig r(kb);
    const uint32_t size = kb << 10;
    r.poke(0x2000, 0xa1); r.poke(0x2001, 0xa2);
    r.reu()[size - 1] = 0; r.reu()[0] = 0;
    r.move(kToReu, 0x2000, size - 1, 2);
    US_CHECK_EQ_U(r.reu()[size - 1], 0xa1u, "last byte");
    /* Counter has 19 bits, bank bits above them stay */
    const uint32_t round = (kb == 256) ? 0x40000 : (kb < 512) ? 0 : size - 0x80000;
    if (kb == 256) US_CHECK_EQ_U(r.reu()[0], 0u, "256 KB: upper half has no RAM");
    else US_CHECK_EQ_U(r.reu()[round], 0xa2u, "goes round at the end");
  }

  /* No RAM: last byte on the bus of the expansion */
  Rig r(256);
  r.reu()[1] = 0x77;
  r.move(kFromReu, 0x2000, 0, 1);
  r.move(kFromReu, 0x2000, 0x40000, 1);
  US_CHECK_EQ_U(r.peek(0x2000), 0x77u, "floats at the byte fetched last");

  Machine m;
  US_CHECK(m.reu() == nullptr, "off by default");
  for (const uint32_t kb : { 1u, 64u, 127u, 384u, 1000u, 32768u }) {
    US_CHECK(!m.set_reu(kb) && m.reu() == nullptr, "%u KB is no size", static_cast<unsigned>(kb));
  }
  uint32_t kb = 7;
  const struct { const char * text; uint32_t kb; } good[] = {
    { "128", 128 }, { "256k", 256 }, { "512K", 512 }, { "1m", 1024 }, { "2048", 2048 }, { "16M", 16384 },
  };
  for (const auto & g : good) US_CHECK(reu_size_parse(g.text, kb) && kb == g.kb, "%s is a size", g.text);
  for (const char * bad : { "", "0", "1", "64", "384", "3m", "32m", "-128", " 128", "128x", "1mb", "16384m", "99999999999999999999" }) {
    kb = 7;
    US_CHECK(!reu_size_parse(bad, kb) && kb == 7, "'%s' is no size", bad);
  }
  return 0;
}

int test_image(void)
{
  const ReuImage image = std::make_shared<const std::vector<data_t>>(std::vector<data_t>{ 1, 2, 3, 4 });
  Rig r(128, VideoModel::Pal6569, image);
  US_CHECK_EQ_U(r.reu()[3], 4u, "image is in");
  const data_t behind = r.reu()[4];
  r.poke(0x2000, 0x99);
  r.move(kToReu, 0x2000, 3, 1);
  US_CHECK_EQ_U(r.reu()[3], 0x99u, "and can be written");
  r.m.reset();
  US_CHECK_EQ_U(r.reu()[3], 0x99u, "reset keeps memory");
  r.m.power_on();
  US_CHECK_EQ_U(r.reu()[3], 4u, "power on starts over");
  US_CHECK_EQ_U(r.reu()[4], behind, "pattern behind the image");
  US_CHECK_EQ_U((*image)[3], 4u, "image itself is untouched");

  const ReuImage large = std::make_shared<const std::vector<data_t>>(std::vector<data_t>(128 * 1024 + 1));
  US_CHECK(!r.m.set_reu(128, large) && r.m.reu() == nullptr, "too large for 128 KB");
  US_CHECK(r.m.set_reu(256, large), "fits in 256 KB");
  US_CHECK(r.m.set_reu(0) && r.m.reu() == nullptr, "and out");
  return 0;
}

/* ---- C64 side ----------------------------------------------------------- */

int test_memory_map(void)
{
  Rig r;
  r.reu()[0] = 0x07; r.reu()[1] = 0x06;
  r.move(kFromReu, 0xd020, 0, 2);
  US_CHECK_EQ_U(r.m.mmu().read(0xd020), 0xf7u, "VIC register written");
  US_CHECK_EQ_U(r.m.mmu().read(0xd021), 0xf6u, "both");
  r.move(kToReu, 0xd020, 0x10, 2);
  US_CHECK_EQ_U(r.reu()[0x10], 0xf7u, "VIC register read");

  /* ROM is read, RAM below it written */
  const data_t rom = r.m.mmu().read(0xe000);
  r.poke(0xe000, static_cast<data_t>(rom ^ 0xff));
  r.move(kToReu, 0xe000, 0x20, 1);
  US_CHECK_EQ_U(r.reu()[0x20], rom, "KERNAL ROM read");
  r.reu()[0x20] = 0x42;
  r.move(kFromReu, 0xe000, 0x20, 1);
  US_CHECK_EQ_U(r.peek(0xe000), 0x42u, "RAM below it written");
  US_CHECK_EQ_U(r.m.mmu().read(0xe000), rom, "ROM stays");

  /* All RAM: I/O is gone, REC answers at $ff00 only */
  r.setup(0xd020, 0x30, 1);
  r.poke(0xd020, 0x5c);
  r.reg(1, 0x80);
  r.m.mmu().write(0x0001, 0x34);
  r.poke(0xc000, 0x8d); r.poke(0xc001, 0x00); r.poke(0xc002, 0xff); /* sta $ff00 */
  r.go(0xc000);
  US_CHECK_EQ_U(r.step(), 4u, "sta $ff00");
  US_CHECK_EQ_U(r.step(), 3u, "transfer follows the write");
  US_CHECK_EQ_U(r.reu()[0x30], 0x5cu, "RAM below I/O");
  r.m.mmu().write(0x0001, 0x37);

  /* Processor port belongs to the CPU */
  r.reu()[0x40] = 0x12; r.reu()[0x41] = 0x34;
  r.move(kFromReu, 0x0000, 0x40, 2);
  US_CHECK_EQ_U(r.peek(1), 0x34u, "RAM at $0001");
  US_CHECK_EQ_U(r.m.mmu().read(0x0001) & 7u, 7u, "port keeps its value");
  r.move(kToReu, 0x0000, 0x50, 2);
  US_CHECK_EQ_U(r.reu()[0x51], 0x34u, "and is not read either");

  /* REC does not see itself */
  for (unsigned i = 0; i < 0x0b; i++) r.reu()[0x60 + i] = 0xa2;
  r.setup(0xdf00, 0x60, 0x0b);
  r.run(kFromReu);
  US_CHECK_EQ_U(r.reg(1), 0x11u, "no command by DMA");
  US_CHECK_EQ_U(r.reg(9), 0x1fu, "nor interrupt mask");
  return 0;
}

/* Keeps bus cycle and value of every write */
struct Recorder final : public SidBackend {
  explicit Recorder(Machine & machine) : m(machine) {}
  void write(addr_t reg, data_t value, uint16_t cycles) override
  {
    regs.push_back(reg); values.push_back(value); deltas.push_back(cycles); at.push_back(m.cycles());
  }
  void wait(uint16_t cycles) override { waited += cycles; }
  void reset(void) override {}
  void flush(void) override {}
  Machine & m;
  std::vector<addr_t> regs;
  std::vector<data_t> values;
  std::vector<uint16_t> deltas;
  std::vector<cycle_t> at;
  unsigned waited = 0;
};

int test_sid_timing(void)
{
  Rig r;
  Recorder sid(r.m);
  r.m.set_sid_backend(sid);
  for (unsigned i = 0; i < 0x19; i++) r.reu()[i] = static_cast<data_t>(0x40 + i);
  r.move(kFromReu, 0xd400, 0, 0x19);
  US_CHECK_EQ_U(sid.regs.size(), 0x19u, "a write per byte");
  bool steady = sid.regs.size() == 0x19;
  for (unsigned i = 0; i < sid.regs.size(); i++) {
    steady &= sid.regs[i] == i && sid.values[i] == 0x40 + i;
    if (i > 0) steady &= sid.at[i] == sid.at[i - 1] + 1 && sid.deltas[i] == sid.deltas[1];
  }
  US_CHECK(steady, "in order, a cycle apart");

  r.reg(10, 0x80);
  sid.at.clear();
  r.move(kSwap, 0xd418, 0, 8);
  US_CHECK(sid.at.size() == 8 && sid.at[7] - sid.at[0] == 14, "swap writes every other cycle");
  static NullSidBackend none;
  r.m.set_sid_backend(none);
  return 0;
}

/* ---- start, interrupts -------------------------------------------------- */

int test_trigger(void)
{
  Rig r;
  r.poke(0x2000, 0x21);
  r.setup(0x2000, 0, 4);
  r.reg(1, 0x80);
  US_CHECK_EQ_U(r.reg(1), 0x80u, "waits for $ff00");
  const data_t code[] = {
    0xad, 0x00, 0xff,  /* lda $ff00 */
    0x8d, 0x01, 0xff,  /* sta $ff01 */
    0x8d, 0x00, 0xff,  /* sta $ff00 */
    0xea,
  };
  r.m.ram().load(0xc000, code, sizeof(code));
  r.go(0xc000);
  US_CHECK_EQ_U(r.step(), 4u, "read does not start it");
  US_CHECK_EQ_U(r.step(), 4u, "nor another address");
  US_CHECK_EQ_U(r.reg(0), 0x10u, "nothing done");
  US_CHECK_EQ_U(r.step(), 4u, "write");
  US_CHECK_EQ_U(r.step(), 6u, "4 bytes behind it");
  US_CHECK_EQ_U(r.reg(1), 0x10u, "disarmed");
  US_CHECK_EQ_U(r.reg(0), 0x50u, "done");

  r.go(0xc006);
  r.step();
  US_CHECK_EQ_U(r.step(), 2u, "a second write does nothing");

  /* inc writes twice: transfer starts at the first, the second one is cut off */
  const data_t inc[] = { 0xee, 0x00, 0xff, 0xea };
  r.m.ram().load(0xc000, inc, sizeof(inc));
  r.m.mmu().write(0x0001, 0x35);
  r.poke(0xff00, 0x40);
  r.setup(0x2000, 0, 4);
  r.reg(1, 0x80);
  r.go(0xc000);
  r.step();
  r.step();
  US_CHECK_EQ_U(r.reg(0), 0x50u, "inc starts it");
  US_CHECK_EQ_U(r.peek(0xff00), 0x40u, "and its result is lost");

  /* Disarm */
  r.reg(1, 0x80);
  r.reg(1, 0x00);
  r.m.ram().load(0xc000, code, sizeof(code));
  r.go(0xc006);
  r.step();
  US_CHECK_EQ_U(r.step(), 2u, "taken back");

  /* sta $df01 of a program, last cycle of it starts the transfer */
  const data_t start[] = { 0xa9, 0x90, 0x8d, 0x01, 0xdf, 0xea };
  r.m.ram().load(0xc000, start, sizeof(start));
  r.setup(0x2000, 0, 100);
  r.go(0xc000);
  r.step();
  US_CHECK_EQ_U(r.step(), 4u, "sta $df01");
  US_CHECK_EQ_U(r.step(), 102u, "100 bytes behind it");
  return 0;
}

int test_irq(void)
{
  Rig r;
  Bus & bus = r.m.bus();
  r.move(kToReu, 0x2000, 0, 4);
  US_CHECK(!bus.irq_asserted(), "no interrupt by default");
  r.reg(9, 0xc0);
  US_CHECK(bus.irq_asserted(), "enabled behind an end of block");
  US_CHECK_EQ_U(r.reg(0), 0xd0u, "pending");
  US_CHECK(!bus.irq_asserted(), "status read takes it back");

  r.reg(9, 0xa0);
  r.move(kToReu, 0x2000, 0, 4);
  US_CHECK(!bus.irq_asserted(), "verify only");
  r.poke(0x2000, 1); r.reu()[0] = 2;
  r.move(kVerify, 0x2000, 0, 4);
  US_CHECK(bus.irq_asserted(), "verify error");
  US_CHECK_EQ_U(r.reg(0), 0xf0u, "with end of block of the first transfer");
  r.reg(9, 0x60);
  r.move(kToReu, 0x2000, 0, 4);
  US_CHECK(!bus.irq_asserted(), "main switch is off");
  r.reg(9, 0xc0);
  bus.set_irq(IrqSource::Expansion, true);
  r.reg(0);
  US_CHECK(bus.irq_asserted(), "line of another cartridge stays");
  bus.set_irq(IrqSource::Expansion, false);
  r.move(kToReu, 0x2000, 0, 4);
  r.m.reset();
  US_CHECK(!bus.irq_asserted(), "reset drops it");
  return 0;
}

/* ---- VIC ---------------------------------------------------------------- */

/* Cycles taken from the CPU by a transfer whose first byte moves in this cycle */
unsigned taken(Rig & r, uint16_t line, uint8_t cycle, data_t command, uint16_t len)
{
  r.setup(0x2000, 0, len);
  r.to(line, cycle);
  r.reg(1, command);
  return r.step() - 2;
}

int test_vic(void)
{
  Rig r;
  r.m.mmu().write(0xd011, 0x1b);
  /* Bad line $33 holds BA in cycles 12-54 */
  US_CHECK_EQ_U(taken(r, 0x34, 1, kToReu, 100), 100u, "no bad line");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kToReu, 100), 143u, "bad line, reading");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kFromReu, 100), 142u, "a write goes through in the first cycle");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kVerify, 1), 1u, "a byte ahead of it");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kSwap, 50), 143u, "swap, write meets BA");
  US_CHECK_EQ_U(taken(r, 0x33, 2, kSwap, 50), 142u, "swap, read behind a write goes through");

  /* CPU waits for the end of the bad line too */
  US_CHECK_EQ_U(taken(r, 0x33, 1, kToReu, 11), 54u, "last read ahead of BA");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kToReu, 12), 55u, "last read waits");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kFromReu, 11), 54u, "last write ahead of BA");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kFromReu, 12), 55u, "last write in the first cycle of BA costs one more");
  US_CHECK_EQ_U(taken(r, 0x33, 1, kFromReu, 13), 55u, "last write waits");

  /* Sprites hold BA for 5 cycles. REC misses the first one where DMA of sprite 0 begins */
  const struct { uint8_t sprite; uint16_t line; unsigned read, write, swap; } cases[] = {
    { 0, 99, 0, 0, 0 }, { 0, 100, 4, 3, 3 }, { 0, 101, 5, 4, 5 },
    { 7, 99, 0, 0, 0 }, { 7, 100, 5, 4, 5 }, { 7, 101, 5, 4, 5 },
  };
  for (const auto & c : cases) {
    Rig s;
    s.m.mmu().write(static_cast<addr_t>(0xd001 + 2 * c.sprite), 100);
    s.m.mmu().write(0xd015, static_cast<data_t>(1u << c.sprite));
    US_CHECK_EQ_U(taken(s, c.line, 40, kToReu, 60), 60 + c.read, "sprite, reading");
    US_CHECK_EQ_U(taken(s, c.line, 40, kFromReu, 60), 60 + c.write, "sprite, writing");
    US_CHECK_EQ_U(taken(s, c.line, 40, kSwap, 30), 60 + c.swap, "sprite, swap");
  }
  return 0;
}

/* ---- neighbours --------------------------------------------------------- */

int test_neighbours(void)
{
  Rig r;
  Machine off;
  off.power_on();
  Mmu & with = r.m.mmu();

  /* Open bus shows what the VIC fetched, screen off: last byte of the bank */
  r.m.ram().dma_write(0x3fff, 0x6b);
  off.ram().dma_write(0x3fff, 0x6b);
  off.mmu().write(0xd011, 0x0b);
  off.run(20000);
  bool same = true;
  for (unsigned a = 0xdf18; a <= 0xdfff; a++) {
    if (a >= 0xdf40 && a <= 0xdf7f) continue;
    same &= with.read(static_cast<addr_t>(a)) == 0x6b && off.mmu().read(static_cast<addr_t>(a)) == 0x6b;
  }
  US_CHECK(same, "nothing above $df17");
  US_CHECK_EQ_U(off.mmu().read(0xdf00), 0x6bu, "no REU: open bus at $df00");
  US_CHECK_EQ_U(off.mmu().read(0xdf01), 0x6bu, "and $df01");
  off.mmu().write(0xdf01, 0x90);
  off.run(10);
  US_CHECK_EQ_U(off.mmu().read(0xdf01), 0x6bu, "writes go nowhere");

  Recorder sid(r.m);
  r.m.set_sid_backend(sid);
  SidConfig & cfg = r.m.sid().config();
  cfg.fmopl_sid = 2;
  with.write(0xdf40, 0x20);
  with.write(0xdf50, 0x55);
  US_CHECK_EQ_U(sid.values.size(), 2u, "FM/OPL gets its writes");
  US_CHECK_EQ_U(r.reg(0), 0x10u, "REU does not");

  /* Second SID beside the registers, then on them */
  cfg.count = 2;
  cfg.base[0] = 0xd400;
  cfg.base[1] = 0xdf20;
  sid.values.clear();
  US_CHECK(!r.m.reu_hidden(), "SID at $df20 is a neighbour");
  with.write(0xdf21, 0x90);
  US_CHECK_EQ_U(sid.values.size(), 1u, "SID at $df20 gets its write");
  US_CHECK_EQ_U(r.reg(1), 0x10u, "no transfer");
  r.poke(0x2000, 0x31);
  r.move(kToReu, 0x2000, 0, 1);
  US_CHECK_EQ_U(r.reu()[0], 0x31u, "REU works beside it");
  cfg.base[1] = 0xdf00;
  sid.values.clear();
  US_CHECK(r.m.reu_hidden(), "SID at $df00 covers the registers");
  with.write(0xdf01, 0x90);
  US_CHECK_EQ_U(sid.values.size(), 1u, "and gets their writes");
  US_CHECK(!r.m.reu()->active(), "no transfer");
  cfg.base[1] = 0xde00;
  US_CHECK(!r.m.reu_hidden(), "SID at $de00 does not");
  cfg.count = 1;
  static NullSidBackend none;
  r.m.set_sid_backend(none);
  return 0;
}

} /* namespace */

int us_test_reu(void)
{
  US_TEST_BEGIN("mem/reu");
  test_registers();
  test_transfers();
  test_verify();
  test_autoload();
  test_fixed();
  test_sizes();
  test_image();
  test_memory_map();
  test_sid_timing();
  test_trigger();
  test_irq();
  test_vic();
  test_neighbours();
  US_TEST_END("mem/reu");
}

US_TEST_MAIN(us_test_reu)

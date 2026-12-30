/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_debugger.cpp
 * Breakpoints, steps, memory viewer and disassembler, on a machine and in a Session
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

#include <atomic>
#include <chrono>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/debugger.h"
#include "disassembler.h"
#include "machine.h"
#include "session.h"
#include "test_common.h"
#include "tests.h"
#if US_TEST_HAVE_SOFTSID
#include "session_audio.h"
#endif

using namespace usbsid;

namespace {

using Bytes = std::vector<data_t>;

struct SidEvent {
  cycle_t cycle;
  addr_t reg;
  data_t value;
  uint64_t sum;  /* Of all deltas */
  bool operator==(const SidEvent & o) const
  {
    return cycle == o.cycle && reg == o.reg && value == o.value && sum == o.sum;
  }
};

struct Recorder final : public SidBackend
{
  void write(addr_t reg, data_t value, uint16_t cycles) override
  {
    const std::lock_guard<std::mutex> lk(lock);
    sum += cycles;
    events.push_back({ m->cycles(), reg, value, sum });
  }
  data_t read(addr_t, uint16_t cycles) override { ++reads; sum += cycles; return 0x5a; }
  void wait(uint16_t cycles) override { sum += cycles; }
  void reset(void) override {}
  void flush(void) override {}
  std::vector<SidEvent> all(void)
  {
    const std::lock_guard<std::mutex> lk(lock);
    return events;
  }

  Machine * m = nullptr;
  std::mutex lock;
  std::vector<SidEvent> events;
  uint64_t sum = 0;
  std::atomic<unsigned> reads{0};
};

DebugBreakpoint at(DebugBreak kind, uint16_t first, uint16_t last = 0)
{
  DebugBreakpoint b;
  b.kind = kind;
  b.first = first;
  b.last = last;
  return b;
}

DebugBreakpoint when(DebugBreak kind, uint16_t address, DebugCompare compare, data_t value, data_t mask = 0xff)
{
  DebugBreakpoint b = at(kind, address);
  b.compare = compare;
  b.value = value;
  b.mask = mask;
  return b;
}

/* C64 without interrupts, screen off, NOPs around */
struct Rig {
  Machine m;
  Recorder sid;
  Debugger & d = m.debugger();

  explicit Rig(unsigned mhz = 0, uint32_t reu_kb = 0)
  {
    sid.m = &m;
    TurboConfig t;
    if (mhz != 0) { t.mode = TurboMode::Manual; t.mhz = static_cast<uint8_t>(mhz); }
    US_CHECK(m.set_turbo(t), "turbo");
    if (reu_kb != 0) US_CHECK(m.set_reu(reu_kb, nullptr), "RAM expansion");
    m.set_sid_backend(sid);
    m.turbo().hold(true);
    m.power_on();
    m.run(100);
    m.mmu().write(0x0000, 0x2f);
    m.mmu().write(0x0001, 0x35);
    m.mmu().write(0xd011, 0x0b);
    for (addr_t a = 0xc000; a < 0xd000; a++) poke(a, 0xea);
    go(0xc000);
    sid.events.clear();
    m.turbo().hold(false);
  }

  void poke(addr_t a, data_t v) { m.ram().dma_write(a, v); }
  data_t peek(addr_t a) { return m.ram().dma_read(a); }
  void load(addr_t a, const Bytes & code) { m.ram().load(a, code.data(), code.size()); }
  void go(addr_t pc)
  {
    while (!m.cpu().instruction_done()) m.tick();
    m.cpu().pc(pc);
  }
  /** Run up to a stop, false when none came */
  bool run(cycle_t cycles = 100000)
  {
    const uint32_t before = d.stop().count;
    m.run_until(m.cycles() + cycles);
    return d.stop().count != before;
  }
  bool step(DebugRun how = DebugRun::Step, uint16_t where = 0)
  {
    d.go(how, where);
    return run();
  }
};

/* ---- disassembler ------------------------------------------------------- */

int test_disassembler(void)
{
  struct Case { Bytes bytes; const char * text; int target; bool undocumented; };
  const Case cases[] = {
    { { 0xa9, 0x0f }, "LDA #$0F", -1, false },
    { { 0xa5, 0x02 }, "LDA $02", 0x02, false },
    { { 0xb5, 0x02 }, "LDA $02,X", 0x02, false },
    { { 0xb6, 0x02 }, "LDX $02,Y", 0x02, false },
    { { 0xad, 0x34, 0x12 }, "LDA $1234", 0x1234, false },
    { { 0x9d, 0x00, 0xd4 }, "STA $D400,X", 0xd400, false },
    { { 0xb9, 0xff, 0xff }, "LDA $FFFF,Y", 0xffff, false },
    { { 0xa1, 0xfb }, "LDA ($FB,X)", 0xfb, false },
    { { 0x91, 0xfb }, "STA ($FB),Y", 0xfb, false },
    { { 0x6c, 0x14, 0x03 }, "JMP ($0314)", 0x0314, false },
    { { 0x4c, 0x00, 0x10 }, "JMP $1000", 0x1000, false },
    { { 0x20, 0xe4, 0xff }, "JSR $FFE4", 0xffe4, false },
    { { 0xd0, 0xfe }, "BNE $1000", 0x1000, false },
    { { 0x10, 0x7f }, "BPL $1081", 0x1081, false },
    { { 0x0a }, "ASL A", -1, false },
    { { 0x60 }, "RTS", -1, false },
    { { 0x48 }, "PHA", -1, false },
    { { 0x00 }, "BRK", -1, false },
    { { 0xea }, "NOP", -1, false },
    { { 0x1a }, "NOP", -1, true },
    { { 0x0c, 0x34, 0x12 }, "NOP $1234", 0x1234, true },
    { { 0xeb, 0x01 }, "SBC #$01", -1, true },
    { { 0xe9, 0x01 }, "SBC #$01", -1, false },
    { { 0x03, 0x10 }, "SLO ($10,X)", 0x10, true },
    { { 0xc7, 0x10 }, "DCP $10", 0x10, true },
    { { 0xff, 0x00, 0x10 }, "ISC $1000,X", 0x1000, true },
    { { 0xb7, 0x10 }, "LAX $10,Y", 0x10, true },
    { { 0x9b, 0x00, 0x10 }, "TAS $1000,Y", 0x1000, true },
    { { 0x4b, 0x7f }, "ALR #$7F", -1, true },
    { { 0x02 }, "JAM", -1, true },
  };
  for (const Case & c : cases) {
    const Disassembly d = disassemble(0x1000, c.bytes.data(), c.bytes.size());
    US_CHECK_EQ_STR(d.text, c.text, "text");
    US_CHECK_EQ_U(d.length, c.bytes.size(), c.text);
    US_CHECK(d.has_target == (c.target >= 0) && (c.target < 0 || d.target == c.target), "%s target $%04x", c.text, d.target);
    US_CHECK(d.undocumented == c.undocumented, "%s documented", c.text);
  }

  /* Length against the CPU: every opcode that goes on behind itself */
  unsigned undocumented = 0, jams = 0;
  for (unsigned op = 0; op < 256; op++) {
    const data_t code[3] = { static_cast<data_t>(op), 0x10, 0x10 };
    const Disassembly d = disassemble(0xc000, code, 3);
    undocumented += d.undocumented;
    const bool jam = strcmp(d.text, "JAM") == 0;
    jams += jam;
    const Kind kind = Mos6510::decode(static_cast<data_t>(op)).kind;
    if (jam || kind == Kind::Branch || kind == Kind::Jump || kind == Kind::Jsr || kind == Kind::Rts ||
        kind == Kind::Rti || kind == Kind::Brk) continue;
    Rig r;
    r.load(0xc000, Bytes(code, code + 3));
    r.step();
    US_CHECK_EQ_U(r.m.cpu().pc(), 0xc000u + d.length, d.text);
  }
  US_CHECK_EQ_U(undocumented, 105u, "opcodes that are not documented");
  US_CHECK_EQ_U(jams, 12u, "of them halt");

  const data_t block[] = { 0xa9, 0x00, 0x8d, 0x18, 0xd4, 0x60, 0x4c, 0x00 };
  Disassembly lines[8];
  US_CHECK_EQ_U(disassemble(0xfffe, block, sizeof(block), lines, 8), 5u, "instructions of a block");
  US_CHECK_EQ_U(lines[1].address, 0u, "addresses wrap");
  US_CHECK_EQ_STR(lines[1].text, "STA $D418", "second");
  US_CHECK_EQ_STR(lines[3].text, ".BYTE $4C", "cut off at the end");
  US_CHECK_EQ_U(disassemble(0, block, sizeof(block), lines, 2), 2u, "no more than asked for");
  US_CHECK_EQ_U(disassemble(0, nullptr, 0).length, 0u, "nothing to read");
  return 0;
}

/* ---- memory viewer ------------------------------------------------------ */

int test_peek(void)
{
  Rig r(0, 512);
  data_t block[0x1000];

  /* Banks */
  r.poke(0xa000, 0x11); r.poke(0xe000, 0x22); r.poke(0xd020, 0x33);
  r.m.mmu().write(0x0001, 0x37);
  r.m.mmu().write(0xd020, 0x05);
  const auto cpu = [&](addr_t a) { data_t v = 0; debug_copy(r.m, DebugMemory::Cpu, a, &v, 1); return v; };
  US_CHECK_EQ_U(cpu(0xe000), r.m.mmu().read(0xe000), "KERNAL");
  US_CHECK_EQ_U(cpu(0xa000), r.m.mmu().read(0xa000), "BASIC");
  US_CHECK_EQ_U(cpu(0xd020), r.m.mmu().read(0xd020), "I/O");
  US_CHECK_EQ_U(cpu(0x0001), r.m.mmu().read(0x0001), "port");
  US_CHECK_EQ_U(cpu(0x0000), 0x2fu, "direction");
  r.m.mmu().write(0x0001, 0x34);
  US_CHECK(cpu(0xa000) == 0x11 && cpu(0xe000) == 0x22 && cpu(0xd020) == 0x33, "all RAM");
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Io, 0xd020, block, 1), 1u, "I/O while banked out");
  US_CHECK_EQ_U(block[0] & 15, 5u, "border color");
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Ram, 0xd020, block, 1), 1u, "RAM below");
  US_CHECK_EQ_U(block[0], 0x33u, "its byte");
  r.m.mmu().write(0x0001, 0x35);

  /* Ends */
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Cpu, 0xfff0, block, 256), 16u, "cut at $ffff");
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Kernal, 0xdfff, block, 1), 0u, "not KERNAL");
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Kernal, 0xe000, block, 0x1000), 0x1000u, "KERNAL block");
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Drive, 0, block, 1), 0u, "no drive");
  r.m.reu()->ram()[0x7ffff] = 0x99;
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Reu, 0x7fffe, block, 16), 2u, "end of the RAM expansion");
  US_CHECK_EQ_U(block[1], 0x99u, "last byte");
  US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Reu, 0x80000, block, 1), 0u, "behind it");

  /* No flag goes away, no SID is asked */
  r.m.cia1().io_write(0xdc04, 50); r.m.cia1().io_write(0xdc05, 0); r.m.cia1().io_write(0xdc0e, 0x11);
  r.m.mmu().write(0xdc08, 0);  /* TOD runs */
  r.m.mmu().read(0xdc0b);      /* and is latched */
  const Bytes image = { 0xa9, 0x01, 0x8d, 0x02, 0xdf, 0xea };
  r.load(0xc000, image);
  r.m.mmu().write(0xdf07, 4); r.m.mmu().write(0xdf08, 0);
  r.m.mmu().write(0xdf02, 0x00); r.m.mmu().write(0xdf03, 0x20);
  r.m.mmu().write(0xdf01, 0x90);
  r.m.run(200);
  const unsigned reads = r.sid.reads;
  for (int pass = 0; pass < 3; pass++) {
    US_CHECK_EQ_U(debug_copy(r.m, DebugMemory::Io, 0xd000, block, 0x1000), 0x1000u, "whole block");
    US_CHECK_EQ_U(block[0xc0d] & 0x01, 1u, "timer flag stays");
    US_CHECK_EQ_U(block[0xf00] & 0x40, 0x40u, "end of transfer stays");
  }
  US_CHECK_EQ_U(r.sid.reads, reads, "no read reached the SID output");
  US_CHECK_EQ_U(block[0xe00], r.m.mmu().read(0xde00), "open bus");
  US_CHECK_EQ_U(block[0x012], r.m.mmu().read(0xd012), "raster line");
  US_CHECK_EQ_U(block[0xd04], r.m.mmu().read(0xdd04), "timer");
  US_CHECK_EQ_U(block[0xc0b], r.m.cia1().peek(0x0b), "latched hour");
  US_CHECK_EQ_U(r.m.mmu().read(0xdc0d) & 1, 1u, "CPU gets the flag");
  US_CHECK_EQ_U(r.m.mmu().read(0xdc0d) & 1, 0u, "once");
  US_CHECK_EQ_U(r.m.mmu().read(0xdf00) & 0x40, 0x40u, "status too");
  US_CHECK_EQ_U(r.m.mmu().read(0xdf00) & 0x40, 0u, "once as well");
  r.m.run(100);
  debug_copy(r.m, DebugMemory::Io, 0xd000, block, 0x1000);
  for (const addr_t a : { 0xd011, 0xd016, 0xd018, 0xd019, 0xd01a, 0xd021, 0xd02f, 0xdc00, 0xdc01, 0xdc02, 0xdc04, 0xdc05, 0xdc0e,
                          0xdd00, 0xdd0f, 0xdf01, 0xdf02, 0xdf07, 0xdf20, 0xd800 }) {
    US_CHECK(block[a - 0xd000] == r.m.mmu().read(a), "$%04x reads $%02x, viewer $%02x", a, r.m.mmu().read(a), block[a - 0xd000]);
  }
  return 0;
}

int test_peek_uci(void)
{
  Rig r;
  UciConfig c;
  c.on = true;
  US_CHECK(r.m.set_uci(c), "command interface");
  /* Identify DOS */
  r.m.mmu().write(0xdf1d, 0x01); r.m.mmu().write(0xdf1d, 0x01); r.m.mmu().write(0xdf1c, 0x01);
  for (int i = 0; i < 2000 && (r.m.mmu().read(0xdf1c) & 0x80) == 0; i++) {
    r.m.run(1000);
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
  data_t a[4], b[4];
  debug_copy(r.m, DebugMemory::Io, 0xdf1c, a, 4);
  debug_copy(r.m, DebugMemory::Io, 0xdf1c, b, 4);
  US_CHECK(memcmp(a, b, 4) == 0 && (a[0] & 0x80) != 0, "reply stays in place, state $%02x", a[0]);
  US_CHECK_EQ_U(r.m.mmu().read(0xdf1e), a[2], "first byte of the reply");
  debug_copy(r.m, DebugMemory::Io, 0xdf1c, b, 4);
  US_CHECK(b[2] != a[2], "CPU moved on: $%02x", b[2]);
  return 0;
}

int test_inspect(void)
{
  Rig r(20, 256);
  r.m.sid().config().count = 2;
  r.m.sid().config().base[1] = 0xd420;
  for (const auto & w : std::initializer_list<std::pair<addr_t, data_t>>{
         { 0xd400, 0x12 }, { 0xd404, 0x41 }, { 0xd418, 0x0f }, { 0xd421, 0x77 }, { 0xd012, 0x80 }, { 0xd011, 0x8b },
         { 0xdc04, 0x34 }, { 0xdc05, 0x12 }, { 0xdc0d, 0x81 }, { 0xdc0e, 0x11 }, { 0xdd06, 0x78 }, { 0xdd07, 0x56 } }) {
    r.m.mmu().write(w.first, w.second);
  }
  r.m.run(100);
  r.m.finish_instruction();
  r.m.cpu().jump(0xc000);
  r.load(0xc000, { 0xa2, 0x05, 0xa0, 0x06, 0xa9, 0x80 });
  r.d.go(DebugRun::ToAddress, 0xc006);
  US_CHECK(r.run(), "stops");
  DebugSnapshot s;
  debug_inspect(r.m, s);
  US_CHECK(s.cpu.pc == 0xc006 && s.cpu.a == 0x80 && s.cpu.x == 5 && s.cpu.y == 6 && !s.cpu.running, "CPU");
  US_CHECK((s.cpu.p & 0x80) != 0 && (s.cpu.p & 0x02) == 0, "flags $%02x", s.cpu.p);
  US_CHECK_EQ_U(s.cycle, r.m.cycles(), "cycle");
  US_CHECK_EQ_U(s.turbo_mhz, 20u, "turbo");
  US_CHECK(s.sids == 2 && s.sid[1].base == 0xd420, "SID layout");
  US_CHECK(s.sid[0].regs[0] == 0x12 && s.sid[0].regs[4] == 0x41 && s.sid[0].regs[0x18] == 0x0f && s.sid[1].regs[1] == 0x77, "SID registers");
  US_CHECK_EQ_U(s.vic.raster_irq, 0x180u, "raster compare");
  US_CHECK(s.cia[0].latch_a == 0x1234 && s.cia[0].timer_a < 0x1234 && s.cia[0].timer_a > 0x1180, "timer A $%04x", s.cia[0].timer_a);
  US_CHECK(s.cia[1].latch_b == 0x5678 && s.cia[0].irq_mask == 0x01, "latch B, mask");
  US_CHECK(s.port == (r.m.mmu().read(1)) && s.port_direction == 0x2f && s.reu_kb == 256 && s.ba && !s.dma, "rest");

  /* Position: same between cycles as inside one */
  Rig p;
  for (int i = 0; i < 20000; i++) {
    p.d.go(DebugRun::Step);
    p.run();
    DebugSnapshot a;
    debug_inspect(p.m, a);
    const uint32_t line = a.raster * 63u + a.raster_cycle - 1u;
    if (i > 0 && a.cycle % (312 * 63) != (line + 0u) % (312 * 63)) {
      US_CHECK(false, "cycle %llu in line %u cycle %u", static_cast<unsigned long long>(a.cycle), a.raster, a.raster_cycle);
      break;
    }
  }
  return 0;
}

/* ---- breakpoints -------------------------------------------------------- */

int test_execute(void)
{
  for (const unsigned mhz : { 0u, 1u, 8u, 64u }) {
    Rig r(mhz);
    /* c000 ldx #0, inx, stx $d400, inc $c100, jmp $c002 */
    r.load(0xc000, { 0xa2, 0x00, 0xe8, 0x8e, 0x00, 0xd4, 0xee, 0x00, 0xc1, 0x4c, 0x02, 0xc0 });
    r.poke(0xc100, 0);
    const uint32_t id = r.d.add(at(DebugBreak::Execute, 0xc006));
    US_CHECK(id != 0 && r.d.armed(), "added");
    for (unsigned n = 1; n <= 300; n++) {
      if (!r.run() || r.m.cpu().pc() != 0xc006 || r.m.cpu().x() != (n & 0xff) || r.peek(0xc100) != ((n - 1) & 0xff)) {
        US_CHECK(false, "%u MHz stop %u: pc $%04x x %u count %u", mhz, n, r.m.cpu().pc(), r.m.cpu().x(), r.peek(0xc100));
        break;
      }
      r.d.go(DebugRun::Continue);
    }
    const DebugStop & s = r.d.stop();
    US_CHECK(s.reason == DebugReason::Breakpoint && s.breakpoint == id && s.kind == DebugBreak::Execute && s.pc == 0xc006, "report");
    US_CHECK_EQ_U(r.d.breakpoints()[0].hits, 300u, "hits");
    US_CHECK_EQ_U(r.sid.events.size(), 300u, "one write each");

    US_CHECK(r.d.enable(id, false), "off");
    r.d.go(DebugRun::Continue);
    US_CHECK(!r.d.armed() && !r.run(5000), "runs on");
    US_CHECK(r.d.enable(id, true) && r.run(), "on again");
    US_CHECK(r.d.change(id, at(DebugBreak::Execute, 0xc008, 0xc009)), "moved to a range");
    r.d.go(DebugRun::Continue);
    US_CHECK(r.run() && r.m.cpu().pc() == 0xc009 && r.d.breakpoints()[0].hits == 1, "stops there");
    US_CHECK(r.d.remove(id) && !r.d.remove(id) && !r.d.enable(id, true), "gone");
    r.d.go(DebugRun::Continue);
    US_CHECK(!r.run(5000), "no stop without one");
  }
  return 0;
}

int test_memory_breakpoints(void)
{
  /* Accesses of single instructions with X 5, Y 6, A $c3, SP $f0. Operand bytes and dummies do not count */
  struct Access { addr_t addr; bool write; int value; };
  struct Case { const char * name; Bytes code; std::vector<Access> accesses; };
  const Case cases[] = {
    { "nop", { 0xea }, {} },
    { "lda #", { 0xa9, 0x01 }, {} },
    { "lda zp", { 0xa5, 0x20 }, { { 0x20, false, 0x20 } } },
    { "lda zp,x", { 0xb5, 0x20 }, { { 0x25, false, 0x25 } } },
    { "lda abs", { 0xad, 0x34, 0x12 }, { { 0x1234, false, 0x34 } } },
    { "lda abs,x", { 0xbd, 0x34, 0x12 }, { { 0x1239, false, 0x39 } } },
    { "lda abs,x crossed", { 0xbd, 0xfe, 0x12 }, { { 0x1303, false, 0x03 } } },
    { "lda (zp),y", { 0xb1, 0x30 }, { { 0x30, false, 0x00 }, { 0x31, false, 0x20 }, { 0x2006, false, 0x06 } } },
    { "lda (zp,x)", { 0xa1, 0x2b }, { { 0x30, false, 0x00 }, { 0x31, false, 0x20 }, { 0x2000, false, 0x00 } } },
    { "sta abs,x", { 0x9d, 0x34, 0x12 }, { { 0x1239, true, 0xc3 } } },
    { "sta (zp),y", { 0x91, 0x30 }, { { 0x30, false, 0x00 }, { 0x31, false, 0x20 }, { 0x2006, true, 0xc3 } } },
    { "sax abs", { 0x8f, 0x34, 0x12 }, { { 0x1234, true, 0x01 } } },
    { "inc abs", { 0xee, 0x34, 0x12 }, { { 0x1234, false, 0x34 }, { 0x1234, true, 0x35 } } },
    { "shx crossed", { 0x9e, 0xfe, 0x12 }, { { 0x0104, true, 0x01 } } },
    { "tas", { 0x9b, 0x00, 0x12 }, { { 0x1206, true, 0x01 } } },
    { "jsr", { 0x20, 0x00, 0xc1 }, { { 0x01f0, true, 0xc0 }, { 0x01ef, true, 0x02 } } },
    { "rts", { 0x60 }, { { 0x01f1, false, 0xf1 }, { 0x01f2, false, 0xf2 } } },
    { "pha", { 0x48 }, { { 0x01f0, true, 0xc3 } } },
    { "pla", { 0x68 }, { { 0x01f1, false, 0xf1 } } },
    { "jmp ()", { 0x6c, 0xff, 0x12 }, { { 0x12ff, false, 0xff }, { 0x1200, false, 0x00 } } },
    { "bne", { 0xd0, 0x10 }, {} },
  };
  for (const unsigned mhz : { 0u, 64u }) {
    for (const Case & c : cases) {
      for (size_t n = 0; n <= c.accesses.size(); n++) {
        Rig r(mhz);
        for (unsigned a = 0x20; a < 0xc000; a++) r.poke(static_cast<addr_t>(a), static_cast<data_t>(a));
        r.poke(0x30, 0x00); r.poke(0x31, 0x20);
        r.load(0xc000, c.code);
        r.m.cpu().a(0xc3); r.m.cpu().x(5); r.m.cpu().y(6); r.m.cpu().sp(0xf0); r.m.cpu().p(0x24);
        if (n < c.accesses.size()) {
          /* Each access by a breakpoint of its own */
          const Access & a = c.accesses[n];
          const uint32_t id = r.d.add(when(a.write ? DebugBreak::Write : DebugBreak::Read, a.addr, DebugCompare::Equal,
                                           static_cast<data_t>(a.value)));
          r.d.add(at(a.write ? DebugBreak::Read : DebugBreak::Write, 0xcf00));
          US_CHECK(r.run(40), "%s, access %u", c.name, static_cast<unsigned>(n));
          const DebugStop & s = r.d.stop();
          US_CHECK(s.breakpoint == id && s.address == a.addr && s.value == a.value && s.from == 0xc000 && !s.dma,
                   "%s: $%04x $%02x from $%04x", c.name, s.address, s.value, s.from);
          US_CHECK(s.kind == (a.write ? DebugBreak::Write : DebugBreak::Read) && r.m.cpu().instruction_done(), "%s: kind", c.name);
          US_CHECK_EQ_U(r.d.breakpoints()[0].hits, 1u, c.name);
          continue;
        }
        /* All of them by one, stop comes behind the instruction */
        r.d.add(at(DebugBreak::Access, 0x0000, 0xffff));
        r.d.go(DebugRun::Step);
        US_CHECK(r.run(40), "%s", c.name);
        US_CHECK_EQ_U(r.d.breakpoints()[0].hits, c.accesses.size(), c.name);
        US_CHECK(r.d.stop().reason == (c.accesses.empty() ? DebugReason::Done : DebugReason::Breakpoint), "%s: reason", c.name);
      }
    }

    /* Conditions, I/O */
    Rig r(mhz);
    /* c000 ldx #0, inx, stx $d020, lda $d020, jmp $c002 */
    r.load(0xc000, { 0xa2, 0x00, 0xe8, 0x8e, 0x20, 0xd0, 0xad, 0x20, 0xd0, 0x4c, 0x02, 0xc0 });
    const uint32_t id = r.d.add(when(DebugBreak::Write, 0xd020, DebugCompare::Equal, 0x30, 0xf0));
    US_CHECK(r.run() && r.m.cpu().x() == 0x30 && r.m.cpu().pc() == 0xc006, "high nibble 3: %u at $%04x", r.m.cpu().x(), r.m.cpu().pc());
    r.d.change(id, when(DebugBreak::Write, 0xd020, DebugCompare::Greater, 0x80));
    r.d.go(DebugRun::Continue);
    US_CHECK(r.run() && r.m.cpu().x() == 0x81, "greater: %u", r.m.cpu().x());
    r.d.change(id, when(DebugBreak::Write, 0xd020, DebugCompare::Less, 0x02));
    r.d.go(DebugRun::Continue);
    US_CHECK(r.run() && r.m.cpu().x() == 0x00, "less: %u", r.m.cpu().x());
    r.d.change(id, when(DebugBreak::Read, 0xd020, DebugCompare::NotEqual, 0xf0, 0xf0));
    r.d.go(DebugRun::Continue);
    US_CHECK(!r.run(20000), "upper bits of a color are set");
    US_CHECK_EQ_U(r.d.add(at(DebugBreak::Raster, 312)), 0u, "no such line");
  }
  return 0;
}

int test_raster_and_interrupts(void)
{
  for (const unsigned mhz : { 0u, 32u }) {
    Rig r(mhz);
    const uint32_t id = r.d.add(at(DebugBreak::Raster, 100));
    r.load(0xc000, { 0x4c, 0x00, 0xc0 });
    cycle_t last = 0;
    for (int i = 0; i < 4; i++) {
      US_CHECK(r.run(), "line comes");
      DebugSnapshot s;
      debug_inspect(r.m, s);
      US_CHECK(s.raster == 100 && s.raster_cycle <= 4, "line %u cycle %u", s.raster, s.raster_cycle);
      if (i > 0) US_CHECK(s.cycle - last > 19650 && s.cycle - last < 19662, "once a frame: %llu", static_cast<unsigned long long>(s.cycle - last));
      last = s.cycle;
      r.d.go(DebugRun::Continue);
    }
    US_CHECK(r.d.stop().kind == DebugBreak::Raster && r.d.stop().breakpoint == id, "report");
    r.d.clear();
    for (const uint16_t line : { 311, 0, 7, 7 }) {
      US_CHECK(r.step(DebugRun::ToRaster, line) && r.m.vic().raster() == line, "to line %u: %u", line, r.m.vic().raster());
    }
    const uint64_t frames = r.m.vic().frames();
    US_CHECK(r.step(DebugRun::Frame) && r.m.vic().raster() == 0 && r.m.vic().frames() == frames + 1, "frame");
    US_CHECK(r.step(DebugRun::Frame) && r.m.vic().frames() == frames + 2, "and one more");

    /* Timer: IRQ at $c200, NMI at $c300 */
    r.load(0xc000, { 0x58, 0xea, 0xea, 0x4c, 0x01, 0xc0 });
    r.load(0xc200, { 0xad, 0x0d, 0xdc, 0x40 });
    r.load(0xc300, { 0xad, 0x0d, 0xdd, 0x40 });
    r.poke(0xfffe, 0x00); r.poke(0xffff, 0xc2); r.poke(0xfffa, 0x00); r.poke(0xfffb, 0xc3);
    r.go(0xc000);
    r.d.restart();
    for (const addr_t cia : { 0xdc00, 0xdd00 }) {
      r.m.mmu().write(static_cast<addr_t>(cia + 4), 0xe8); r.m.mmu().write(static_cast<addr_t>(cia + 5), 0x03);
      r.m.mmu().write(static_cast<addr_t>(cia + 13), 0x81); r.m.mmu().write(static_cast<addr_t>(cia + 14), 0x11);
      r.m.run(300);
    }
    const uint32_t irq = r.d.add(at(DebugBreak::Irq, 0)), nmi = r.d.add(at(DebugBreak::Nmi, 0));
    for (int i = 0; i < 6; i++) {
      US_CHECK(r.run(), "interrupt %d", i);
      const DebugStop & s = r.d.stop();
      const bool is_nmi = s.kind == DebugBreak::Nmi;
      US_CHECK(s.breakpoint == (is_nmi ? nmi : irq) && s.pc == (is_nmi ? 0xc300 : 0xc200), "%s at $%04x", is_nmi ? "NMI" : "IRQ", s.pc);
      US_CHECK(s.from >= 0xc000 && s.from <= 0xc003, "came from $%04x", s.from);
      r.d.go(DebugRun::Continue);
    }
    US_CHECK(r.d.breakpoints()[0].hits == 3 && r.d.breakpoints()[1].hits == 3, "three each");

    /* Steps around an interrupt */
    r.d.clear();
    r.d.add(at(DebugBreak::Execute, 0xc200));
    US_CHECK(r.run() && r.step() && r.m.cpu().pc() == 0xc203, "into the handler");
    US_CHECK(r.step(DebugRun::StepOut) && r.m.cpu().pc() >= 0xc001 && r.m.cpu().pc() <= 0xc003, "and out of it");
    r.d.clear();
    bool inside = false;
    for (int i = 0; i < 3000; i++) {
      r.step(DebugRun::StepOver);
      inside = inside || r.m.cpu().pc() < 0xc001 || r.m.cpu().pc() > 0xc003;
    }
    US_CHECK(!inside, "step over never shows a handler");
    for (int i = 0; i < 100000 && !inside; i++) {
      r.step();
      inside = r.m.cpu().pc() == 0xc200;
    }
    US_CHECK(inside, "a step does");
  }
  return 0;
}

int test_steps(void)
{
  for (const unsigned mhz : { 0u, 4u, 64u }) {
    Rig r(mhz);
    /* c000 jsr $c100, lda #1, jam / c100 jsr $c200, rts / c200 pha, pla, rts */
    r.load(0xc000, { 0x20, 0x00, 0xc1, 0xa9, 0x01, 0x02 });
    r.load(0xc100, { 0x20, 0x00, 0xc2, 0x60 });
    r.load(0xc200, { 0x48, 0x68, 0x60 });
    r.d.break_now();
    US_CHECK(r.run() && r.d.stop().reason == DebugReason::Break && r.m.cpu().pc() == 0xc000, "stop at once");
    for (const addr_t pc : { 0xc100, 0xc200, 0xc201, 0xc202, 0xc103, 0xc003, 0xc005 }) {
      US_CHECK(r.step() && r.m.cpu().pc() == pc, "step to $%04x, not $%04x", pc, r.m.cpu().pc());
      US_CHECK(r.d.stop().reason == DebugReason::Done, "done");
    }
    US_CHECK(r.step() && r.d.stop().reason == DebugReason::Jam && r.m.cpu().jammed(), "JAM ends a step");
    US_CHECK(r.step(DebugRun::ToAddress, 0xc000) && r.d.stop().reason == DebugReason::Jam, "and a run");
    r.d.go(DebugRun::Continue);
    US_CHECK(!r.run(1000), "stands still");
    r.d.break_now();
    US_CHECK(r.run(1000) && r.d.stop().reason == DebugReason::Break, "can be stopped");

    r.m.cpu().jump(0xc000);
    US_CHECK(r.step(DebugRun::StepOver) && r.m.cpu().pc() == 0xc003, "over: $%04x", r.m.cpu().pc());
    r.m.cpu().jump(0xc000);
    US_CHECK(r.step() && r.step() && r.step() && r.m.cpu().pc() == 0xc201, "two levels down, a byte on the stack");
    US_CHECK(r.step() && r.step(DebugRun::StepOut) && r.m.cpu().pc() == 0xc103, "out: $%04x", r.m.cpu().pc());
    US_CHECK(r.step(DebugRun::StepOut) && r.m.cpu().pc() == 0xc003, "out again");
    r.m.cpu().jump(0xc000);
    US_CHECK(r.step(DebugRun::ToAddress, 0xc202) && r.m.cpu().pc() == 0xc202 && r.d.stop().reason == DebugReason::Done, "to an address");

    /* A breakpoint on the way counts first */
    r.m.cpu().jump(0xc000);
    const uint32_t id = r.d.add(at(DebugBreak::Execute, 0xc200));
    US_CHECK(r.step(DebugRun::StepOver) && r.d.stop().breakpoint == id && r.m.cpu().pc() == 0xc200, "breakpoint inside");
    r.d.go(DebugRun::Continue);
    US_CHECK(!r.run(2000), "step over is forgotten");
  }

  /* Recursion: step over comes back on the same level */
  Rig r;
  r.load(0xc000, { 0xa2, 0x03, 0x20, 0x05, 0xc0, 0xca, 0xf0, 0x03, 0x20, 0x05, 0xc0, 0x60 });
  r.d.go(DebugRun::ToAddress, 0xc008);
  US_CHECK(r.run() && r.m.cpu().x() == 2, "first level");
  const data_t sp = r.m.cpu().sp();
  US_CHECK(r.step(DebugRun::StepOver) && r.m.cpu().pc() == 0xc00b && r.m.cpu().sp() == sp && r.m.cpu().x() == 0, "all levels done");
  return 0;
}

int test_reu(void)
{
  for (const unsigned mhz : { 0u, 48u }) {
    Rig r(mhz, 512);
    /* c000 lda #$91, sta $df01, inc $c100, jmp * */
    r.load(0xc000, { 0xa9, 0x91, 0x8d, 0x01, 0xdf, 0xee, 0x00, 0xc1, 0x4c, 0x08, 0xc0 });
    const auto setup = [&](uint16_t len) {
      r.m.cpu().jump(0xc000);
      const data_t regs[] = { 0x00, 0x20, 0x00, 0x00, 0x00, static_cast<data_t>(len), static_cast<data_t>(len >> 8) };
      for (uint8_t i = 0; i < sizeof(regs); i++) r.m.mmu().write(static_cast<addr_t>(0xdf02 + i), regs[i]);
    };
    for (unsigned i = 0; i < 0x1000; i++) r.m.reu()->ram()[i] = static_cast<data_t>(i * 7);
    r.d.break_now();
    r.run();

    setup(0x1000);
    const uint32_t x = r.d.add(at(DebugBreak::Execute, 0xc005));
    r.d.go(DebugRun::Continue);
    US_CHECK(r.run() && r.m.cpu().pc() == 0xc005 && r.peek(0x2fff) == static_cast<data_t>(0xfff * 7), "stops behind the transfer");
    US_CHECK(!r.m.reu()->active(), "which is over");
    r.d.remove(x);

    setup(0x1000);
    for (unsigned i = 0; i < 0x1000; i++) r.poke(static_cast<addr_t>(0x2000 + i), 0);
    const uint32_t w = r.d.add(at(DebugBreak::Write, 0x2100));
    r.d.go(DebugRun::Continue);
    US_CHECK(r.run() && r.d.stop().dma && r.d.stop().address == 0x2100 && r.d.stop().value == 0x00, "write by the transfer");
    US_CHECK(r.peek(0x2100) == static_cast<data_t>(0x100 * 7) && r.peek(0x20ff) != 0 && r.peek(0x2101) == 0, "stops right there");
    US_CHECK(r.m.reu()->active() && r.d.stop().from == 0xc002, "transfer goes on later");
    DebugSnapshot s;
    debug_inspect(r.m, s);
    US_CHECK(s.dma, "seen in a snapshot");
    US_CHECK(r.step() && r.m.cpu().pc() == 0xc005 && !r.m.reu()->active() && r.peek(0x2fff) != 0, "a step ends it");
    US_CHECK(r.step() && r.m.cpu().pc() == 0xc008, "and the CPU goes on");
    r.d.remove(w);

    setup(0x4000);
    r.d.go(DebugRun::Continue);
    r.m.run_until(r.m.cycles() + 2000);
    r.d.break_now();
    US_CHECK(r.run(10) && r.m.reu()->active(), "stop inside a transfer");
    r.d.go(DebugRun::Continue);
    r.run(30000);
    US_CHECK(!r.m.reu()->active(), "rest of it runs");
  }
  return 0;
}

/** @brief Program with everything that has timing: SID writes, IRQ, raster, transfers, screen on */
void busy_program(Rig & r)
{
  r.load(0xc000, {
    0x78, 0xa9, 0x7f, 0x8d, 0x0d, 0xdc, 0xa9, 0x1b, 0x8d, 0x11, 0xd0,  /* sei, CIA off, screen on */
    0xa9, 0x40, 0x8d, 0x12, 0xd0, 0xa9, 0x01, 0x8d, 0x1a, 0xd0, 0x58,  /* raster IRQ in line $40, cli */
    0xe8, 0x8e, 0x00, 0xd4, 0x20, 0x80, 0xc0,                          /* c016 inx, stx $d400, jsr $c080 */
    0xfe, 0x00, 0x30, 0x8a, 0xd0, 0xf3,                                /* c01d inc $3000,x, txa, bne $c016 */
    0xad, 0x12, 0xd0, 0x8d, 0x01, 0xd4,                                /* c023 lda $d012, sta $d401 */
    0xa9, 0x90, 0x8d, 0x01, 0xdf, 0x4c, 0x16, 0xc0,                    /* c029 lda #$90, sta $df01, jmp $c016 */
  });
  r.load(0xc080, { 0xa0, 0x04, 0x88, 0xd0, 0xfd, 0xee, 0x02, 0xd4, 0x60 });
  r.load(0xc200, { 0x48, 0xee, 0x18, 0xd4, 0xad, 0x04, 0xdc, 0x8d, 0x19, 0xd0, 0x68, 0x40 });
  r.poke(0xfffe, 0x00); r.poke(0xffff, 0xc2);
  const data_t regs[] = { 0x00, 0x30, 0x00, 0x00, 0x00, 0x80, 0x01 };
  for (uint8_t i = 0; i < sizeof(regs); i++) r.m.mmu().write(static_cast<addr_t>(0xdf02 + i), regs[i]);
}

/** @brief Stops leave no trace: SID writes, memory, registers and cycle are those of a free run */
int test_no_trace(void)
{
  constexpr cycle_t kCycles = 120000;
  for (const unsigned mhz : { 0u, 1u, 2u, 14u, 64u }) {
    Rig plain(mhz, 256);
    busy_program(plain);
    const cycle_t end = plain.m.cycles() + kCycles;
    plain.m.run(kCycles);
    US_CHECK(plain.sid.events.size() > 100, "%u MHz: %u writes", mhz, static_cast<unsigned>(plain.sid.events.size()));

    for (int kind = 0; kind < 6; kind++) {
      Rig r(mhz, 256);
      busy_program(r);
      static const char * const names[] = { "steps", "address", "memory", "raster", "mixed runs", "armed, no stop" };
      switch (kind) {
        case 1: r.d.add(at(DebugBreak::Execute, 0xc016)); break;
        case 2: r.d.add(at(DebugBreak::Access, 0x3000, 0x30ff)); break;
        case 3: r.d.add(at(DebugBreak::Raster, 0x40)); r.d.add(at(DebugBreak::Irq, 0)); break;
        case 5: r.d.add(at(DebugBreak::Execute, 0x4000)); r.d.add(at(DebugBreak::Access, 0x4000)); break;
        default: break;
      }
      uint32_t stops = 0;
      Bytes io(0x1000);
      while (r.m.cycles() < end) {
        if (kind == 0) r.d.go(DebugRun::Step);
        if (kind == 4) {
          const DebugRun how[] = { DebugRun::Step, DebugRun::StepOver, DebugRun::ToAddress, DebugRun::ToRaster };
          r.d.go(how[stops % 4], static_cast<uint16_t>(stops % 4 == 2 ? 0xc083 : stops % 312));
        }
        if (!r.m.run_until(end)) {
          ++stops;
          /* Looking changes nothing either */
          if (stops % 64 == 0) {
            DebugSnapshot s;
            debug_inspect(r.m, s);
            debug_copy(r.m, DebugMemory::Io, 0xd000, io.data(), io.size());
          }
          if (kind != 0 && kind != 4) r.d.go(DebugRun::Continue);
        }
      }
      US_CHECK(kind == 5 ? stops == 0 : stops > 3, "%u MHz %s: %u stops", mhz, names[kind], stops);
      US_CHECK(r.sid.events == plain.sid.events, "%u MHz %s: same SID writes at the same cycles", mhz, names[kind]);
      US_CHECK_EQ_U(r.m.cycles(), end, names[kind]);
      US_CHECK_EQ_U(r.m.cpu().pc(), plain.m.cpu().pc(), names[kind]);
      bool same = true;
      for (unsigned a = 2; a < 0x10000; a++) same = same && r.peek(static_cast<addr_t>(a)) == plain.peek(static_cast<addr_t>(a));
      US_CHECK(same, "%u MHz %s: same memory", mhz, names[kind]);
    }
  }
  return 0;
}

int test_writes(void)
{
  Rig r(0, 256);
  r.load(0xc000, { 0xee, 0x00, 0xc1, 0x4c, 0x00, 0xc0 });
  r.m.run(3);
  US_CHECK(!r.m.cpu().instruction_done(), "inside an instruction");
  US_CHECK(r.m.finish_instruction() && r.m.cpu().instruction_done() && !r.d.stopped(), "at its end");
  const size_t before = r.sid.events.size();
  r.m.run(1000);
  r.m.finish_instruction();
  r.m.debug_write(0xd418, 0x0a);
  US_CHECK(r.sid.events.size() == before + 1 && r.sid.events.back().value == 0x0a, "SID write goes out");
  US_CHECK_EQ_U(r.sid.events.back().cycle, r.m.cycles(), "at this cycle");
  US_CHECK(r.sid.events.back().sum + 0u == r.sid.sum, "with the time since the last one");
  r.m.debug_write(0xe000, 0x44);
  US_CHECK_EQ_U(r.peek(0xe000), 0x44u, "RAM below ROM");
  r.m.debug_write(0x0001, 0x34);
  r.m.debug_write(0xd418, 0x55);
  US_CHECK(r.peek(0xd418) == 0x55 && r.sid.events.size() == before + 1, "banked out: RAM");
  r.m.debug_write_io(0xd418, 0x0c);
  US_CHECK_EQ_U(r.sid.events.size(), before + 2, "I/O by name");
  return 0;
}

/* ---- Session ------------------------------------------------------------ */

/** @brief Output that records writes with their cycle and what the session asks of it */
class LogSink final : public SessionSink
{
  public:
    explicit LogSink(bool paced = false) : paced_(paced) {}
    const char * name(void) const override { return "log"; }
    SidBackend & backend(void) override { return log; }
    bool attach(Machine & machine) override
    {
      log.m = &machine;
      machine.sid().config().access_overhead = 0;
      machine.set_sid_backend(log);
      return true;
    }
    bool prepare(Machine &, const SidFile *) override { return true; }
    bool frame_done(const std::atomic<bool> & stopping) override
    {
      while (stuck && !stopping) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      ++frames;
      return true;
    }
    bool wall_clock(void) const override { return paced_; }
    void silence(Machine &) override { ++silenced; quiet = true; }
    void restore(Machine &) override { ++restored; quiet = false; }
    void paused(bool on) override { held = on; }

    Recorder log;
    std::atomic<int> frames{0}, silenced{0}, restored{0};
    std::atomic<bool> quiet{false}, held{false}, stuck{false};

  private:
    bool paced_;
};

bool wait_for(const std::function<bool(void)> & done, int timeout_ms = 10000)
{
  for (int t = 0; t < timeout_ms; t++) {
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return done();
}

struct Desk {
  Session s;
  LogSink * sink;

  explicit Desk(bool paced = false) : sink(new LogSink(paced))
  {
    s.set_sink(std::unique_ptr<SessionSink>(sink));
    SessionOptions o;
    o.default_song_ms = 0;
    s.set_options(o);
  }
  uint32_t stops(void) { return s.status().debug_stops; }
  bool stopped(uint32_t before)
  {
    return wait_for([&]() { const SessionStatus st = s.status(); return st.debug_stopped && st.debug_stops > before; });
  }
  bool run(DebugRun how, uint16_t where = 0)
  {
    const uint32_t before = stops();
    s.debug_run(how, where);
    return stopped(before);
  }
  bool stop(void)
  {
    const uint32_t before = stops();
    s.debug_break();
    return stopped(before);
  }
  DebugSnapshot look(void)
  {
    DebugSnapshot x;
    s.debug_read(&x);
    return x;
  }
  /** Writes of the program: start-up of the machine leaves one before them */
  std::vector<SidEvent> writes(void)
  {
    std::vector<SidEvent> w = sink->log.all();
    if (!w.empty()) w.erase(w.begin());
    return w;
  }
  bool load(const Bytes & file) { return s.load(file.data(), file.size()); }
};

/* $1000 sei, ldx #0, inx, stx $d400, jsr $1010, jmp $1003 / $1010 inc $02, lda $d012, rts */
const Bytes kProgram = { 0x00, 0x10, 0x78, 0xa2, 0x00, 0xe8, 0x8e, 0x00, 0xd4, 0x20, 0x10, 0x10, 0x4c, 0x03, 0x10,
                         0xea, 0xea, 0xea, 0xe6, 0x02, 0xad, 0x12, 0xd0, 0x60 };

/* Init $1000 lda #15, sta $d418, rts, play $1006 inc $d401, rts */
Bytes tune(void)
{
  Bytes f(0x7c, 0);
  memcpy(f.data(), "PSID", 4);
  f[0x05] = 2; f[0x07] = 0x7c; f[0x08] = 0x10; f[0x0a] = 0x10; f[0x0c] = 0x10; f[0x0d] = 0x06; f[0x0f] = 2; f[0x11] = 1;
  for (const data_t b : { 0xa9, 0x0f, 0x8d, 0x18, 0xd4, 0x60, 0xee, 0x01, 0xd4, 0x60 }) f.push_back(b);
  return f;
}

int test_session_program(void)
{
  Desk d;
  d.s.set_roms(nullptr, nullptr, nullptr);
  US_CHECK(d.load(kProgram), "program loads");
  const uint32_t id = d.s.debug_add(at(DebugBreak::Execute, 0x1007));
  US_CHECK(id != 0 && d.s.play() && d.stopped(0), "stops at a breakpoint from before play()");
  DebugSnapshot x = d.look();
  US_CHECK(x.stopped && x.cpu.pc == 0x1007 && x.stop.breakpoint == id && x.cpu.x == 1 && x.stop.reason == DebugReason::Breakpoint,
           "at $%04x", x.cpu.pc);
  US_CHECK(d.sink->quiet && d.sink->held && d.sink->silenced >= 1, "output is held");
  US_CHECK_EQ_U(d.writes().size(), 1u, "one SID write");
  US_CHECK(d.s.status().playing && !d.s.status().paused, "still a playing session");

  US_CHECK(d.run(DebugRun::Step) && d.look().cpu.pc == 0x1010, "step");
  US_CHECK(d.run(DebugRun::StepOut) && d.look().cpu.pc == 0x100a, "step out");
  US_CHECK(d.run(DebugRun::ToAddress, 0x1003) && d.look().cpu.pc == 0x1003, "to an address");
  US_CHECK(d.run(DebugRun::Step) && d.run(DebugRun::Step), "over the SID write");
  const std::vector<SidEvent> w = d.writes();
  US_CHECK_EQ_U(w.size(), 2u, "a step sends its write");
  if (w.size() == 2) US_CHECK_EQ_U(w[1].sum - w[0].sum, w[1].cycle - w[0].cycle, "with the cycles between them");
  US_CHECK(d.s.debug_enable(id, false) && d.run(DebugRun::StepOver) && d.look().cpu.pc == 0x100a, "step over");
  US_CHECK(d.run(DebugRun::ToRaster, 200) && d.look().raster == 200, "to a line");
  const uint64_t frames = d.s.status().frames;
  US_CHECK(d.run(DebugRun::Frame) && d.look().raster == 0 && d.s.status().frames == frames + 1, "to the following frame");
  US_CHECK(d.run(DebugRun::Frame) && d.look().raster == 0 && d.s.status().frames == frames + 2, "and one more");
  US_CHECK(d.sink->quiet && d.sink->restored == 0, "silent all along");

  /* Commands while stopped */
  d.s.pause(true);
  US_CHECK(wait_for([&]() { return d.s.status().paused; }), "pause()");
  d.s.pause(false);
  US_CHECK(wait_for([&]() { return !d.s.status().paused; }) && d.s.status().debug_stopped && d.sink->quiet, "is not a way out");
  d.s.set_mute(1, 0, true);
  US_CHECK(wait_for([&]() { return d.s.status().chip_mute == 1; }), "mute");
  d.s.set_mute(1, 0, false);
  d.s.pause(true);
  US_CHECK(d.run(DebugRun::Step) && !d.s.status().paused, "a step ends pause()");

  d.s.debug_run();
  US_CHECK(wait_for([&]() { return !d.s.status().debug_stopped && !d.sink->quiet && !d.sink->held; }), "runs on with sound");
  const int f = d.sink->frames;
  US_CHECK(wait_for([&]() { return d.sink->frames > f + 5; }), "frames go out");

  /* A run that finds nothing gets its sound back */
  US_CHECK(d.stop() && d.sink->quiet, "stop");
  const int restored = d.sink->restored;
  d.s.debug_run(DebugRun::ToAddress, 0x8000);
  US_CHECK(wait_for([&]() { return d.sink->restored > restored && !d.sink->quiet; }), "sound after two frames");
  US_CHECK(d.stop() && d.look().stop.reason == DebugReason::Break, "stop ends the run");

  /* Pause first, stop then */
  d.s.debug_run();
  d.s.pause(true);
  US_CHECK(wait_for([&]() { return d.s.status().paused; }), "paused");
  US_CHECK(d.stop() && !d.s.status().paused && d.sink->quiet, "stop from pause()");

  /* Ways out */
  d.s.stop();
  US_CHECK(!d.s.status().debug_stopped && !d.s.status().playing, "stop()");
  data_t byte = 0;
  US_CHECK(d.s.debug_read(DebugMemory::Ram, 0x1000, &byte, 1) == 1 && byte == 0x78, "memory stays readable");
  US_CHECK(d.s.play() && d.stop(), "again");
  US_CHECK(d.s.play() && !d.s.status().debug_stopped, "play() starts over");
  US_CHECK(d.stop() && d.load(tune()) && !d.s.status().debug_stopped, "load()");
  US_CHECK(d.s.play() && d.stop(), "a tune");
  d.sink = new LogSink();
  d.s.set_sink(std::unique_ptr<SessionSink>(d.sink));
  US_CHECK(!d.s.status().playing && !d.s.status().debug_stopped, "set_sink()");
  US_CHECK_EQ_U(d.s.debug_breakpoints().size(), 1u, "breakpoints stay");
  d.s.debug_clear();
  US_CHECK(d.s.debug_breakpoints().empty(), "until cleared");
  return 0;
}

int test_session_tune(void)
{
  Desk d;
  US_CHECK(d.load(tune()), "tune loads");
  const uint32_t init = d.s.debug_add(at(DebugBreak::Execute, 0x1000));
  const uint32_t play = d.s.debug_add(at(DebugBreak::Execute, 0x1006));
  US_CHECK(d.s.play() && d.stopped(0) && d.look().stop.breakpoint == init, "init");
  US_CHECK(d.run(DebugRun::Continue) && d.look().stop.breakpoint == play, "play");
  const uint64_t frames = d.s.status().frames;
  for (int i = 0; i < 5; i++) US_CHECK(d.run(DebugRun::Continue), "once a frame");
  US_CHECK_EQ_U(d.s.status().frames, frames + 5, "five frames");
  const std::vector<SidEvent> w = d.writes();
  bool ok = w.size() > 4;
  for (size_t i = 1; i < w.size(); i++) ok = ok && w[i].sum - w[i - 1].sum == w[i].cycle - w[i - 1].cycle;
  US_CHECK(ok, "deltas are the cycles between writes, stops or not");

  /* Song change starts and sounds, stops at init again */
  const uint32_t before = d.stops();
  d.s.next_subtune();
  US_CHECK(d.stopped(before) && d.s.status().song == 2 && d.look().stop.breakpoint == init, "following song");
  d.s.debug_clear();
  d.s.debug_run();
  US_CHECK(wait_for([&]() { return d.s.status().frames > frames + 20; }) && !d.sink->quiet, "plays");

  /* Seek: stop inside, sound is back at its end */
  d.s.debug_add(at(DebugBreak::Raster, 50));
  US_CHECK(wait_for([&]() { return d.s.status().debug_stopped; }), "stop");
  const int restored = d.sink->restored;
  const uint32_t stops = d.stops();
  d.s.seek(d.s.status().elapsed_ms + 60000);
  d.s.debug_run();
  US_CHECK(d.stopped(stops) && d.s.status().seeking && d.sink->restored == restored, "stop inside a seek");
  d.s.debug_clear();
  d.s.debug_run();
  US_CHECK(wait_for([&]() { return !d.s.status().seeking && d.sink->restored == restored + 1 && !d.sink->quiet; }), "seek ends");
  return 0;
}

/** @brief SID output of a session with stops, steps and a viewer is that of one without */
int test_session_no_trace(void)
{
  std::vector<SidEvent> plain;
  for (int pass = 0; pass < 3; pass++) {
    Desk d;
    d.s.set_roms(nullptr, nullptr, nullptr);
    US_CHECK(d.load(kProgram), "loads");
    if (pass != 0) d.s.debug_add(at(DebugBreak::Execute, 0x1000));
    US_CHECK(d.s.play(), "plays");
    if (pass == 1) {
      US_CHECK(d.stopped(0), "stops");
      Bytes all(0x10000);
      for (int i = 0; i < 60; i++) {
        const DebugRun how[] = { DebugRun::Step, DebugRun::StepOver, DebugRun::ToRaster, DebugRun::Frame, DebugRun::Step };
        US_CHECK(d.run(how[i % 5], static_cast<uint16_t>(i * 5)), "step %d", i);
        d.s.debug_read(DebugMemory::Cpu, 0, all.data(), all.size());
        if (i % 10 == 9) {
          d.s.debug_run();
          d.stop();
        }
      }
      d.s.debug_clear();
      d.s.debug_run();
    } else if (pass == 2) {
      US_CHECK(d.stopped(0), "stops");
      d.s.debug_run();
    }
    US_CHECK(wait_for([&]() { return d.s.status().frames > 60; }), "goes on");
    d.s.stop();
    const std::vector<SidEvent> w = d.writes();
    if (pass == 0) { plain = w; continue; }
    const size_t n = std::min(w.size(), plain.size());
    US_CHECK(n > 10000 && std::equal(w.begin(), w.begin() + static_cast<long>(n), plain.begin()),
             "pass %d: same writes, cycles and deltas, %u of them", pass, static_cast<unsigned>(n));
  }
  return 0;
}

/** @brief Snapshots of a playing tune come from all over the frame */
int test_session_moving_view(void)
{
  Desk d(true);
  US_CHECK(d.load(tune()) && d.s.play(), "plays on the wall clock");
  std::set<unsigned> lines;
  uint64_t last = 0;
  bool forward = true;
  for (int i = 0; i < 25; i++) {
    const DebugSnapshot x = d.look();
    lines.insert(x.raster);
    forward = forward && x.cycle > last;
    last = x.cycle;
  }
  US_CHECK(lines.size() > 20 && forward, "%u raster lines in 25 looks", static_cast<unsigned>(lines.size()));

  d.s.pause(true);
  US_CHECK(wait_for([&]() { return d.s.status().paused; }), "pauses");
  US_CHECK(d.look().cycle == d.look().cycle, "a paused machine stands still");
  d.s.pause(false);

  /* Output that blocks: state between two frames after a short wait */
  d.sink->stuck = true;
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  const auto t0 = std::chrono::steady_clock::now();
  US_CHECK(d.look().raster == 0, "blocked output");
  US_CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2), "does not hold a look");
  d.sink->stuck = false;
  d.s.stop();
  US_CHECK(d.look().cycle == d.look().cycle, "last state stays after stop");
  return 0;
}

/** @brief Looks inside frames change neither SID output nor breakpoints */
int test_session_view_no_trace(void)
{
  std::vector<SidEvent> plain;
  for (int pass = 0; pass < 3; pass++) {
    Desk d;
    d.s.set_roms(nullptr, nullptr, nullptr);
    /* Pass 2 looks with a breakpoint set that is never met */
    if (pass == 2) d.s.debug_add(at(DebugBreak::Execute, 0x3000));
    US_CHECK(d.load(kProgram) && d.s.play(), "plays");
    if (pass != 0) for (int i = 0; i < 60; i++) d.look();
    US_CHECK(wait_for([&]() { return d.s.status().frames > 60; }), "goes on");
    d.s.stop();
    const std::vector<SidEvent> w = d.writes();
    if (pass == 0) { plain = w; continue; }
    const size_t n = std::min(w.size(), plain.size());
    US_CHECK(n > 10000 && std::equal(w.begin(), w.begin() + static_cast<long>(n), plain.begin()),
             "pass %d: same writes, cycles and deltas, %u of them", pass, static_cast<unsigned>(n));
  }

  Desk d;
  US_CHECK(d.load(tune()), "tune loads");
  d.s.debug_add(at(DebugBreak::Raster, 100));
  std::atomic<bool> done{false};
  std::thread viewer([&]() { while (!done) d.look(); });
  US_CHECK(d.s.play() && d.stopped(0), "stops");
  const uint64_t frames = d.s.status().frames;
  for (int i = 0; i < 50; i++) US_CHECK(d.run(DebugRun::Continue), "once a frame");
  US_CHECK_EQ_U(d.s.status().frames, frames + 50, "raster breakpoint, 50 frames");
  done = true;
  viewer.join();
  return 0;
}

int test_session_pacing(void)
{
  Desk d(true);
  US_CHECK(d.load(tune()) && d.s.play(), "plays on the wall clock");
  wait_for([&]() { return d.s.status().frames >= 5; });
  US_CHECK(d.stop(), "stops");
  const uint64_t frames = d.s.status().frames;
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  US_CHECK_EQ_U(d.s.status().frames, frames, "stands still");
  const uint32_t resyncs = d.s.status().resyncs;
  const auto t0 = std::chrono::steady_clock::now();
  d.s.debug_run();
  wait_for([&]() { return d.s.status().frames >= frames + 11; });
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  US_CHECK(ms > 160.0, "11 frames take %.0f ms, no burst", ms);
  US_CHECK_EQ_U(d.s.status().resyncs, resyncs, "schedule starts over cleanly");
  return 0;
}

int test_session_writes(void)
{
  Desk d;
  d.s.set_roms(nullptr, nullptr, nullptr);
  SessionOptions o;
  o.reu_kb = 128;
  d.s.set_options(o);
  const data_t v[] = { 0x31, 0x32, 0x33 };
  US_CHECK(d.load(kProgram), "loads");
  US_CHECK(!d.s.debug_write(DebugMemory::Kernal, 0xe000, v, 3), "a ROM is refused");
  US_CHECK(!d.s.debug_write(DebugMemory::Io, 0x1000, v, 3), "I/O is $d000-$dfff");
  US_CHECK(!d.s.debug_write(DebugMemory::Ram, 0x10000, v, 3), "end of memory");
  d.s.debug_add(at(DebugBreak::Execute, 0x1007));
  US_CHECK(d.s.play() && d.stopped(0), "stops");

  const size_t writes = d.writes().size();
  data_t back[3] = {};
  DebugRead blocks[3];
  blocks[0].memory = DebugMemory::Ram; blocks[0].address = 0x5000; blocks[0].to = back; blocks[0].len = 1;
  blocks[1].memory = DebugMemory::Reu; blocks[1].address = 0x1ffff; blocks[1].to = back + 1; blocks[1].len = 2;
  blocks[2].memory = DebugMemory::Io; blocks[2].address = 0xd020; blocks[2].to = back + 2; blocks[2].len = 1;
  d.s.debug_write(DebugMemory::Ram, 0x5000, v, 1);
  d.s.debug_write(DebugMemory::Reu, 0x1ffff, v + 1, 2);
  d.s.debug_write(DebugMemory::Cpu, 0xd020, v + 2, 1);
  d.s.debug_write(DebugMemory::Cpu, 0xd405, v, 2);
  d.s.debug_set_register(DebugRegister::X, 0x7f);
  d.s.debug_set_register(DebugRegister::P, 0x05);
  d.s.debug_set_register(DebugRegister::Pc, 0x1003);
  US_CHECK(wait_for([&]() { return d.look().cpu.pc == 0x1003; }), "applied while stopped");
  DebugSnapshot x;
  d.s.debug_read(&x, blocks, 3);
  US_CHECK(back[0] == 0x31 && back[1] == 0x32 && (back[2] & 15) == 3 && blocks[1].got == 1, "memory, I/O and RAM expansion");
  US_CHECK(x.cpu.x == 0x7f && (x.cpu.p & 0xcf) == 0x05 && x.sid[0].regs[5] == 0x31 && x.sid[0].regs[6] == 0x32, "registers");
  std::vector<SidEvent> w = d.writes();
  US_CHECK(w.size() == writes + 2 && w.back().reg == 6 && w.back().value == 0x32, "SID writes reach the output");
  US_CHECK(d.run(DebugRun::Continue), "goes on");
  w = d.writes();
  US_CHECK(w.back().reg == 0 && w.back().value == 0x80, "from there");
  for (size_t i = 1; i < w.size(); i++) US_CHECK_EQ_U(w[i].sum - w[i - 1].sum, w[i].cycle - w[i - 1].cycle, "delta");

  /* While playing */
  d.s.debug_clear();
  d.s.debug_run();
  d.s.debug_write(DebugMemory::Ram, 0x5001, v + 1, 1);
  US_CHECK(wait_for([&]() { data_t b = 0; d.s.debug_read(DebugMemory::Ram, 0x5001, &b, 1); return b == 0x32; }), "between two frames");
  US_CHECK(!d.s.status().debug_stopped && d.s.status().playing, "without a stop");
  d.s.stop();
  d.s.debug_write(DebugMemory::Ram, 0x5002, v + 2, 1);
  d.s.debug_write(DebugMemory::Cpu, 0x5003, v + 2, 1);
  data_t b[2] = {};
  d.s.debug_read(DebugMemory::Ram, 0x5002, b, 2);
  US_CHECK(b[0] == 0x33 && b[1] != 0x33, "stopped: RAM only");
  return 0;
}

/** @brief Viewer reads all the time while a session plays, steps and stops */
int test_session_threads(void)
{
  Desk d;
  d.s.set_roms(nullptr, nullptr, nullptr);
  SessionOptions o;
  o.reu_kb = 128;
  o.turbo.mode = TurboMode::Manual;
  o.turbo.mhz = 8;
  d.s.set_options(o);
  std::atomic<bool> done{false};
  std::atomic<unsigned> looks{0}, bad{0};
  std::thread viewer([&]() {
    Bytes cpu(0x10000), io(0x1000), reu(0x1000);
    while (!done) {
      DebugSnapshot x;
      DebugRead blocks[3];
      blocks[0].to = cpu.data(); blocks[0].len = cpu.size();
      blocks[1].memory = DebugMemory::Io; blocks[1].address = 0xd000; blocks[1].to = io.data(); blocks[1].len = io.size();
      blocks[2].memory = DebugMemory::Reu; blocks[2].to = reu.data(); blocks[2].len = reu.size();
      d.s.debug_read(&x, blocks, 3);
      if (blocks[0].got != cpu.size() || blocks[1].got != io.size()) ++bad;
      /* One point in time: border below is the block's */
      if (x.vic.regs[0x20] != io[0x20] || x.vic.regs[0x12] != io[0x12]) ++bad;
      if (d.s.debug_breakpoints().size() > 2) ++bad;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      static uint8_t picture[static_cast<size_t>(kVicFrameW) * kVicFrameH];
      uint64_t count = 0;
      d.s.picture(picture, count);
#endif
      ++looks;
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
  });
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  d.s.set_picture(true);
#endif
  for (int round = 0; round < 4; round++) {
    US_CHECK(d.load((round & 1) ? tune() : kProgram) && d.s.play(), "round %d plays", round);
    const uint32_t id = d.s.debug_add(at(DebugBreak::Execute, 0x1006, 0x1007));
    US_CHECK(d.stop(), "stops");
    for (int i = 0; i < 40; i++) US_CHECK(d.run(i % 8 == 7 ? DebugRun::Frame : DebugRun::Step), "steps");
    d.s.debug_enable(id, (round & 2) != 0);
    const data_t v = 1;
    d.s.debug_write(DebugMemory::Cpu, 0xd021, &v, 1);
    d.s.debug_run();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    d.s.debug_remove(id);
    if (round == 2) d.s.stop();
  }
  const unsigned before = looks;
  wait_for([&]() { return looks > before + 3; });
  d.s.stop();
  done = true;
  viewer.join();
  US_CHECK(looks > 10 && bad == 0, "%u looks, %u wrong", looks.load(), bad.load());
  return 0;
}

int test_session_boot(void)
{
#if US_EMBED_ROMS
  /* 10 sys 2064 / $0810 inc $d020, lda #1, sta $d418, jmp $0810 */
  const Bytes prg = { 0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x9e, 0x32, 0x30, 0x36, 0x34, 0x00, 0x00, 0x00, 0xea, 0xea, 0xea,
                      0xee, 0x20, 0xd0, 0xa9, 0x01, 0x8d, 0x18, 0xd4, 0x4c, 0x10, 0x08 };
  std::vector<SidEvent> plain;
  for (int pass = 0; pass < 3; pass++) {
    Desk d;
    US_CHECK(d.load(prg), "loads");
    /* 1: stops at entry, 2: armed only */
    if (pass != 0) d.s.debug_add(at(DebugBreak::Execute, pass == 1 ? 0x0810 : 0x0900));
    US_CHECK(d.s.play(), "boots and plays");
    if (pass == 1) {
      const DebugSnapshot x = d.look();
      US_CHECK(x.stopped && x.cpu.pc == 0x0810 && d.stopped(0), "stopped at its first instruction");
      US_CHECK(d.writes().empty() || d.writes().back().value != 1, "nothing of it has run");
      US_CHECK(d.run(DebugRun::Step) && d.look().cpu.pc == 0x0813, "step");
      d.s.debug_clear();
      d.s.debug_run();
    }
    US_CHECK(wait_for([&]() { return d.s.status().frames > 30; }), "runs");
    d.s.stop();
    std::vector<SidEvent> w = d.writes();
    /* Time starts over behind start-up, a stop inside it keeps counting */
    for (SidEvent & e : w) e.sum = 0;
    if (pass == 0) { plain = w; continue; }
    const size_t n = std::min(w.size(), plain.size());
    US_CHECK(n > 1000 && std::equal(w.begin(), w.begin() + static_cast<long>(n), plain.begin()), "pass %d: same as without", pass);
  }
#endif
  return 0;
}

#if US_EMBED_ROMS && US_SESSION_DISK
/** @brief D64 with one program: rts at $c000 */
Bytes one_program_disk(void)
{
  Bytes disk(174848, 0);
  const size_t dir = 357 * 256;
  disk[dir] = 18; disk[dir + 1] = 1;
  disk[dir + 256 + 1] = 0xff; disk[dir + 256 + 2] = 0x82; disk[dir + 256 + 3] = 1; disk[dir + 256 + 5] = 'A';
  for (size_t i = 6; i < 21; i++) disk[dir + 256 + i] = 0xa0;
  disk[1] = 10; disk[3] = 0xc0; disk[4] = 0x60;
  return disk;
}
#endif

int test_session_disk(void)
{
#if US_EMBED_ROMS && US_SESSION_DISK
  const Bytes disk = one_program_disk();
  Desk d;
  d.s.debug_add(at(DebugBreak::Execute, 0xc000));
  US_CHECK(d.s.load_disk(disk.data(), disk.size()) && d.s.play(), "plays: %s", d.s.status().error);
  US_CHECK(d.stopped(0) && d.look().cpu.pc == 0xc000 && !d.look().drive, "stops in a program from a disk");
  US_CHECK(d.run(DebugRun::StepOut) && d.look().cpu.pc >= 0xa000, "back to BASIC");
  data_t v = 0;
  US_CHECK(d.s.debug_read(DebugMemory::Io, 0xdeff, &v, 1) == 1, "drive registers can be looked at");
#endif
  return 0;
}

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
int test_session_picture(void)
{
  Desk d;
  d.s.set_roms(nullptr, nullptr, nullptr);
  d.s.set_picture(true);
  /* sei, lda $d012, sta $d020, jmp $1001 */
  US_CHECK(d.load({ 0x00, 0x10, 0x78, 0xad, 0x12, 0xd0, 0x8d, 0x20, 0xd0, 0x4c, 0x01, 0x10 }) && d.s.play(), "plays");
  wait_for([&]() { return d.s.status().frames > 5; });
  US_CHECK(d.stop() && d.run(DebugRun::ToRaster, 100), "line 100");
  Bytes a(static_cast<size_t>(kVicFrameW) * kVicFrameH), b(a.size());
  uint64_t count = 0;
  US_CHECK(d.s.picture(a.data(), count), "picture of the stop");
  const data_t v = 0x0b;
  d.s.debug_write(DebugMemory::Cpu, 0xd011, &v, 1);
  d.s.debug_write(DebugMemory::Cpu, 0x1005, &v, 1);  /* border stays */
  US_CHECK(d.run(DebugRun::ToRaster, 150) && d.s.picture(b.data(), count), "newer one");
  int first = -1, last = -1;
  for (int y = 0; y < kVicFrameH; y++) {
    if (memcmp(&a[static_cast<size_t>(y) * kVicFrameW], &b[static_cast<size_t>(y) * kVicFrameW], kVicFrameW) == 0) continue;
    if (first < 0) first = y;
    last = y;
  }
  US_CHECK(first >= 0 && last - first < 55 && last - first >= 40, "lines drawn between: %d to %d", first, last);
  return 0;
}

#if US_TEST_HAVE_SOFTSID
struct CountTap final : public SessionTap
{
  void frame(const SessionFrame &) override { ++frames; }
  void audio(const int16_t *, size_t n, unsigned, unsigned) override { samples += n; }
  std::atomic<uint64_t> frames{0}, samples{0};
};

/** @brief Samples of steps are not heard later */
int test_session_synthesis(void)
{
  Session s;
  AudioSinkOptions o;
  o.muted = true;
  o.quality = SoftSidQuality::Fast;
  s.set_sink(std::unique_ptr<SessionSink>(new AudioSessionSink(o)));
  const auto tap = std::make_shared<CountTap>();
  s.set_tap(tap);
  const Bytes f = tune();
  US_CHECK(s.load(f.data(), f.size()) && s.play(), "synthesis plays");
  US_CHECK(wait_for([&]() { return tap->frames > 10; }), "frames");
  s.debug_break();
  US_CHECK(wait_for([&]() { return s.status().debug_stopped; }), "stops");
  const uint64_t frames = tap->frames, samples = tap->samples;
  for (uint32_t i = 0; i < 100; i++) {
    const uint32_t stops = s.status().debug_stops;
    s.debug_run(DebugRun::Frame);
    wait_for([&]() { return s.status().debug_stops > stops && s.status().debug_stopped; });
  }
  US_CHECK(tap->frames == frames && tap->samples == samples, "nothing while stepping");
  s.debug_run();
  US_CHECK(wait_for([&]() { return tap->frames >= frames + 10; }), "goes on");
  s.stop();
  const uint64_t more = tap->samples - samples, n = tap->frames - frames;
  US_CHECK(more <= (n + 2) * 960 + 960, "%llu samples for %llu frames, none of 100 stepped ones",
           static_cast<unsigned long long>(more), static_cast<unsigned long long>(n));
  return 0;
}
#endif

int test_session_drive(void)
{
#if US_EMBED_ROMS && US_SESSION_DISK
  /* DOS that counts in $0300 and reads timer 1 of VIA 2, not a real one */
  Bytes rom(kSessionDriveRomSize, 0xea);
  const data_t code[] = { 0x78, 0xa2, 0x45, 0x9a, 0xee, 0x00, 0x03, 0x4c, 0x04, 0xc0 };
  std::copy(code, code + sizeof(code), rom.begin());
  rom[0x3ffc] = 0x00; rom[0x3ffd] = 0xc0;
  const Bytes disk = one_program_disk();

  Desk d;
  d.s.set_drive(SessionDrive::Drive1541, rom.data(), rom.size());
  US_CHECK(d.s.load_disk(disk.data(), disk.size()) && d.s.play(), "plays: %s", d.s.status().error);
  US_CHECK(d.stop(), "stops");
  const DebugSnapshot x = d.look();
  US_CHECK(x.drive && x.drive_cpu.pc >= 0xc004 && x.drive_cpu.pc <= 0xc007 && x.drive_cpu.sp == 0x45 && x.drive_half_track == 34,
           "drive CPU at $%04x", x.drive_cpu.pc);
  data_t a = 0, b = 0, code0 = 0;
  US_CHECK(d.s.debug_read(DebugMemory::Drive, 0x0300, &a, 1) == 1 && d.s.debug_read(DebugMemory::Drive, 0xc000, &code0, 1) == 1, "its memory");
  US_CHECK_EQ_U(code0, 0x78u, "ROM");
  US_CHECK(d.run(DebugRun::ToRaster, 20) && d.s.debug_read(DebugMemory::Drive, 0x0300, &b, 1) == 1 && a != b, "runs along");
  Bytes all(0x10000);
  US_CHECK_EQ_U(d.s.debug_read(DebugMemory::Drive, 0, all.data(), all.size() + 1), all.size(), "all of it");
  const data_t v = 0x5a;
  US_CHECK(!d.s.debug_write(DebugMemory::Drive, 0xc000, &v, 1), "ROM is refused");
  d.s.debug_write(DebugMemory::Drive, 0x0400, &v, 1);
  US_CHECK(wait_for([&]() { data_t c = 0; d.s.debug_read(DebugMemory::Drive, 0x0400, &c, 1); return c == 0x5a; }), "RAM is written");
#endif
  return 0;
}
#endif

} /* namespace */

int us_test_debugger(void)
{
  US_TEST_BEGIN("core/debugger");
  test_disassembler();
  test_peek();
  test_peek_uci();
  test_inspect();
  test_execute();
  test_memory_breakpoints();
  test_raster_and_interrupts();
  test_steps();
  test_reu();
  test_no_trace();
  test_writes();
  test_session_program();
  test_session_tune();
  test_session_no_trace();
  test_session_moving_view();
  test_session_view_no_trace();
  test_session_pacing();
  test_session_writes();
  test_session_threads();
  test_session_boot();
  test_session_disk();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  test_session_picture();
#if US_TEST_HAVE_SOFTSID
  test_session_synthesis();
#endif
  test_session_drive();
#endif
  US_TEST_END("core/debugger");
}

US_TEST_MAIN(us_test_debugger)

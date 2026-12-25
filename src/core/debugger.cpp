/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * debugger.cpp
 * Breakpoints, stepping and a look at the whole machine without touching it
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

#include "core/debugger.h"

#if US_DEBUGGER

#include <algorithm>

#include "core/machine.h"

namespace usbsid {

namespace {

constexpr size_t kAddressSpace = 0x10000;
constexpr data_t kOpcodeJsr = 0x20;
constexpr data_t kOpcodeRti = 0x40;
constexpr data_t kOpcodeRts = 0x60;
/* Longest frame of all models is 312 lines */
constexpr uint16_t kMaxLines = 312;

bool matches(const DebugBreakpoint & b, data_t value)
{
  const data_t v = value & b.mask;
  switch (b.compare) {
    case DebugCompare::Equal:    return v == b.value;
    case DebugCompare::NotEqual: return v != b.value;
    case DebugCompare::Less:     return v < b.value;
    case DebugCompare::Greater:  return v > b.value;
    default:                     return true;
  }
}

bool is_memory(DebugBreak kind)
{
  return kind == DebugBreak::Read || kind == DebugBreak::Write || kind == DebugBreak::Access;
}

/** @brief Copy the part of a block inside first to last */
template <typename Get>
size_t copy_range(uint32_t first, uint32_t last, uint32_t address, data_t * to, size_t len, Get && get)
{
  if (address < first || address > last) return 0;
  const size_t n = std::min<size_t>(len, last - address + 1);
  for (size_t i = 0; i < n; i++) to[i] = get(static_cast<addr_t>(address + i));
  return n;
}

} /* namespace */

/* ---- inspection --------------------------------------------------------- */

size_t debug_copy(Machine & machine, DebugMemory memory, uint32_t address, data_t * to, size_t len)
{
  Mmu & mmu = machine.mmu();
  const Ram & ram = machine.ram();
  const auto rom = [&](const data_t * image, uint32_t first, uint32_t last) {
    if (image == nullptr) return static_cast<size_t>(0);
    return copy_range(first, last, address, to, len, [&](addr_t a) { return image[a - first]; });
  };
  switch (memory) {
    case DebugMemory::Cpu:
      return copy_range(0, 0xffff, address, to, len, [&](addr_t a) { return mmu.peek(a); });
    case DebugMemory::Ram:
      return copy_range(0, 0xffff, address, to, len, [&](addr_t a) { return ram.dma_read(a); });
    case DebugMemory::Basic:   return rom(mmu.roms.basic, 0xa000, 0xbfff);
    case DebugMemory::Kernal:  return rom(mmu.roms.kernal, 0xe000, 0xffff);
    case DebugMemory::Chargen: return rom(mmu.roms.chargen, 0xd000, 0xdfff);
    case DebugMemory::Io:
      return copy_range(0xd000, 0xdfff, address, to, len, [&](addr_t a) { return mmu.peek_io(a); });
    case DebugMemory::Reu: {
      Reu * const reu = machine.reu();
      const uint32_t size = (reu != nullptr) ? reu->size_kb() << 10 : 0;
      if (address >= size) return 0;
      const size_t n = std::min<size_t>(len, size - address);
      std::copy_n(reu->ram() + address, n, to);
      return n;
    }
    default:
      return 0;
  }
}

void debug_inspect(Machine & machine, DebugSnapshot & to)
{
  Bus & bus = machine.bus();
  Mos6569 & vic = machine.vic();

  to.cpu = machine.cpu().inspect();
  to.interrupt_next = machine.cpu().interrupt_next();
  to.cycle = bus.cycles();
  to.frame = vic.frames();
  vic.position(bus.held(), to.raster, to.raster_cycle);
  to.irq_sources = bus.irq_sources();
  to.nmi_sources = bus.nmi_sources();
  to.nmi_edge = bus.nmi_edge();
  to.ba = bus.ba();
  to.dma = machine.reu() != nullptr && machine.reu()->active();
  to.turbo_mhz = machine.turbo().mhz();
  to.port_direction = machine.mmu().port_dir();
  to.port = machine.mmu().port_read();
  to.reu_kb = (machine.reu() != nullptr) ? machine.reu()->size_kb() : 0;

  const Mos6581_8580 & sid = machine.sid();
  to.sids = std::min<uint8_t>(std::max<uint8_t>(sid.config().count, 1), kMaxSids);
  for (uint8_t c = 0; c < kMaxSids; c++) {
    DebugSnapshot::Sid & s = to.sid[c];
    s = DebugSnapshot::Sid();
    if (c >= to.sids) continue;
    s.base = sid.config().base[c];
    for (uint8_t r = 0; r < 32; r++) s.regs[r] = sid.peek_chip(c, r);
  }

  for (uint8_t r = 0; r < 64; r++) to.vic.regs[r] = vic.peek(r);
  to.vic.raster_irq = vic.raster_compare();
  to.vic.bank = machine.mmu().vic_bank();
  to.vic.badline = vic.badline();
  to.vic.sprite_dma = 0;
  for (uint8_t n = 0; n < 8; n++) {
    if (vic.sprite_dma(n)) to.vic.sprite_dma = static_cast<uint8_t>(to.vic.sprite_dma | (1u << n));
  }

  for (int n = 0; n < 2; n++) {
    Mos6526 & cia = (n == 0) ? machine.cia1() : machine.cia2();
    DebugSnapshot::Cia & c = to.cia[n];
    for (uint8_t r = 0; r < 16; r++) c.regs[r] = cia.io_peek(r);
    c.timer_a = cia.counter_a();
    c.timer_b = cia.counter_b();
    c.latch_a = cia.latch_a();
    c.latch_b = cia.latch_b();
    c.irq_flags = cia.icr();
    c.irq_mask = cia.imr();
    c.irq = cia.int_asserted();
  }
}

/* ---- breakpoints -------------------------------------------------------- */

Debugger::Debugger(Machine & machine) : machine_(machine), bus_(machine.bus()) {}

DebugBreakpointState * Debugger::find(uint32_t id)
{
  for (DebugBreakpointState & s : points_) if (s.id == id) return &s;
  return nullptr;
}

uint32_t Debugger::add(const DebugBreakpoint & point)
{
  if (point.kind == DebugBreak::Raster && point.first >= kMaxLines) return 0;
  DebugBreakpointState s;
  s.id = ++last_id_;
  s.point = point;
  points_.push_back(s);
  rebuild();
  return s.id;
}

bool Debugger::change(uint32_t id, const DebugBreakpoint & point)
{
  DebugBreakpointState * const s = find(id);
  if (s == nullptr || (point.kind == DebugBreak::Raster && point.first >= kMaxLines)) return false;
  s->point = point;
  s->hits = 0;
  rebuild();
  return true;
}

bool Debugger::enable(uint32_t id, bool on)
{
  DebugBreakpointState * const s = find(id);
  if (s == nullptr) return false;
  s->point.enabled = on;
  rebuild();
  return true;
}

bool Debugger::remove(uint32_t id)
{
  DebugBreakpointState * const s = find(id);
  if (s == nullptr) return false;
  points_.erase(points_.begin() + (s - points_.data()));
  rebuild();
  return true;
}

void Debugger::clear(void)
{
  points_.clear();
  rebuild();
}

/** @brief Work out what the hooks look at */
void Debugger::rebuild(void)
{
  table_.assign(kAddressSpace, 0);
  enabled_ = 0;
  watches_ = interrupts_ = false;
  for (DebugBreakpointState & s : points_) {
    DebugBreakpoint & b = s.point;
    if (b.last < b.first) b.last = b.first;
    if (!b.enabled) continue;
    ++enabled_;
    if (b.kind == DebugBreak::Irq || b.kind == DebugBreak::Nmi) interrupts_ = true;
    uint8_t bits = 0;
    if (b.kind == DebugBreak::Execute) bits = kExecute;
    if (b.kind == DebugBreak::Read || b.kind == DebugBreak::Access) bits |= kRead;
    if (b.kind == DebugBreak::Write || b.kind == DebugBreak::Access) bits |= kWrite;
    if (is_memory(b.kind)) watches_ = true;
    if (bits == 0) continue;
    for (size_t a = b.first; a <= b.last; a++) table_[a] |= bits;
  }
  interrupt_ = false;
}

/* ---- run control -------------------------------------------------------- */

void Debugger::break_now(void)
{
  DebugStop s;
  s.reason = DebugReason::Break;
  note(s);
}

void Debugger::settle(void)
{
  if (pending_ == Pending::None) pending_ = Pending::Settle;
}

void Debugger::restart(void)
{
  mode_ = DebugRun::Continue;
  pending_ = Pending::None;
  seen_ = interrupt_ = halted_ = stopped_ = away_ = false;
  raster_at_ = kNever;
}

void Debugger::go(DebugRun how, uint16_t where)
{
  const Mos6510 & cpu = machine_.cpu();
  stopped_ = halted_ = false;
  mode_ = how;
  where_ = where;
  away_ = called_ = false;
  back_sp_ = cpu.sp();
  if (how == DebugRun::Frame) {
    mode_ = DebugRun::ToRaster;
    where_ = 0;
  }
  /* Instruction at hand is the one to run, a transfer comes ahead of it */
  if (how == DebugRun::Continue || !cpu.instruction_done() || in_transfer()) return;
  seen_ = true;
  if (how == DebugRun::StepOver) step_over(cpu, cpu.interrupt_next());
}

void Debugger::begin(void)
{
  const Mos6510 & cpu = machine_.cpu();
  if (table_.empty()) table_.assign(kAddressSpace, 0);
  halted_ = false;
  every_ = interrupts_ || (mode_ != DebugRun::Continue && mode_ != DebugRun::ToRaster);
  /* Breakpoints may be new since */
  if (cpu.instruction_done() && seen_) interrupt_ = cpu.interrupt_next();
  plan_raster();
}

/** @brief Find the cycle the closest line of a breakpoint or run starts in */
void Debugger::plan_raster(void)
{
  Mos6569 & vic = machine_.vic();
  const uint32_t lines = vic.timing().lines_per_frame;
  const uint32_t cycles = vic.timing().cycles_per_line;
  const uint32_t line = vic.raster();
  const uint32_t passed = vic.cycle_in_line() - 1u;
  raster_at_ = kNever;
  const auto consider = [&](uint16_t wanted) {
    if (wanted >= lines) return;
    uint32_t ahead = (wanted + lines - line) % lines;
    if (ahead == 0 && passed != 0) ahead = lines;
    /* VIC runs its cycle ahead of the CPU: it has done one more in a cycle that is stopped in */
    const cycle_t at = bus_.catch_up_target() + ahead * cycles - passed;
    if (at >= raster_at_) return;
    raster_at_ = at;
    raster_line_ = wanted;
  };
  if (mode_ == DebugRun::ToRaster) consider(where_);
  for (const DebugBreakpointState & s : points_) {
    if (s.point.enabled && s.point.kind == DebugBreak::Raster) consider(s.point.first);
  }
}

/* ---- hooks -------------------------------------------------------------- */

/** @brief Keep the first reason to stop */
void Debugger::note(const DebugStop & stop)
{
  if (pending_ == Pending::Stop) return;
  pending_ = Pending::Stop;
  next_ = stop;
}

void Debugger::done(DebugReason reason)
{
  DebugStop s;
  s.reason = reason;
  s.from = machine_.cpu().instruction_pc();
  note(s);
}

/** @brief Stand still ahead of an instruction */
void Debugger::halt(const Mos6510 & cpu)
{
  halted_ = true;
  if (pending_ == Pending::Stop) {
    const uint32_t count = stop_.count + 1;
    stop_ = next_;
    stop_.count = count;
    stop_.pc = cpu.pc();
    stop_.cycle = bus_.cycles();
    stopped_ = true;
    mode_ = DebugRun::Continue;
  }
  pending_ = Pending::None;
}

bool Debugger::in_transfer(void) const
{
  return bus_.reu() != nullptr && bus_.reu()->active();
}

bool Debugger::halt_in_transfer(const Mos6510 & cpu)
{
  if (!in_transfer() || !cpu.instruction_done()) return false;
  halt(cpu);
  return true;
}

/** @brief A line to stop in starts */
void Debugger::raster(void)
{
  const uint16_t line = raster_line_;
  for (DebugBreakpointState & s : points_) {
    if (!s.point.enabled || s.point.kind != DebugBreak::Raster || s.point.first != line) continue;
    ++s.hits;
    DebugStop stop;
    stop.reason = DebugReason::Breakpoint;
    stop.breakpoint = s.id;
    stop.kind = DebugBreak::Raster;
    stop.from = machine_.cpu().instruction_pc();
    note(stop);
  }
  if (mode_ == DebugRun::ToRaster && where_ == line) done(DebugReason::Done);
  plan_raster();
}

void Debugger::jammed(const Mos6510 & cpu)
{
  if (mode_ != DebugRun::Continue && mode_ != DebugRun::ToRaster) done(DebugReason::Jam);
  if (!cycle(cpu) && pending_ != Pending::None) halt(cpu);
}

/** @brief CPU is about to run an instruction or to take an interrupt */
void Debugger::instruction(const Mos6510 & cpu)
{
  const addr_t pc = cpu.pc();
  const bool interrupt = cpu.interrupt_next();
  const bool entered = interrupt_;
  interrupt_ = interrupt;

  const auto hit = [&](DebugBreak kind, addr_t from) {
    for (DebugBreakpointState & s : points_) {
      const DebugBreakpoint & b = s.point;
      if (!b.enabled || b.kind != kind) continue;
      if (kind == DebugBreak::Execute && (pc < b.first || pc > b.last)) continue;
      ++s.hits;
      DebugStop stop;
      stop.reason = DebugReason::Breakpoint;
      stop.breakpoint = s.id;
      stop.kind = kind;
      stop.from = from;
      note(stop);
    }
  };
  if (entered && interrupts_) {
    /* Vector it went through */
    hit(cpu.operand_addr() == kAddrNmiVector ? DebugBreak::Nmi : DebugBreak::Irq, cpu.instruction_pc());
  }
  /* An interrupt comes back to this address */
  if (!interrupt && (table_[pc] & kExecute) != 0) hit(DebugBreak::Execute, pc);
  if (mode_ != DebugRun::Continue) step(cpu, interrupt);
}

/** @brief Decide whether a step ends at this instruction */
void Debugger::step(const Mos6510 & cpu, bool interrupt)
{
  switch (mode_) {
    case DebugRun::Step:
      done(DebugReason::Done);
      break;
    case DebugRun::StepOver:
      if (!away_) {
        done(DebugReason::Done);
      } else if (cpu.pc() == back_pc_ && cpu.sp() == back_sp_) {
        /* Back from an interrupt: instruction it came ahead of is still to run */
        if (called_) done(DebugReason::Done);
        else step_over(cpu, interrupt);
      }
      break;
    case DebugRun::StepOut:
      if ((cpu.opcode() == kOpcodeRts || cpu.opcode() == kOpcodeRti) && cpu.sp() > back_sp_) {
        done(DebugReason::Done);
      }
      break;
    case DebugRun::ToAddress:
      if (!interrupt && cpu.pc() == where_) done(DebugReason::Done);
      break;
    default:
      break;
  }
}

/** @brief Find out where the instruction at pc comes back */
void Debugger::step_over(const Mos6510 & cpu, bool interrupt)
{
  const addr_t pc = cpu.pc();
  called_ = !interrupt && machine_.mmu().peek(pc) == kOpcodeJsr;
  away_ = interrupt || called_;
  back_pc_ = called_ ? static_cast<addr_t>(pc + 3) : pc;
  back_sp_ = cpu.sp();
}

void Debugger::memory(addr_t addr, data_t value, bool write, bool dma)
{
  if (US_LIKELY((table_[addr] & (write ? kWrite : kRead)) == 0)) return;
  /* CPU has not read it */
  if (!write && !dma) value = machine_.mmu().peek(addr);
  const DebugBreak kind = write ? DebugBreak::Write : DebugBreak::Read;
  for (DebugBreakpointState & s : points_) {
    const DebugBreakpoint & b = s.point;
    if (!b.enabled || (b.kind != kind && b.kind != DebugBreak::Access)) continue;
    if (addr < b.first || addr > b.last || !matches(b, value)) continue;
    ++s.hits;
    DebugStop stop;
    stop.reason = DebugReason::Breakpoint;
    stop.breakpoint = s.id;
    stop.kind = kind;
    stop.from = machine_.cpu().instruction_pc();
    stop.address = addr;
    stop.value = value;
    stop.dma = dma;
    note(stop);
  }
}

} /* namespace usbsid */

#endif /* US_DEBUGGER */

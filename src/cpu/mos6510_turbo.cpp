/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * mos6510_turbo.cpp
 * Several CPU clocks inside one PHI2 cycle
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

#include "mos6510.h"

#if US_TURBO

#include <array>
#include <utility>

#include "constants.h"
#include "core/debugger.h"
#include "mmu.h"
#include "reu.h"

#include "util/logging.h"

namespace usbsid {

namespace {

/**
 * @brief Clocks each opcode takes at most, for run_instruction()
 *
 * 0xff for those left to tick(): they halt, clear the I flag or store at an unstable address
 */
std::array<uint8_t, 256> make_clock_table(void)
{
  std::array<uint8_t, 256> t{};
  for (size_t i = 0; i < t.size(); i++) {
    const OpcodeInfo & info = Mos6510::decode(static_cast<data_t>(i));
    uint8_t address = 0; /* Clocks ahead of the operand access */
    switch (info.mode) {
      case Mode::Imm:  address = 1; break;
      case Mode::Zp:   address = 2; break;
      case Mode::ZpX:
      case Mode::ZpY:
      case Mode::Abs:  address = 3; break;
      case Mode::AbsX:
      case Mode::AbsY: address = 4; break;
      case Mode::IndX:
      case Mode::IndY: address = 5; break;
      default: break;
    }
    uint8_t clocks = 0xff;
    switch (info.kind) {
      case Kind::Implied: clocks = 2; break;
      case Kind::Read:
      case Kind::Write:   clocks = static_cast<uint8_t>(address + 1); break;
      case Kind::Rmw:     clocks = static_cast<uint8_t>(address + 3); break;
      case Kind::Branch:  clocks = 4; break;
      case Kind::Jump:    clocks = (info.mode == Mode::Ind) ? 5 : 3; break;
      case Kind::Jsr:
      case Kind::Rts:     clocks = 6; break;
      case Kind::Push:    clocks = 3; break;
      case Kind::Pull:    clocks = 4; break;
      default: break;
    }
    switch (info.op) {
      case Op::Cli: case Op::Plp:
      case Op::Sha: case Op::Shx: case Op::Shy: case Op::Tas: clocks = 0xff; break;
      default: break;
    }
    t[i] = clocks;
  }
  return t;
}

const std::array<uint8_t, 256> kMaxClocks = make_clock_table();

} /* namespace */

/** @brief True if the following clock is an I/O access */
bool Mos6510::io_next(void) const
{
  switch (state_) {
    case State::WriteOperand:
      /* Write replaces the high byte of its address: I/O if that block is in */
      if (US_UNLIKELY(page_crossed_ && is_unstable_store(op_))) return mmu_->is_io(0xd000);
      return mmu_->is_io(addr_);
    case State::AbsiFix:
    case State::IndyFix:
    case State::ReadOperand:
    case State::RmwRead:
    case State::RmwWriteOld:
    case State::RmwWriteNew:
      return mmu_->is_io(addr_);
    case State::JmpIndVecLo:
    case State::JmpIndVecHi:
      return mmu_->is_io(ptr_);
    /* Zero page, stack and vectors */
    case State::ZpiAdd:
    case State::IndxAdd:
    case State::IndxLo:
    case State::IndxHi:
    case State::IndyLo:
    case State::IndyHi:
    case State::JsrDummy:
    case State::JsrPushHi:
    case State::JsrPushLo:
    case State::RtsStackDummy:
    case State::RtsPullLo:
    case State::RtsPullHi:
    case State::RtiStackDummy:
    case State::RtiPullP:
    case State::RtiPullLo:
    case State::RtiPullHi:
    case State::PushWrite:
    case State::PullStackDummy:
    case State::PullRead:
    case State::IntrPushHi:
    case State::IntrPushLo:
    case State::IntrPushP:
    case State::IntrVecLo:
    case State::IntrVecHi:
      return false;
    default:
      return mmu_->is_io(pc_);
  }
}

/**
 * @brief Run a whole instruction at once, for speed only: result is that of tick()
 *
 * Asked at an opcode fetch without an interrupt to take
 *
 * @param left  clocks it may use
 * @return clocks used, 0 with nothing done when it may not fit, reaches the I/O block or needs tick()
 */
unsigned Mos6510::run_instruction(unsigned left)
{
  Mmu & mem = *mmu_;
  const addr_t pc = pc_;
  /* Opcode, operands and dummy reads behind them */
  if (US_UNLIKELY(mem.is_io(pc) || mem.is_io(static_cast<addr_t>(pc + 2)))) return 0;
  const data_t opcode = mem.read_mem(pc);
  if (kMaxClocks[opcode] > left) return 0;
  const OpcodeInfo & info = decode(opcode);
  const data_t lo = mem.read_mem(static_cast<addr_t>(pc + 1));
  const auto hi = [&]() { return static_cast<addr_t>(mem.read_mem(static_cast<addr_t>(pc + 2)) << 8); };
  const auto stack = [&](data_t at) { return static_cast<addr_t>(kBaseAddrStack | at); };

  addr_t next = static_cast<addr_t>(pc + 2);
  addr_t at = 0;
  unsigned clocks = 0;
  bool crossed = false;
  const auto indexed = [&](addr_t base, data_t index) {
    at = static_cast<addr_t>(base + index);
    crossed = ((base ^ at) & 0xff00) != 0;
  };

  /* Address, clocks up to its operand */
  switch (info.mode) {
    case Mode::Zp:  clocks = 2; at = lo; break;
    case Mode::ZpX: clocks = 3; at = static_cast<data_t>(lo + x_); break;
    case Mode::ZpY: clocks = 3; at = static_cast<data_t>(lo + y_); break;
    case Mode::Abs:
      if (info.kind == Kind::Jsr) break; /* High byte is read behind the pushes */
      clocks = 3; at = static_cast<addr_t>(lo | hi()); next++;
      break;
    case Mode::AbsX: clocks = 4; indexed(static_cast<addr_t>(lo | hi()), x_); next++; break;
    case Mode::AbsY: clocks = 4; indexed(static_cast<addr_t>(lo | hi()), y_); next++; break;
    case Mode::IndX:
      clocks = 5;
      at = static_cast<addr_t>(mem.read_mem(static_cast<data_t>(lo + x_)) |
                               (mem.read_mem(static_cast<data_t>(lo + x_ + 1)) << 8));
      break;
    case Mode::IndY:
      clocks = 5;
      indexed(static_cast<addr_t>(mem.read_mem(lo) | (mem.read_mem(static_cast<data_t>(lo + 1)) << 8)), y_);
      break;
    default: break;
  }

  const bool operand = info.kind == Kind::Read || info.kind == Kind::Write || info.kind == Kind::Rmw;
  if (operand && info.mode != Mode::Imm) {
    if (US_UNLIKELY(mem.is_io(at) || (crossed && mem.is_io(static_cast<addr_t>(at - 0x100))))) return 0;
#if US_REU
    if (US_UNLIKELY(at == 0xff00) && info.kind != Kind::Read && bus_.reu() != nullptr) return 0;
#endif
  }

  op_ = info.op;
  switch (info.kind) {
    case Kind::Implied:
      exec_implied();
      next = static_cast<addr_t>(pc + 1);
      clocks = 2;
      break;
    case Kind::Read:
      if (info.mode == Mode::Imm) {
        finish_read(lo);
        clocks = 2;
      } else {
        finish_read(mem.read_mem(at));
        /* Indexed read inside a page ends with its first try */
        if (crossed || clocks < 4 || info.mode == Mode::IndX) clocks++;
      }
      break;
    case Kind::Write:
      mem.write_mem(at, write_value());
      clocks++;
      break;
    case Kind::Rmw: {
      const data_t value = mem.read_mem(at);
      if (US_UNLIKELY(at <= kAddrMemoryLayout)) mem.write_mem(at, value);
      mem.write_mem(at, rmw_value(value));
      clocks += 3;
      break;
    }
    case Kind::Branch:
      clocks = 2;
      if (branch_taken()) {
        const addr_t target = static_cast<addr_t>(next + static_cast<int8_t>(lo));
        clocks += ((target ^ next) & 0xff00) ? 2 : 1;
        next = target;
      }
      break;
    case Kind::Jump:
      if (info.mode == Mode::Ind) {
        const addr_t ptr = static_cast<addr_t>(lo | hi());
        if (US_UNLIKELY(mem.is_io(ptr))) return 0;
        /* High byte comes from the same page */
        next = static_cast<addr_t>(mem.read_mem(ptr) |
          (mem.read_mem(static_cast<addr_t>((ptr & 0xff00) | ((ptr + 1) & 0x00ff))) << 8));
        clocks = 5;
      } else {
        next = at;
      }
      break;
    case Kind::Jsr:
      mem.write_mem(stack(sp_--), static_cast<data_t>(next >> 8));
      mem.write_mem(stack(sp_--), static_cast<data_t>(next));
      next = static_cast<addr_t>(lo | hi());
      clocks = 6;
      break;
    case Kind::Rts: {
      const addr_t to = static_cast<addr_t>(mem.read_mem(stack(static_cast<data_t>(sp_ + 1))) |
                                            (mem.read_mem(stack(static_cast<data_t>(sp_ + 2))) << 8));
      if (US_UNLIKELY(mem.is_io(to))) return 0; /* Dummy read */
      sp_ = static_cast<data_t>(sp_ + 2);
      next = static_cast<addr_t>(to + 1);
      clocks = 6;
      break;
    }
    case Kind::Push:
      mem.write_mem(stack(sp_--), (op_ == Op::Pha) ? a_ : static_cast<data_t>(p_ | kFlagU | kFlagB));
      next = static_cast<addr_t>(pc + 1);
      clocks = 3;
      break;
    case Kind::Pull:
      a_ = mem.read_mem(stack(++sp_));
      set_nz(a_);
      next = static_cast<addr_t>(pc + 1);
      clocks = 4;
      break;
    default:
      return 0;
  }

  pc_ = next;
  insn_pc_ = pc;
  opcode_ = opcode;
  cycle_ = clocks;
  irq_sampled_ = nmi_sampled_ = false;
  return clocks;
}

/** @brief One CPU clock */
template <bool kDebug>
void Mos6510::clock(void)
{
  if (kDebug) bus_.debugger()->access(*this);
  bus_.free_cpu();
  tick();
  bus_.set_ba(bus_.ba());
}

/**
 * @brief One PHI2 cycle with turbo
 *
 * An I/O access starts with a cycle and fills it, clocks left before it are lost. RAM and ROM
 * take one clock. BA low halts reads like at 1 MHz, without bad line timing it holds all I/O
 * accesses and nothing else
 *
 * @tparam kDebug  ask a debugger ahead of every instruction
 */
template <bool kDebug>
void Mos6510::turbo_cycle(void)
{
  unsigned left = kDebug ? std::exchange(turbo_left_, 0) : 0;
  const bool ba = bus_.ba();
  const bool badlines = bus_.turbo_badlines();
  if (left == 0) {
    if (io_next()) {
      if (ba || (badlines && state_writes(state_))) clock<kDebug>();
      return;
    }
    left = bus_.turbo_slots();
  }

  const bool halted = !ba && badlines;
  const bool logged = us_log.instructions || us_log.read_writes || us_log.rom_rw;
  for (;;) {
    if (kDebug && bus_.debugger()->boundary(*this)) {
      turbo_left_ = left;
      return;
    }
    if (!(kDebug && bus_.debugger()->watches()) && state_ == State::Fetch && !halted && !take_interrupt_ && !bus_.nmi_edge() &&
        (!bus_.irq_asserted() || flag(kFlagI)) && US_LIKELY(!logged)) {
      const unsigned used = run_instruction(left);
      left -= used;
      if (kDebug && used != 0) bus_.debugger()->ran();
      if (left == 0) return;
      if (used != 0) continue;
    }
    if (io_next()) return;
    if (US_UNLIKELY(halted) && !state_writes(state_)) return;
#if US_REU
    const bool writes = operand_write_next();
#endif
    clock<kDebug>();
#if US_REU
    if (US_UNLIKELY(bus_.reu() != nullptr) && writes && bus_.reu()->turbo_write(addr_)) return;
#endif
    if (--left == 0 || US_UNLIKELY(jammed_)) return;
  }
}

template void Mos6510::turbo_cycle<false>(void);
template void Mos6510::turbo_cycle<true>(void);

} /* namespace usbsid */

#endif /* US_TURBO */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * debugger.h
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

#pragma once
#ifndef _US_CORE_DEBUGGER_H_
#define _US_CORE_DEBUGGER_H_

#include "types.h"

#if US_DEBUGGER

#include <vector>

#include "bus.h"
#include "constants.h"
#include "mos6510.h"
#include "sidfile.h"

namespace usbsid {

class Machine;

/** @brief Memory to read or write, addresses are those of the CPU that sees it */
enum class DebugMemory : uint8_t {
  Cpu,      /* $0000-$ffff, banked as the CPU has it */
  Ram,      /* $0000-$ffff, also below ROM and I/O */
  Basic,    /* $a000-$bfff, ROMs and I/O whatever is banked in */
  Kernal,   /* $e000-$ffff */
  Chargen,  /* $d000-$dfff */
  Io,       /* $d000-$dfff */
  Reu,      /* RAM expansion from 0 on */
  Drive,    /* $0000-$ffff of the 1541 */
};

/** @brief One block of a snapshot */
struct DebugRead {
  DebugMemory memory = DebugMemory::Cpu;
  uint32_t address = 0;
  data_t * to = nullptr;
  size_t len = 0;
  size_t got = 0;  /* Bytes copied, less past the end, 0 for memory that is not there */
};

enum class DebugRegister : uint8_t { Pc, A, X, Y, Sp, P };

/** @brief What a breakpoint waits for */
enum class DebugBreak : uint8_t {
  Execute,  /* Stops ahead of the instruction */
  Read,     /* Memory: stops behind the instruction, a DMA of the RAM expansion at once */
  Write,
  Access,   /* Read or write */
  Raster,   /* Stops at the first instruction in a line */
  Irq,      /* Stops at the first instruction of the handler */
  Nmi,
};

/** @brief Condition on the byte read or written */
enum class DebugCompare : uint8_t { Any, Equal, NotEqual, Less, Greater };

struct DebugBreakpoint {
  DebugBreak kind = DebugBreak::Execute;
  uint16_t first = 0;  /* Address or raster line */
  uint16_t last = 0;   /* Last address of a range, below first for one address */
  DebugCompare compare = DebugCompare::Any;
  data_t value = 0;
  data_t mask = 0xff;  /* Bits compared */
  bool enabled = true;
};

struct DebugBreakpointState {
  uint32_t id = 0;
  uint64_t hits = 0;
  DebugBreakpoint point;
};

/** @brief How to go on after a stop */
enum class DebugRun : uint8_t {
  Continue,
  Step,       /* One instruction, or entry into an interrupt that is due */
  StepOver,   /* Same with a whole subroutine or interrupt */
  StepOut,    /* Behind the RTS or RTI of the present level */
  ToAddress,
  ToRaster,   /* Following time a line starts */
  Frame,      /* Start of the following frame */
};

enum class DebugReason : uint8_t {
  None,
  Break,       /* Asked for */
  Done,        /* Step or run is over */
  Breakpoint,
  Jam,         /* CPU halted by an opcode during a step or run */
};

/** @brief Last stop */
struct DebugStop {
  uint32_t count = 0;       /* Number of this stop, 0 for none */
  DebugReason reason = DebugReason::None;
  uint32_t breakpoint = 0;  /* First one hit, 0 without */
  DebugBreak kind = DebugBreak::Execute;  /* Of that one, Read or Write for memory */
  addr_t pc = 0;            /* Instruction to run */
  addr_t from = 0;          /* Instruction that caused it: access, or interrupted by IRQ or NMI */
  addr_t address = 0;       /* Accessed */
  data_t value = 0;
  bool dma = false;         /* Accessed by the RAM expansion */
  cycle_t cycle = 0;
};

struct DebugCpu {
  addr_t pc = 0;            /* Instruction to run, or running */
  data_t a = 0, x = 0, y = 0, sp = 0;
  data_t p = 0;             /* Bits as pushed by PHP, without B */
  bool running = false;     /* Inside the instruction at pc, registers may be halfway */
  bool jammed = false;
};

/** @brief State of the machine at one point in time */
struct DebugSnapshot {
  bool stopped = false;     /* By the debugger */
  DebugStop stop;

  DebugCpu cpu;
  cycle_t cycle = 0;        /* Since power on */
  uint64_t frame = 0;
  uint16_t raster = 0;
  uint16_t raster_cycle = 0;  /* 1 based */
  uint8_t irq_sources = 0;  /* See IrqSource */
  uint8_t nmi_sources = 0;  /* See NmiSource */
  bool nmi_edge = false;    /* NMI waits for the CPU */
  bool interrupt_next = false;  /* CPU takes one in place of the instruction at pc */
  bool ba = true;           /* False while the VIC has the bus */
  bool dma = false;         /* RAM expansion has it */
  uint8_t turbo_mhz = 1;
  data_t port_direction = 0;
  data_t port = 0;          /* $0001 as read */
  uint32_t reu_kb = 0;

  struct Sid {
    addr_t base = 0;
    data_t regs[32] = {};   /* As written by the program, 0x1b and 0x1c as calculated for voice 3 */
  };
  uint8_t sids = 0;
  Sid sid[kMaxSids];

  struct Vic {
    data_t regs[64] = {};   /* As read */
    uint16_t raster_irq = 0;
    uint8_t bank = 0;       /* 16 KB block of RAM */
    bool badline = false;
    uint8_t sprite_dma = 0; /* One bit per sprite */
  } vic;

  struct Cia {
    data_t regs[16] = {};   /* As read */
    uint16_t timer_a = 0, timer_b = 0;
    uint16_t latch_a = 0, latch_b = 0;
    data_t irq_flags = 0;   /* Bits 0 to 4 */
    data_t irq_mask = 0;
    bool irq = false;       /* Pulls its line */
  } cia[2];

  bool drive = false;       /* 1541 fitted, following fields are its own */
  DebugCpu drive_cpu;
  uint8_t drive_half_track = 0;  /* 0 for track 1 */
  bool drive_motor = false;
  bool drive_led = false;
};

/**
 * @brief Copy memory without a side effect: nothing is acknowledged, latched or sent
 *
 * Registers of a real or synthesized SID are not read
 *
 * @return bytes copied, less past the end, 0 for memory that is not there (Drive never is)
 */
size_t debug_copy(Machine & machine, DebugMemory memory, uint32_t address, data_t * to, size_t len);

/** @brief Fill a snapshot, apart from stopped, stop and the drive */
void debug_inspect(Machine & machine, DebugSnapshot & to);

/**
 * @brief Breakpoints and steps of the C64 CPU
 *
 * Bus asks it ahead of every CPU cycle while armed() and not at all otherwise. It stops the
 * machine between two instructions, in the middle of a cycle: Bus::run_debug() goes on from there
 */
class Debugger
{
  public:
    explicit Debugger(Machine & machine);

    Debugger(const Debugger &) = delete;
    Debugger & operator=(const Debugger &) = delete;

    /** @brief Add a breakpoint, 0 for a line no VIC has */
    uint32_t add(const DebugBreakpoint & point);
    /** @brief Replace one, hits start over */
    bool change(uint32_t id, const DebugBreakpoint & point);
    bool enable(uint32_t id, bool on);
    bool remove(uint32_t id);
    void clear(void);
    const std::vector<DebugBreakpointState> & breakpoints(void) const { return points_; }

    /** @brief Stop at the following instruction */
    void break_now(void);
    /**
     * @brief Choose the following stop beside breakpoints
     *
     * @param where  address or line
     */
    void go(DebugRun how, uint16_t where = 0);
    /** @brief Halt between two instructions, not counted as a stop */
    void settle(void);
    /** @brief Machine starts over: forget steps, keep breakpoints */
    void restart(void);

    /** @brief True with something to stop for */
    bool armed(void) const { return enabled_ != 0 || mode_ != DebugRun::Continue || pending_ != Pending::None; }
    /** @brief True once the machine has to stand still */
    bool halted(void) const { return halted_; }
    /** @brief True if that is a stop and not settle() */
    bool stopped(void) const { return stopped_; }
    const DebugStop & stop(void) const { return stop_; }

    /* ---- hooks of the machine ---- */

    /** @brief Machine goes on */
    void begin(void);

    /** @brief Start of a cycle, true to stop inside a transfer of the RAM expansion */
    US_ALWAYS_INLINE bool cycle(const Mos6510 & cpu)
    {
      if (US_UNLIKELY(bus_.cycles() >= raster_at_)) raster();
      return US_UNLIKELY(pending_ != Pending::None) && halt_in_transfer(cpu);
    }

    /** @brief Ahead of a CPU clock, true to stop */
    US_ALWAYS_INLINE bool boundary(const Mos6510 & cpu)
    {
      if (!cpu.instruction_done()) { seen_ = false; return false; }
      if (!seen_) {
        seen_ = true;
        if (US_UNLIKELY(every_ || (table_[cpu.pc()] & kExecute) != 0)) instruction(cpu);
      }
      if (US_LIKELY(pending_ == Pending::None)) return false;
      halt(cpu);
      return true;
    }

    /** @brief CPU ran an instruction without a call per clock */
    US_ALWAYS_INLINE void ran(void) { seen_ = false; }

    /** @brief CPU stands still for good */
    void jammed(const Mos6510 & cpu);

    /** @brief True if access() has to see every clock */
    US_ALWAYS_INLINE bool watches(void) const { return watches_; }
    /** @brief Ahead of a CPU clock that is sure to run */
    US_ALWAYS_INLINE void access(const Mos6510 & cpu)
    {
      addr_t addr;
      data_t value;
      bool write;
      if (US_UNLIKELY(watches_) && cpu.next_access(addr, value, write)) memory(addr, value, write, false);
    }
    /** @brief Byte moved by the RAM expansion */
    void dma(addr_t addr, data_t value, bool write) { if (watches_) memory(addr, value, write, true); }

  private:
    enum : uint8_t { kExecute = 1, kRead = 2, kWrite = 4 };
    enum class Pending : uint8_t { None, Settle, Stop };

    void rebuild(void);
    void plan_raster(void);
    void raster(void);
    void instruction(const Mos6510 & cpu);
    void step(const Mos6510 & cpu, bool interrupt);
    void step_over(const Mos6510 & cpu, bool interrupt);
    void memory(addr_t addr, data_t value, bool write, bool dma);
    void halt(const Mos6510 & cpu);
    bool in_transfer(void) const;
    bool halt_in_transfer(const Mos6510 & cpu);
    void note(const DebugStop & stop);
    void done(DebugReason reason);
    DebugBreakpointState * find(uint32_t id);

    Machine & machine_;
    Bus & bus_;

    std::vector<DebugBreakpointState> points_;
    uint32_t last_id_ = 0;
    size_t enabled_ = 0;
    std::vector<uint8_t> table_;   /* What to stop for by address, empty until needed */
    bool watches_ = false;         /* Memory breakpoints */
    bool interrupts_ = false;      /* IRQ or NMI breakpoints */
    bool every_ = false;           /* instruction() for all of them */

    cycle_t raster_at_ = kNever;   /* Cycle a line to stop in starts */
    uint16_t raster_line_ = 0;

    bool seen_ = false;            /* Instruction to run went through instruction() */
    bool interrupt_ = false;       /* An interrupt was due there */
    Pending pending_ = Pending::None;
    DebugStop next_;               /* What pending_ is about */
    bool halted_ = false;
    bool stopped_ = false;
    DebugStop stop_;

    DebugRun mode_ = DebugRun::Continue;
    uint16_t where_ = 0;
    addr_t back_pc_ = 0;           /* StepOver: place a call or interrupt returns to */
    data_t back_sp_ = 0;           /* Same for StepOut: level to leave */
    bool away_ = false;
    bool called_ = false;          /* By JSR */

    static constexpr cycle_t kNever = ~static_cast<cycle_t>(0);
};

} /* namespace usbsid */

#endif /* US_DEBUGGER */

#endif /* _US_CORE_DEBUGGER_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci.h
 * Ultimate Command Interface: registers at $df1c-$df1f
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
#ifndef _US_CART_UCI_H_
#define _US_CART_UCI_H_

#include "types.h"

#if US_UCI

#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace usbsid {

class Bus;
class Mos6581_8580;
class Turbo;
struct UciJob;
struct UciReply;
struct UciWorker;

/** @brief Settings of the command interface */
struct UciConfig {
  bool on = false;
  /** Host folder a program may use, empty for none: no file access at all then */
  std::string dir;
  /** Let a program write, rename and delete in that folder */
  bool write = false;
  /** Time one command may take on the host */
  uint32_t limit_ms = 5000;
};

/**
 * @brief Command interface of an Ultimate cartridge
 *
 * $df1c control and state, $df1d command and identification, $df1e data, $df1f status. A program
 * writes a command, pushes it, reads the reply and accepts it. Mmu asks a SID chip of the tune first
 *
 * Commands that may touch a file run on a thread of their own while the C64 sees a busy interface.
 * Emulation waits for them a short time only (kWaitUs), which keeps a run repeatable on a disk that
 * answers in time and never holds up sound on one that does not
 */
class Uci
{
  public:
    Uci(Bus & bus, const Mos6581_8580 & sid, const Turbo & turbo);
    ~Uci(void);

    Uci(const Uci &) = delete;
    Uci & operator=(const Uci &) = delete;

    /** @brief Take settings once, false when the folder cannot be opened */
    bool configure(const UciConfig & config);

    /** @brief Start over, files are closed */
    void power_on(void);
    /** @brief Reset line: drops a command, files stay open */
    void reset(void);

    /** @brief True for a register address in $df00-$dfff */
    bool answers(addr_t addr) const { return (addr & 0xfc) == 0x1c; }
    data_t io_read(addr_t addr);
    /** @brief Same without moving on: state as of the last access, buffers stay where they are */
    data_t io_peek(addr_t addr) const;
    void io_write(addr_t addr, data_t value);

    /** @brief Run one cycle ahead of the CPU while a command holds it or owes it an interrupt, true to halt it */
    bool cycle(void);

    /** @brief Delay every command on the host, for tests */
    void slow_down(uint32_t ms);

  private:
    enum : size_t { kBufferSize = 896, kStatusSize = 256 };
    enum : unsigned { /* C64 cycles */
      kBusyCycles   = 100,    /* From push or accept to the reply */
      kAbortCycles  = 16,
      kBudgetCycles = 100000, /* kWaitUs is given out again after these */
    };
    enum : int64_t { kWaitUs = 5000 };
    enum : uint32_t { kGraceMs = 1000 }; /* Above limit_ms, for a host call that does not return */

    enum State : uint8_t { kIdle = 0, kBusy = 1, kLast = 2, kMore = 3 };

    enum class Wait : uint8_t { None, Reply, Abort };

    data_t state_byte(void) const;
    bool replied(void) const { return (state_ & kLast) != 0; }
    bool has_data(void) const { return data_at_ < data_len_ && replied() && !abort_; }
    bool has_status(void) const { return status_at_ < status_len_ && replied() && !abort_; }
    void control(data_t value);
    void settle(void);
    void finish(void);
    void idle(void);
    void lines(void);

    void post(bool more);
    bool reply_ready(void);

    Bus & bus_;
    const Mos6581_8580 & sid_;
    const Turbo & turbo_;
    UciConfig config_;

    /* Registers */
    uint8_t state_ = kIdle;
    bool error_ = false;
    bool abort_ = false;
    bool accepted_ = false;
    bool pushed_ = false;
    bool irq_on_ = false;
    bool halt_ = false;       /* CPU stands still until the reply */
    data_t command_[kBufferSize] = {};
    data_t data_[kBufferSize] = {};
    data_t status_[kStatusSize] = {};
    size_t command_at_ = 0;
    size_t data_at_ = 0;
    size_t data_len_ = 0;
    size_t status_at_ = 0;
    size_t status_len_ = 0;

    /* Command on its way */
    Wait wait_ = Wait::None;
    bool no_reply_ = false;
    cycle_t since_ = 0;
    std::shared_ptr<UciWorker> worker_;
    std::unique_ptr<UciReply> reply_;
    uint32_t job_ = 0;        /* Number of the last one */
    bool job_out_ = false;    /* No reply seen */
    cycle_t budget_since_ = 0;
    int64_t budget_us_ = kWaitUs;
    std::chrono::steady_clock::time_point posted_;
};

} /* namespace usbsid */

#endif /* US_UCI */

#endif /* _US_CART_UCI_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * turbo.h
 * CPU turbo with the registers of an Ultimate 64, 1 to 64 MHz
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
#ifndef _US_CORE_TURBO_H_
#define _US_CORE_TURBO_H_

#include "types.h"

namespace usbsid {

/** @brief Turbo Control setting of an Ultimate 64 */
enum class TurboMode : uint8_t {
  Off,        /* 1 MHz, no registers */
  Manual,     /* Fixed speed, no registers */
  Registers,  /* Speed and bad line timing in $d031 */
  EnableBit,  /* Same, only while bit 0 of $d030 is set */
};

/** @brief CPU clocks per PHI2 cycle by index in $d031, table of an Ultimate 64 Elite-II */
constexpr uint8_t kTurboSpeeds[16] = { 1, 2, 3, 4, 6, 8, 10, 12, 14, 16, 20, 24, 32, 40, 48, 64 };

/** @brief Index of a speed in kTurboSpeeds, -1 for none */
constexpr int turbo_speed_index(unsigned mhz)
{
  for (int i = 0; i < 16; i++) {
    if (kTurboSpeeds[i] == mhz) return i;
  }
  return -1;
}

/** @brief Turbo settings, registers start with speed and bad line timing of it at every reset */
struct TurboConfig {
  TurboMode mode = TurboMode::Off;
  /** One of kTurboSpeeds */
  uint8_t mhz = 1;
  /** Halt CPU while VIC holds BA low, like a C64. Without it only I/O accesses wait */
  bool badlines = true;
};

#if US_TURBO

class Bus;

/**
 * @brief Speed control of the CPU
 *
 * Registers answer at $d030, $d031, $d07a and $d07b only, not at their VIC mirrors.
 * Speed changes from the cycle after a write
 */
class Turbo
{
  public:
    explicit Turbo(Bus & bus) : bus_(bus) {}

    /** @brief Apply settings, false for a speed outside kTurboSpeeds: nothing changes */
    bool configure(const TurboConfig & config);
    const TurboConfig & config(void) const { return config_; }

    /** @brief Registers back to the settings */
    void reset(void);

    /** @brief Run at 1 MHz until released, registers keep their values */
    void hold(bool on);

    /** @brief True with registers to serve */
    bool has_registers(void) const { return config_.mode >= TurboMode::Registers; }
    /** @brief True for an address that reads a register */
    bool answers(addr_t addr) const
    {
      return addr == kAddrSpeed || (addr == kAddrEnable && config_.mode == TurboMode::EnableBit);
    }
    data_t io_read(addr_t addr) const;
    void io_write(addr_t addr, data_t value);

    /** @brief Speed the CPU runs at */
    uint8_t mhz(void) const { return running() ? kTurboSpeeds[speed_] : 1; }

  private:
    enum : addr_t {
      kAddrEnable = 0xd030,
      kAddrSpeed  = 0xd031,
      kAddrNormal = 0xd07a, /* SuperCPU: 1 MHz */
      kAddrFast   = 0xd07b, /* SuperCPU: 20 MHz */
    };

    bool running(void) const { return config_.mode != TurboMode::Off && enabled_ && !held_; }
    void apply(void);

    Bus & bus_;
    TurboConfig config_;
    uint8_t speed_ = 0;     /* Index in kTurboSpeeds */
    bool badlines_ = true;
    bool enabled_ = true;   /* Bit 0 of $d030, set in other modes */
    bool held_ = false;
};

#endif /* US_TURBO */

} /* namespace usbsid */

#endif /* _US_CORE_TURBO_H_ */

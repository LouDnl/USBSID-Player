/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * machine.h
 * One assembled C64: RAM, ROMs, PLA, MMU, CPU and the bus that clocks them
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
#ifndef _US_CORE_MACHINE_H_
#define _US_CORE_MACHINE_H_

#include "core/bus.h"
#include "keyboard.h"
#include "mmu.h"
#include "mos6526.h"
#include "mos6569.h"
#include "mos6581_8580.h"
#include "sid_backend.h"
#include "mos6510.h"
#include "mos906114_pla.h"
#include "ram.h"
#include "reu.h"
#include "turbo.h"
#include "cart/uci.h"
#include "debugger.h"
#include "types.h"

namespace usbsid {

class Machine final : public CiaPortObserver
{
  public:
    Machine(void);
    ~Machine(void) = default;

    /* Power on: RAM pattern, PLA to mode 31, CPU through the reset vector */
    void power_on(void);
    /* Reset line only: the RAM keeps its contents */
    void reset(void);

    US_ALWAYS_INLINE void tick(void) { bus_.tick(); }
    void run(cycle_t cycles) US_RAM_ATTR;
    /* Run until the current instruction has finished */
    void step_instruction(void) US_RAM_ATTR;
    US_ALWAYS_INLINE cycle_t cycles(void) const { return bus_.cycles(); }

    Bus & bus(void) { return bus_; }
    Ram & ram(void) { return ram_; }
    Mos906114Pla & pla(void) { return pla_; }
    Mmu & mmu(void) { return mmu_; }
    Mos6510 & cpu(void) { return cpu_; }
    Mos6526 & cia1(void) { return cia1_; }
    Mos6526 & cia2(void) { return cia2_; }
    Mos6569 & vic(void) { return vic_; }
    /* Keyboard is wired to CIA1 */
    Keyboard & keyboard(void) { return keyboard_; }
    Mos6581_8580 & sid(void) { return sid_; }

    /* Swap the SID write backend, default is a null backend */
    void set_sid_backend(SidBackend & backend) { sid_.set_backend(backend); }

    /* Video model retimes the VIC and the TOD dividers */
    void set_video_model(VideoModel model);
    VideoModel video_model(void) const { return vic_.model(); }

#if US_REU
    /**
     * @brief Fit a RAM expansion unit or take it out, off by default
     *
     * Contents start over at every power_on()
     *
     * @param kb     size, see reu_size_valid(), 0 for none
     * @param image  RAM contents at power on, never written back
     * @return false for a wrong size, an image larger than that or without memory, nothing fitted
     */
    bool set_reu(uint32_t kb, ReuImage image = nullptr);
    /** @brief RAM expansion fitted, nullptr for none */
    Reu * reu(void) { return reu_.get(); }
    /** @brief True if a SID chip of the tune sits on the REU registers and gets their accesses */
    bool reu_hidden(void) const;
#endif

#if US_TURBO
    /** @brief Set speed control of the CPU, off by default, false for a wrong speed */
    bool set_turbo(const TurboConfig & config);
    Turbo & turbo(void) { return turbo_; }
#endif

#if US_UCI
    /**
     * @brief Fit the command interface of an Ultimate or take it out, off by default
     *
     * @return false when the folder cannot be opened, nothing fitted
     */
    bool set_uci(const UciConfig & config);
    /** @brief Command interface fitted, nullptr for none */
    Uci * uci(void) { return uci_.get(); }
    /** @brief True if a SID chip of the tune sits on its registers and gets their accesses */
    bool uci_hidden(void) const;
#endif

#if US_DEBUGGER
    /** @brief Breakpoints and steps, without any run_until() is run() */
    Debugger & debugger(void) { return debugger_; }
    /** @brief Run up to a cycle, false once the debugger halts the machine ahead of an instruction */
    bool run_until(cycle_t end);
    /**
     * @brief Run to the end of the instruction the CPU is in, memory and registers can change there
     *
     * @return false when the debugger stopped there
     */
    bool finish_instruction(void);
    /** @brief Write as the CPU would. Call it between two instructions */
    void debug_write(addr_t addr, data_t value);
    /** @brief Same for the I/O block, banked in or not */
    void debug_write_io(addr_t addr, data_t value);
#endif

    /* CIA2 port A carries the VIC bank in its two low bits, inverted */
    void cia_port_changed(uint8_t port, data_t value) override;

  private:
    /* Declaration order is construction order
       (MMU needs RAM and PLA, CPU needs MMU and bus) */
    Ram ram_;
    Mos906114Pla pla_;
    Mmu mmu_;
    Bus bus_;
    Mos6510 cpu_;
    Mos6526 cia1_;
    Mos6526 cia2_;
    Mos6569 vic_;
    /* CIA1 port B bit 4 is wired to the light pen input of the VIC */
    struct LightPenLine final : public CiaPortObserver {
      explicit LightPenLine(Mos6569 & v) : vic(v) {}
      void cia_port_changed(uint8_t port, data_t value) override
      {
        if (port == 1) vic.set_light_pen((value & 0x10) != 0);
      }
      Mos6569 & vic;
    };
    LightPenLine light_pen_;
    Keyboard keyboard_;
    NullSidBackend null_sid_;
    Mos6581_8580 sid_;
#if US_REU
    std::unique_ptr<Reu> reu_;
#endif
#if US_TURBO
    Turbo turbo_{bus_};
#endif
#if US_UCI
    std::unique_ptr<Uci> uci_;
#endif
#if US_DEBUGGER
    Debugger debugger_{*this};
#endif
};

} /* namespace usbsid */

#endif /* _US_CORE_MACHINE_H_ */

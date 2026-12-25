/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * via6522.h
 * MOS 6522 VIA as wired in a 1541: two ports, two timers, handshake lines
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
#ifndef _US_DRIVE_VIA6522_H_
#define _US_DRIVE_VIA6522_H_

#include <stdint.h>

namespace usbsid {

/**
 * @brief 6522 versatile interface adapter
 *
 * Port pins come in through set_pa_pins() and set_pb_pins(), outputs are read back
 * with pa_out() and pb_out() (output bits only, input bits read as 1). Timer 1 runs
 * one shot and free running, timer 2 counts the system clock. The shift register and
 * port B pulse counting are not modelled, a 1541 uses neither
 */
class Via6522
{
  public:
    Via6522(void) { reset(); }

    void reset(void);
    /** @brief One system clock */
    void tick(void);

    uint8_t read(uint8_t reg);
    /** @brief Same without clearing a flag */
    uint8_t peek(uint8_t reg) const { Via6522 copy(*this); return copy.read(reg); }
    void write(uint8_t reg, uint8_t value);

    /** @brief Interrupt line, true while any enabled flag is set */
    bool irq(void) const { return (ifr_ & ier_ & 0x7f) != 0; }

    /* Pins as driven from outside */
    void set_pa_pins(uint8_t v) { pa_pins_ = v; }
    void set_pb_pins(uint8_t v) { pb_pins_ = v; }
    /** @brief CA1 level, flags on the edge chosen in PCR bit 0 */
    void set_ca1(bool high);
    void set_cb1(bool high);

    /** @brief Output levels, a bit is 1 where the pin is an input */
    uint8_t pa_out(void) const { return static_cast<uint8_t>(ora_ | ~ddra_); }
    uint8_t pb_out(void) const { return static_cast<uint8_t>(orb_ | ~ddrb_); }
    uint8_t ddra(void) const { return ddra_; }
    uint8_t ddrb(void) const { return ddrb_; }
    /** @brief CA2 and CB2 output level in the manual output modes, others read 1 */
    bool ca2_out(void) const;
    bool cb2_out(void) const;

    /** @brief Flag a timer or line event from outside, bit as in IFR */
    void set_flag(uint8_t bit) { ifr_ |= bit; }

    /* IFR bits */
    enum : uint8_t {
      kCa2 = 0x01, kCa1 = 0x02, kSr = 0x04, kCb2 = 0x08,
      kCb1 = 0x10, kT2 = 0x20, kT1 = 0x40,
    };

  private:
    uint8_t read_pa(void) const;
    uint8_t read_pb(void) const;

    uint8_t orb_ = 0, ora_ = 0, ddrb_ = 0, ddra_ = 0;
    uint8_t acr_ = 0, pcr_ = 0, ifr_ = 0, ier_ = 0, sr_ = 0;
    uint8_t pa_pins_ = 0xff, pb_pins_ = 0xff;
    bool ca1_ = false, cb1_ = false;

    uint16_t t1_ = 0xffff, t1_latch_ = 0xffff;
    bool t1_armed_ = false;   /* One shot not fired yet */
    bool t1_reload_ = false;  /* Counter wrapped, loads the latch on the next clock */
    uint16_t t2_ = 0xffff;
    uint8_t t2_latch_lo_ = 0xff;
    bool t2_armed_ = false;
};

} /* namespace usbsid */

#endif /* _US_DRIVE_VIA6522_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * via6522.cpp
 * MOS 6522 VIA as wired in a 1541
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

#include "via6522.h"

namespace usbsid {

void Via6522::reset(void)
{
  orb_ = ora_ = ddrb_ = ddra_ = 0;
  acr_ = pcr_ = ifr_ = ier_ = sr_ = 0;
  t1_ = t1_latch_ = 0xffff;
  t2_ = 0xffff;
  t2_latch_lo_ = 0xff;
  t1_armed_ = t1_reload_ = t2_armed_ = false;
}

uint8_t Via6522::read_pa(void) const
{
  return static_cast<uint8_t>((ora_ & ddra_) | (pa_pins_ & ~ddra_));
}

uint8_t Via6522::read_pb(void) const
{
  return static_cast<uint8_t>((orb_ & ddrb_) | (pb_pins_ & ~ddrb_));
}

bool Via6522::ca2_out(void) const
{
  /* PCR bits 3-1: 110 low, 111 high, handshake and pulse modes read as high */
  const uint8_t m = (pcr_ >> 1) & 7;
  return m != 6;
}

bool Via6522::cb2_out(void) const
{
  const uint8_t m = (pcr_ >> 5) & 7;
  return m != 6;
}

void Via6522::set_ca1(bool high)
{
  const bool positive = (pcr_ & 0x01) != 0;
  if (high != ca1_ && high == positive) ifr_ |= kCa1;
  ca1_ = high;
}

void Via6522::set_cb1(bool high)
{
  const bool positive = (pcr_ & 0x10) != 0;
  if (high != cb1_ && high == positive) ifr_ |= kCb1;
  cb1_ = high;
}

void Via6522::tick(void)
{
  /* Timer 1: counts down through 0, flags on the clock after 0, period latch + 2 free running */
  if (t1_ == 0) {
    if (t1_armed_) {
      ifr_ |= kT1;
      if ((acr_ & 0x40) == 0) t1_armed_ = false;
    }
    t1_ = 0xffff;
    t1_reload_ = (acr_ & 0x40) != 0;
  } else if (t1_ == 0xffff && t1_reload_) {
    t1_ = t1_latch_;
    t1_reload_ = false;
  } else {
    t1_--;
  }

  /* Timer 2, system clock only */
  if (t2_ == 0) {
    if (t2_armed_) {
      ifr_ |= kT2;
      t2_armed_ = false;
    }
    t2_ = 0xffff;
  } else {
    t2_--;
  }
}

uint8_t Via6522::read(uint8_t reg)
{
  switch (reg & 0x0f) {
    case 0x0:
      ifr_ &= static_cast<uint8_t>(~(kCb1 | ((pcr_ & 0xa0) == 0x20 ? 0 : kCb2)));
      return read_pb();
    case 0x1:
      ifr_ &= static_cast<uint8_t>(~(kCa1 | ((pcr_ & 0x0a) == 0x02 ? 0 : kCa2)));
      return read_pa();
    case 0xf:
      return read_pa();
    case 0x2: return ddrb_;
    case 0x3: return ddra_;
    case 0x4:
      ifr_ &= static_cast<uint8_t>(~kT1);
      return static_cast<uint8_t>(t1_ & 0xff);
    case 0x5: return static_cast<uint8_t>(t1_ >> 8);
    case 0x6: return static_cast<uint8_t>(t1_latch_ & 0xff);
    case 0x7: return static_cast<uint8_t>(t1_latch_ >> 8);
    case 0x8:
      ifr_ &= static_cast<uint8_t>(~kT2);
      return static_cast<uint8_t>(t2_ & 0xff);
    case 0x9: return static_cast<uint8_t>(t2_ >> 8);
    case 0xa: return sr_;
    case 0xb: return acr_;
    case 0xc: return pcr_;
    case 0xd: return static_cast<uint8_t>((ifr_ & 0x7f) | ((ifr_ & ier_ & 0x7f) ? 0x80 : 0));
    case 0xe: return static_cast<uint8_t>(ier_ | 0x80);
  }
  return 0xff;
}

void Via6522::write(uint8_t reg, uint8_t value)
{
  switch (reg & 0x0f) {
    case 0x0:
      orb_ = value;
      ifr_ &= static_cast<uint8_t>(~(kCb1 | ((pcr_ & 0xa0) == 0x20 ? 0 : kCb2)));
      break;
    case 0x1:
      ora_ = value;
      ifr_ &= static_cast<uint8_t>(~(kCa1 | ((pcr_ & 0x0a) == 0x02 ? 0 : kCa2)));
      break;
    case 0xf: ora_ = value; break;
    case 0x2: ddrb_ = value; break;
    case 0x3: ddra_ = value; break;
    case 0x4:
    case 0x6:
      t1_latch_ = static_cast<uint16_t>((t1_latch_ & 0xff00) | value);
      break;
    case 0x5:
      t1_latch_ = static_cast<uint16_t>((t1_latch_ & 0x00ff) | (value << 8));
      t1_ = t1_latch_;
      t1_armed_ = true;
      t1_reload_ = false;
      ifr_ &= static_cast<uint8_t>(~kT1);
      break;
    case 0x7:
      t1_latch_ = static_cast<uint16_t>((t1_latch_ & 0x00ff) | (value << 8));
      ifr_ &= static_cast<uint8_t>(~kT1);
      break;
    case 0x8: t2_latch_lo_ = value; break;
    case 0x9:
      t2_ = static_cast<uint16_t>((value << 8) | t2_latch_lo_);
      t2_armed_ = true;
      ifr_ &= static_cast<uint8_t>(~kT2);
      break;
    case 0xa: sr_ = value; break;
    case 0xb: acr_ = value; break;
    case 0xc: pcr_ = value; break;
    case 0xd: ifr_ &= static_cast<uint8_t>(~(value & 0x7f)); break;
    case 0xe:
      if (value & 0x80) ier_ |= static_cast<uint8_t>(value & 0x7f);
      else ier_ &= static_cast<uint8_t>(~(value & 0x7f));
      break;
  }
}

} /* namespace usbsid */

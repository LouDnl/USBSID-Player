/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_fetch.h
 * First clock phase accesses of the VIC-II: g-access address and the byte on
 * the VIC bus, what the CPU reads where no chip drives the data bus
 *
 * Header only: Mos6569 and VicLines share it, CMake lists no extra file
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
#ifndef _US_VIC_VIC_FETCH_H_
#define _US_VIC_VIC_FETCH_H_

#include <algorithm>

#include "mmu.h"
#include "types.h"
#include "vic_timing.h"

/* Exact bus byte, embedded builds leave out its flash and its time per raster line */
#if defined(EMBEDDED) && EMBEDDED
#define US_VIC_ROW 0
#else
#define US_VIC_ROW 1
#endif

namespace usbsid {

/** @brief Address of a g-access in display state */
inline addr_t vic_graphics_address(data_t d011, data_t d018, data_t code, uint16_t vc, uint8_t rc)
{
  addr_t at;
  if (d011 & 0x20) {
    at = static_cast<addr_t>(((d018 & 0x08) << 10) | (vc << 3) | rc);
  } else {
    at = static_cast<addr_t>(((d018 & 0x0e) << 10) | (code << 3) | rc);
  }
  if (d011 & 0x40) at &= 0x39ff; /* ECM holds address bits 9 and 10 low */
  return at;
}

/**
 * @brief g-access in display state
 *
 * A cleared BMM reaches the address one cycle late, a set one at once. On 6569R5 a cleared ECM is
 * as late in a bitmap mode. RAM takes a whole address early in the access, character ROM only its
 * low byte: an access that moves from RAM to ROM mixes the low byte of its old address with upper
 * bits of its new one
 * 8565 and 8562 see any change one cycle late and mix nothing
 *
 * @param t  timing of the model
 * @param late  $d011 as the cycle before saw it
 */
inline data_t vic_fetch_graphics(const Mmu & mmu, const VicTiming & t, data_t d011, data_t late, data_t d018,
                                 data_t code, uint16_t vc, uint8_t rc)
{
  if (t.hmos) return mmu.vic_read(vic_graphics_address(late, d018, code, vc, rc));
  if (((d011 ^ late) & 0x20) != 0) {
    const addr_t from = vic_graphics_address(late, d018, code, vc, rc);
    const addr_t to = vic_graphics_address(d011, d018, code, vc, rc);
    if (!mmu.vic_reads_chargen(from) && mmu.vic_reads_chargen(to)) {
      return mmu.vic_read(static_cast<addr_t>((from & 0x00ff) | (to & 0x3f00)));
    }
  }
  const data_t held = (t.quirk == VicQuirk::LateEcm && (d011 & 0x20)) ? 0x60 : 0x20;
  return mmu.vic_read(vic_graphics_address(static_cast<data_t>(d011 | (late & held)), d018, code, vc, rc));
}

/**
 * @brief Idle g-access: $3fff, $39ff with ECM
 *
 * A bad line condition rising in this access pulls address bits low: $38ff on 6569 and 6567,
 * $3807 on 8565 and 8562. ECM arrives as in vic_fetch_graphics()
 */
inline data_t vic_fetch_idle_graphics(const Mmu & mmu, const VicTiming & t, data_t d011, data_t late, bool bad)
{
  if (bad) return mmu.vic_read(t.hmos ? 0x3807 : 0x38ff);
  return mmu.vic_read(((t.hmos ? late : d011) & 0x40) ? 0x39ff : 0x3fff);
}

#if US_VIC_ROW

/**
 * @brief Row counters and matrix line of the VIC, followed in bulk instead of per cycle
 *
 * Mos6569 calls follow() where a bad line condition changes, after the c-accesses and at line
 * end, a read of the bus takes that state on to its own cycle
 */
class VicRow
{
  public:
    void reset(void) { *this = VicRow(); }

    /** @brief Start a line, line 0 starts at the first matrix cell */
    void begin_line(uint16_t raster)
    {
      if (raster == 0) vcbase_ = 0;
      cycle_ = 1;
    }

    /**
     * @brief Follow the line up to a cycle
     *
     * @param end  first cycle left out
     * @param bad  bad line condition of all cycles before it
     * @param ba_fell  cycle BA went low in, c-accesses read $ff for 3 cycles from there
     * @param d018  memory pointers
     * @param mmu  memory the VIC reads, nullptr for none
     */
    void follow(uint16_t end, bool bad, uint16_t ba_fell, data_t d018, const Mmu * mmu)
    {
      while (cycle_ < end) {
        const uint16_t c = cycle_;
        const bool loads = bad && c >= kFirstC && c <= kLastC;
        if (c != kLoadCycle && c != kRowCycle && !loads && (display_ || !bad)) {
          /* Only VC and VMLI count up to the following stop */
          const uint16_t stop = (c < kLoadCycle) ? kLoadCycle
                              : (bad && c < kFirstC) ? kFirstC
                              : (c < kRowCycle) ? kRowCycle : end;
          advance(std::min(stop, end));
          continue;
        }
        if (loads && c == kFirstC && end > kLastC && display_ && c >= ba_fell + 3 && vc_ <= 0x400 - 40 && mmu != nullptr) {
          /* Whole matrix line */
          mmu->vic_read_block(static_cast<addr_t>(((d018 & 0xf0) << 6) + vc_), matrix_, 40);
          advance(kLastC + 1);
          continue;
        }
        advance(static_cast<uint16_t>(c + 1));
        if (bad) display_ = true;
        if (c == kLoadCycle) {
          vc_ = vcbase_;
          vmli_ = 0;
          if (bad) rc_ = 0;
        } else if (c == kRowCycle) {
          end_row(bad);
        }
        if (loads) {
          const bool own = mmu != nullptr && c >= ba_fell + 3;
          matrix_[vmli_] = own ? mmu->vic_read(static_cast<addr_t>(((d018 & 0xf0) << 6) + vc_)) : 0xff;
        }
      }
    }

    /** @brief Follow the rest of a line, arguments as follow() */
    US_ALWAYS_INLINE void end_line(uint16_t cycles, bool bad, uint16_t ba_fell, data_t d018, const Mmu * mmu)
    {
      if (bad || cycle_ != 1) {
        follow(static_cast<uint16_t>(cycles + 1), bad, ba_fell, d018, mmu);
      } else if (display_) {
        /* Nothing happened in it: 40 columns and a row, begin_line() resets the cycle */
        vc_ = static_cast<uint16_t>((vcbase_ + 40) & 0x3ff);
        end_row(false);
      }
    }

    /** @brief Cycle follow() stopped at is an idle access in the graphics columns */
    bool idle_access(void) const { return !display_ && cycle_ >= kFirstG && cycle_ <= kLastG; }

    /**
     * @brief Byte read in the first clock phase of a cycle follow() stopped at
     *
     * @param t  timing of the model
     * @param raster  line number
     * @param c  cycle, 1 based
     * @param regs  registers
     * @param late  $d011 as the cycle before saw it
     * @param bad  bad line condition in this cycle
     * @param sprites  sprite DMA state
     */
    data_t phi1(const Mmu & mmu, const VicTiming & t, uint16_t raster, uint16_t c, const data_t * regs,
                data_t late, bool bad, const VicSprites & sprites) const
    {
      const data_t d011 = regs[0x11], d018 = regs[0x18];
      if (c >= kFirstG && c <= kLastG) {
        if (!display_) return vic_fetch_idle_graphics(mmu, t, d011, late, bad);
        return vic_fetch_graphics(mmu, t, d011, late, d018, matrix_[vmli_], vc_, rc_);
      }
      /* Refresh: 5 rows per line, counting down from $ff in line 0 */
      if (c >= kFirstRefresh && c < kFirstG) {
        return mmu.vic_read(static_cast<addr_t>(0x3f00 | ((0xff - 5 * raster - (c - kFirstRefresh)) & 0xff)));
      }
      /* Sprite n: pointer in slot 2n, second data byte or idle in the following one */
      const int slot = c - t.sprite_fetch + (c < t.sprite_fetch ? t.cycles_per_line : 0);
      if (slot < 16) {
        const int n = slot >> 1;
        const data_t pointer = mmu.vic_read(static_cast<addr_t>(((d018 & 0xf0) << 6) + 0x3f8 + n));
        if ((slot & 1) == 0) return pointer;
        if ((sprites.dma >> n) & 1) {
          return mmu.vic_read(static_cast<addr_t>(pointer * 64 + ((sprites.mcbase[n] + 1) & 63)));
        }
      }
      return mmu.vic_read(0x3fff);
    }

  private:
    static constexpr uint16_t kFirstRefresh = 11;
    static constexpr uint16_t kLoadCycle = 14; /* VC loads */
    static constexpr uint16_t kFirstC = 15;    /* c-accesses */
    static constexpr uint16_t kLastC = 54;
    static constexpr uint16_t kFirstG = 16;    /* g-accesses */
    static constexpr uint16_t kLastG = 55;
    static constexpr uint16_t kRowCycle = 58;  /* RC counts */

    /* Move to a cycle, the g-accesses passed count VC and VMLI in display state */
    void advance(uint16_t to)
    {
      const int first = std::max(cycle_, kFirstG), end = std::min<int>(to, kLastG + 1);
      cycle_ = to;
      if (!display_ || first >= end) return;
      vc_ = static_cast<uint16_t>((vc_ + end - first) & 0x3ff);
      vmli_ = static_cast<uint8_t>(vmli_ + end - first);
    }

    /* Cycle 58: RC 7 ends the row and takes VC over, display state or a bad line counts on */
    void end_row(bool bad)
    {
      if (rc_ == 7) {
        display_ = false;
        vcbase_ = vc_;
      }
      if (display_ || bad) {
        display_ = true;
        rc_ = static_cast<uint8_t>((rc_ + 1) & 7);
      }
    }

    uint16_t cycle_ = 1;   /* First cycle not followed yet */
    uint16_t vcbase_ = 0;
    uint16_t vc_ = 0;
    uint8_t vmli_ = 0;
    uint8_t rc_ = 7;
    bool display_ = false;
    data_t matrix_[40] = { 0 };
};

#endif /* US_VIC_ROW */

} /* namespace usbsid */

#endif /* _US_VIC_VIC_FETCH_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_vsp.h
 * VSP bug: a bad line condition that rises in an idle graphics access moves
 * the RAM address while RAS falls, some C64s mix up memory cells of that access
 *
 * Header only: part of Mos6569, CMake lists no extra file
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
#ifndef _US_VIC_VIC_VSP_H_
#define _US_VIC_VIC_VSP_H_

#include "ram.h"
#include "types.h"
#include "vic_fetch.h"

/* Command line builds only, row state tells idle accesses */
#if US_VIC_ROW && !(defined(WEB) && WEB)
#define US_VIC_VSP 1
#else
#define US_VIC_VSP 0
#endif

#if US_VIC_VSP

namespace usbsid {

/**
 * @brief RAM corruption of a C64 with the VSP bug
 *
 * The low address byte falls from $ff to $07, open rows all end in three ones: only bytes at
 * addresses ending in 7 or f change, each bit takes the value of that bit in another of
 * these bytes in its page. How often it hits differs per machine and temperature, kOneIn and
 * kPagesOneIn are a choice: a program with one VSP per frame gets a hit about 3 times per second
 */
class VicVspBug
{
  public:
    struct Counts {
      uint32_t triggers = 0;  /* Bad lines that rose in an idle access */
      uint32_t hits = 0;      /* Those that disturbed RAM */
      uint32_t bytes = 0;     /* Bytes changed */
    };

    /**
     * @brief Switch on
     *
     * @param ram   memory to disturb, nullptr switches off
     * @param seed  start of the random sequence, same seed and program repeat damage
     */
    void enable(Ram * ram, uint32_t seed)
    {
      ram_ = ram;
      seed_ = seed;
      counts_ = Counts();
      restart();
    }

    bool enabled(void) const { return ram_ != nullptr; }
    const Counts & counts(void) const { return counts_; }

    /** @brief Start the random sequence over, counts stay */
    void restart(void) { state_ = seed_; }

    /** @brief One trigger, some of them hit a few pages */
    void trigger(void)
    {
      counts_.triggers++;
      if (random() % kOneIn != 0) return;
      counts_.hits++;
      for (unsigned page = 0; page < 0x100; page++) {
        const uint32_t r = random();
        if (r % kPagesOneIn != 0) continue;
        const data_t from = ram_->dma_read(fragile(page, r >> 8));
        const addr_t at = fragile(page, r >> 13);
        const data_t bits = static_cast<data_t>(r >> 24);
        const data_t old = ram_->dma_read(at);
        const data_t mixed = static_cast<data_t>((old & ~bits) | (from & bits));
        if (mixed == old) continue;
        ram_->dma_write(at, mixed);
        counts_.bytes++;
      }
    }

  private:
    static constexpr uint32_t kOneIn = 16;       /* Triggers per hit */
    static constexpr uint32_t kPagesOneIn = 64;  /* Pages per page hit */

    /* One of the 32 addresses of a page that end in 7 or f */
    static addr_t fragile(unsigned page, uint32_t n)
    {
      return static_cast<addr_t>((page << 8) | ((n & 0x1f) << 3) | 7);
    }

    /* Counter through a bit mixer: any seed works, neighbours included */
    uint32_t random(void)
    {
      state_ += 0x9e3779b9u;
      uint32_t z = state_;
      z = (z ^ (z >> 16)) * 0x85ebca6bu;
      z = (z ^ (z >> 13)) * 0xc2b2ae35u;
      return z ^ (z >> 16);
    }

    Ram * ram_ = nullptr;
    uint32_t seed_ = 0;
    uint32_t state_ = 0;
    Counts counts_;
};

} /* namespace usbsid */

#endif /* US_VIC_VSP */

#endif /* _US_VIC_VIC_VSP_H_ */

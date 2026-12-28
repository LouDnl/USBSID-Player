/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * reu.h
 * RAM expansion unit: MOS 8726 REC with 128 KB to 16 MB, DMA between C64 and expansion RAM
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
#ifndef _US_MEM_REU_H_
#define _US_MEM_REU_H_

#include "types.h"

#if US_REU

#include <memory>
#include <vector>

namespace usbsid {

class Bus;
class Mmu;
class Mos6510;
class Mos6569;

/** @brief Contents of a RAM expansion at power on */
using ReuImage = std::shared_ptr<const std::vector<data_t>>;

/** @brief Sizes of a RAM expansion: 128, 256 or 512 KB, 1, 2, 4, 8 or 16 MB */
constexpr bool reu_size_valid(uint32_t kb)
{
  return kb >= 128 && kb <= 16384 && (kb & (kb - 1)) == 0;
}

/**
 * @brief RAM expansion unit
 *
 * Registers answer at $df00-$df17 only, like the REU of an Ultimate 64. A real REC repeats them
 * through $dfff, where FM/OPL ($df40-$df7f), more SIDs and other cartridges sit. Mmu asks a SID
 * chip of the tune first: with one at $df00 the registers are out of reach
 *
 * One byte moves per cycle, a swap takes two. CPU is off the bus meanwhile, VIC keeps
 * precedence: a read waits as soon as BA is low, a write still goes through in the first
 * cycle of BA low
 */
class Reu
{
  public:
    Reu(Bus & bus, Mmu & mmu, const Mos6569 & vic) : bus_(bus), mmu_(mmu), vic_(vic) {}
    ~Reu(void);

    Reu(const Reu &) = delete;
    Reu & operator=(const Reu &) = delete;

    /**
     * @brief Fit RAM
     *
     * @param kb     see reu_size_valid()
     * @param image  RAM contents from address 0, rest keeps its power on pattern, nullptr for none
     * @return false for a wrong size, an image that does not fit or without memory
     */
    bool configure(uint32_t kb, ReuImage image);

    /** @brief RAM back to its power on state, image included */
    void power_on(void);
    /** @brief Reset line: registers only */
    void reset(void);

    /** @brief True for an address the registers answer, false while a transfer runs */
    bool answers(addr_t addr) const { return (addr & 0xff) < kDecoded && !active(); }
    data_t io_read(addr_t addr);
    /** @brief Same without clearing status */
    data_t io_peek(addr_t addr) const;
    void io_write(addr_t addr, data_t value);

    /**
     * @brief Run one cycle ahead of the CPU
     *
     * @param cpu  watched for a write to $ff00
     * @return true when the REC has the bus, CPU stands still
     */
    bool cycle(const Mos6510 & cpu);

#if US_TURBO
    /** @brief Take note of a write by a CPU on turbo, true when it starts a transfer: CPU stops at once */
    bool turbo_write(addr_t addr);
#endif

    /** @brief True from start to end of a transfer */
    bool active(void) const { return phase_ > Phase::Armed; }

    uint32_t size_kb(void) const { return size_ >> 10; }

    /** @brief Expansion RAM, size_kb() KB */
    data_t * ram(void) { return ram_.get(); }

  private:
    enum : uint32_t { kDecoded = 0x18 };

    enum class Phase : uint8_t {
      Idle,
      Armed,   /* Waits for a write to $ff00 */
      First,   /* No cycle done */
      Read,    /* Last cycle read C64 memory */
      Write,   /* Last cycle wrote it */
    };

    enum class Mode : uint8_t { ToReu, FromReu, Swap, Verify };

    void start(void);
    bool stalled(void);
    void transfer(void);
    data_t c64_read(void);
    void c64_write(data_t value);
    void advance(void);
    void finish(data_t status);
    void raise_irq(void);
    data_t load(uint32_t addr) const;
    void store(uint32_t addr, data_t value);

    Bus & bus_;
    Mmu & mmu_;
    const Mos6569 & vic_;

    std::unique_ptr<data_t[]> ram_;
    ReuImage image_;
    uint32_t size_ = 0;       /* Bytes fitted */
    uint32_t span_ = 0;       /* Bytes decoded, above size_ no chip answers (256 KB unit) */
    uint32_t wrap_ = 0;       /* Address counter goes back to 0 at this value, bank bits above it stay */

    /* Registers. A write takes the other half from the value written last, autoload goes back to it */
    struct Address {
      addr_t c64 = 0;
      uint32_t reu = 0;
      uint16_t length = 0xffff;
    };
    data_t status_ = 0;
    data_t command_ = 0;
    data_t irq_mask_ = 0;
    data_t control_ = 0;
    Address now_;
    Address written_;

    /* Transfer */
    Phase phase_ = Phase::Idle;
    Mode mode_ = Mode::ToReu;
    uint32_t left_ = 0;       /* Bytes to go */
    data_t from_c64_ = 0;     /* First half of a swap */
    bool second_half_ = false;
    bool failed_ = false;     /* Verify found a difference, one more cycle to go */
    bool done_ = false;
    bool waiting_ = false;    /* VIC has the bus */
    bool late_write_ = false; /* A write went through with BA low */
    bool ff00_next_ = false;  /* CPU writes its operand in this cycle */
    data_t latch_ = 0xff;     /* Last byte on the expansion RAM bus */
};

} /* namespace usbsid */

#endif /* US_REU */

#endif /* _US_MEM_REU_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * mmu.h
 * Address decoding: processor port at $00/$01, PLA bank map, ROMs,
 * color RAM and IO block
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
#ifndef _US_MEM_MMU_H_
#define _US_MEM_MMU_H_

#include "constants.h"
#include "io_device.h"
#include "memory.h"
#include "mos906114_pla.h"
#include "ram.h"
#include "rom.h"
#include "types.h"

namespace usbsid {

class Mos6526;
class Mos6569;
class Mos6581_8580;
#if US_REU
class Reu;
#endif
#if US_TURBO
class Turbo;
#endif
#if US_UCI
class Uci;
#endif

/**
 * @brief C64 memory management
 *
 * CPU uses read() and write(), VIC uses vic_read() (RAM plus character generator, no IO or other ROMs)
 */
class Mmu final : public Memory
{
  public:
    Mmu(Ram & ram, Mos906114Pla & pla);
    ~Mmu(void) override = default;

    void reset(void);

    data_t read(addr_t addr) override US_RAM_ATTR;
    void write(addr_t addr, data_t value) override US_RAM_ATTR;

    /* IO block wiring, real types for the per access chips (vtable thunks sit in flash, XIP stall) */
    void attach_vic(Mos6569 * dev) { vic_ = dev; }
    void attach_sid(Mos6581_8580 * dev) { sid_ = dev; }
    void attach_cia1(Mos6526 * dev) { cia1_ = dev; }
    void attach_cia2(Mos6526 * dev) { cia2_ = dev; }
    void attach_io1(IoDevice * dev) { io1_ = dev; }
    IoDevice * io1(void) const { return io1_; }
    void attach_io2(Mos6581_8580 * dev) { io2_ = dev; }

#if US_REU
    void attach_reu(Reu * reu) { reu_ = reu; }

    /** @brief DMA side of memory: as the CPU sees it, with RAM in place of the processor port */
    data_t rec_read(addr_t addr) { return (addr <= kAddrMemoryLayout) ? ram_.dma_read(addr) : read(addr); }
    void rec_write(addr_t addr, data_t value)
    {
      if (addr <= kAddrMemoryLayout) ram_.dma_write(addr, value);
      else write(addr, value);
    }
#endif

#if US_UCI
    void attach_uci(Uci * uci) { uci_ = uci; }
#endif

#if US_TURBO
    /** @brief Speed registers, nullptr for none */
    void attach_turbo(Turbo * turbo) { turbo_ = turbo; }

    /** @brief True if CPU accesses at this address reach I/O */
    US_ALWAYS_INLINE bool is_io(addr_t addr) const
    {
      return (addr & 0xf000) == 0xd000 && pla_.bank(Zone::IoChar) == Bank::Io;
    }
    /** @brief read() and write() outside the I/O block, without a log */
    US_ALWAYS_INLINE data_t read_mem(addr_t addr)
    {
      if (US_LIKELY(addr > kAddrMemoryLayout)) {
        const Bank bank = pla_.bank_for_page(static_cast<uint8_t>(addr >> 12));
        if (US_LIKELY(bank == Bank::Ram)) return ram_.read(addr);
        if (bank == Bank::Kernal) return roms.kernal[addr - kAddrKernalFirstPage];
      }
      return read(addr);
    }
    US_ALWAYS_INLINE void write_mem(addr_t addr, data_t value)
    {
      if (US_LIKELY(addr > kAddrMemoryLayout)) ram_.write(addr, value);
      else write(addr, value);
    }
#endif

    /**
     * @brief VIC side of memory
     *
     * 16 KB bank from CIA2 port A, character generator at $1000-$1fff of banks 0 and 2
     */
    data_t vic_read(addr_t addr) const US_RAM_ATTR;

    /** @brief Consecutive VIC reads, addresses stay inside the bank */
    void vic_read_block(addr_t addr, data_t * to, size_t n) const;

    /** @brief True if a VIC read at this address hits character ROM */
    US_ALWAYS_INLINE bool vic_reads_chargen(addr_t addr) const
    {
      return (vic_bank_ & 1) == 0 && (addr & 0x3000) == 0x1000 && roms.chargen != nullptr;
    }
    void set_vic_bank(uint8_t bank) { vic_bank_ = static_cast<uint8_t>(bank & 3); }
    uint8_t vic_bank(void) const { return vic_bank_; }

    /* Loaders and the SID register mirror bypass all decoding */
    US_ALWAYS_INLINE data_t dma_read(addr_t addr) const { return ram_.dma_read(addr); }
    US_ALWAYS_INLINE void dma_write(addr_t addr, data_t value) { ram_.dma_write(addr, value); }

#if US_DEBUGGER
    /** @brief What read() returns, without a side effect: nothing is acknowledged, latched or sent */
    data_t peek(addr_t addr);
    /** @brief Same for the I/O block at $d000-$dfff, banked in or not */
    data_t peek_io(addr_t addr);
    /** @brief Write to the I/O block, banked in or not */
    void poke_io(addr_t addr, data_t value) { write_io(addr, value); }
#endif

    /* Processor port */
    US_ALWAYS_INLINE data_t port_dir(void) const { return port_dir_; }
    US_ALWAYS_INLINE data_t port_data(void) const { return port_data_; }
    data_t port_read(void) const US_RAM_ATTR;
    Roms roms;

  private:
    void update_banks(void) US_RAM_ATTR;
    data_t read_io(addr_t addr) US_RAM_ATTR;
    void write_io(addr_t addr, data_t value) US_RAM_ATTR;
    data_t read_rom(Bank bank, addr_t addr) const US_RAM_ATTR;
    Ram & ram_;
    Mos906114Pla & pla_;

    Mos6569 * vic_       = nullptr;
    Mos6581_8580 * sid_  = nullptr;
    Mos6526 * cia1_      = nullptr;
    Mos6526 * cia2_      = nullptr;
    IoDevice * io1_      = nullptr;
    Mos6581_8580 * io2_  = nullptr;
#if US_REU
    Reu * reu_           = nullptr;
#endif
#if US_TURBO
    Turbo * turbo_       = nullptr;
#endif
#if US_UCI
    Uci * uci_           = nullptr;
#endif

    /* Processor port at $0000 (direction) and $0001 (data)
     * Input bits read the pull ups, bits 0 to 2 have them
     * Bit 4 is cassette sense (high with no tape), bits 6 and 7 are not bonded out on a 6510 */
    static constexpr data_t kPortInputHigh = 0x17;
    data_t port_dir_  = 0x00;
    data_t port_data_ = 0x00;

    uint8_t vic_bank_ = 0;
};

} /* namespace usbsid */

#endif /* _US_MEM_MMU_H_ */

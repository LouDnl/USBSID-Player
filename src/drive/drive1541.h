/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * drive1541.h
 * Commodore 1541 floppy drive: 6502, two VIAs, GCR rotation and the IEC bus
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
#ifndef _US_DRIVE_DRIVE1541_H_
#define _US_DRIVE_DRIVE1541_H_

#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "core/bus.h"
#include "d64.h"
#include "memory.h"
#include "mos6510.h"
#include "mos6526.h"
#include "types.h"
#include "via6522.h"

namespace usbsid {

/**
 * @brief 1541 drive, reads a D64 through its own DOS ROM
 *
 * Clocked once per C64 cycle, runs its 6502 at 1 MHz from that. The IEC bus is wired
 * to CIA2 port A of the C64 (ATN out bit 3, CLK out bit 4, DATA out bit 5, CLK in bit 6,
 * DATA in bit 7). The disk is a byte stream per track with 5 speed zones, the head steps
 * in half tracks. The 16 KB DOS ROM is not part of this program, the caller supplies it.
 * Disks are read only
 */
class Drive1541 final : public ClockedDevice, public Memory
{
  public:
    static constexpr size_t kRomSize = 16384;

    Drive1541(Mos6526 & cia2, uint32_t c64_clock_hz);
    ~Drive1541(void) override = default;

    /** @brief 16 KB DOS ROM, false for another size */
    bool load_rom(const uint8_t * data, size_t len);
    bool has_rom(void) const { return rom_ok_; }

    /** @brief Disk in the drive, nullptr for none. The image must outlive the drive */
    void insert(const D64Image * image);
    /** @brief Change disks: the light barrier sees an empty drive for a while first */
    void swap(const D64Image * image);

    /** @brief One C64 cycle, runs 0 or 1 drive cycles */
    void tick(void) override;
    void reset(void) override;
    /** @brief Run the drive alone for some cycles, DOS finishes its start up */
    void warm_up(uint64_t cycles) { for (uint64_t i = 0; i < cycles && rom_ok_; i++) step(); }

    data_t read(addr_t addr) override;
    void write(addr_t addr, data_t value) override;

    /* Inspection */
    /** @brief What read() returns, without its side effects */
    data_t peek(addr_t addr) const;
    Mos6510 & cpu(void) { return cpu_; }
    uint8_t * ram(void) { return ram_; }
    bool led(void) const { return (via2_.pb_out() & 0x08) != 0 && (via2_.ddrb() & 0x08) != 0; }
    bool motor(void) const { return motor_; }
    int half_track(void) const { return half_track_; }
    uint64_t drive_cycles(void) const { return cycles_; }
    /** @brief Bus line levels, true = high (released) */
    bool atn_line(void) const { return atn_line_; }
    bool clk_line(void) const { return clk_line_; }
    bool data_line(void) const { return data_line_; }

    /** @brief GCR bytes of a track, 1 based, empty when there is no disk or no such track */
    const std::vector<uint8_t> & gcr_track(int track);

    /** @brief Size of a track at a speed zone and the sector sizes in bytes */
    static int zone_of(int track);
    static size_t track_bytes(int zone);

  private:
    void step(void);
    void update_iec(void);
    void rotate(void);
    void byte_ready(uint8_t value);
    void build_track(int track);

    Mos6526 & cia2_;
    uint32_t clock_hz_;
    uint64_t acc_ = 0;
    uint64_t cycles_ = 0;

    Bus bus_;
    Mos6510 cpu_;
    Via6522 via1_;
    Via6522 via2_;
    uint8_t ram_[2048];
    uint8_t rom_[kRomSize];
    bool rom_ok_ = false;

    /* IEC, lines true while high */
    bool atn_line_ = true, clk_line_ = true, data_line_ = true;
    bool pins_valid_ = false;
    uint8_t c64_pa_in_ = 0xff;

    /* Disk */
    const D64Image * image_ = nullptr;
    bool light_open_ = false;        /* Empty or changing, write protect sense reads high */
    uint32_t light_timer_ = 0;
    const D64Image * pending_ = nullptr;
    std::vector<std::vector<uint8_t>> tracks_;
    std::vector<bool> built_;
    int half_track_ = 34;            /* Track 18 */
    bool motor_ = false;
    uint8_t stepper_ = 0;
    size_t pos_ = 0;                 /* Byte under the head */
    uint32_t byte_timer_ = 26;
    uint8_t last_byte_ = 0;
    bool sync_ = false;
    uint8_t latch_ = 0;
};

} /* namespace usbsid */

#endif /* _US_DRIVE_DRIVE1541_H_ */

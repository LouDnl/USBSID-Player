/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * mos6569.h
 * MOS 6569 / 6567 video interface controller and its revisions, timing only
 * (no pixel pipeline, no display)
 *
 *   - raster counter and raster interrupt
 *   - bad line condition (steals 40 cycles from the CPU)
 *   - sprite DMA and the cycles it steals
 *   - frame boundary, flushes the SID buffer
 *   - light pen latch and its interrupt
 *
 * Sprite collisions are only emulated with line capture on (C64 display builds),
 * otherwise registers and interrupt bits exist but are never set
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
#ifndef _US_VIC_MOS6569_H_
#define _US_VIC_MOS6569_H_

#include "core/bus.h"
#include "io_device.h"
#include "types.h"
#include "vic_timing.h"
#include "vic_fetch.h"
#include "vic_vsp.h"
#include "vic_lines.h"

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#include <memory>
#endif

namespace usbsid {

class Mmu;

/**
 * @brief Called when the VIC finishes a frame, the SID layer flushes its buffer
 */
class VicFrameObserver
{
  public:
    virtual ~VicFrameObserver(void) = default;
    virtual void vic_frame_ended(void) = 0;
};

class Mos6569 final : public ClockedDevice, public IoDevice
{
  public:
    Mos6569(Bus & bus, VideoModel model = VideoModel::Pal6569);
    ~Mos6569(void) override = default;

    void tick(void) override US_RAM_ATTR;
    void reset(void) override;

    /**
     * @brief Run up to the given tick count, skipping uneventful cycles
     *
     * Per line only BA low (bad line), BA back, the raster compare and the line boundary matter
     * With sprites on the cycles of their DMA logic and the BA edges come on top
     */
    void catch_up(cycle_t target_ticks) US_RAM_ATTR;

    /** @brief Ticks it can be left alone for, at least one */
    uint32_t cycles_to_event(void) const US_RAM_ATTR;

    /**
     * @brief Cycles left until the frame ends (wrap included), running this many lands on the frame boundary
     */
    uint32_t cycles_to_frame_end(void) US_RAM_ATTR;

    /** @brief Cycles actually walked, for tuning */
    cycle_t real_ticks(void) const { return real_ticks_; }

    data_t io_read(addr_t addr) override US_RAM_ATTR;
    void io_write(addr_t addr, data_t value) override US_RAM_ATTR;

    void set_frame_observer(VicFrameObserver * obs) { observer_ = obs; }

    void set_model(VideoModel model);
    VideoModel model(void) const { return model_; }
    const VicTiming & timing(void) const { return *timing_; }

    /** @brief Light pen input (CIA1 PB4), a falling edge latches $d013 and $d014 once per frame */
    void set_light_pen(bool high);

    /* Position in the frame, catches the chip up first (it runs behind the bus) */
    uint16_t raster(void) { catch_up_now(); return raster_; }
    uint16_t cycle_in_line(void) { catch_up_now(); return cycle_; }
    bool badline(void) { catch_up_now(); return badline_; }
    uint64_t frames(void) { catch_up_now(); return frames_; }

    /**
     * @brief Byte the VIC fetched in the current cycle, what an undriven CPU read of $de00-$dfff sees
     *
     * Graphics, idle, refresh and sprite accesses, worked out at the read
     * Embedded builds derive row and column from raster and cycle in cycles 16-55 and give the idle
     * byte in all others
     * Read only, catches the chip up like a register read
     */
    data_t bus_byte(const Mmu & mmu) US_RAM_ATTR;

#if US_REU
    /** @brief True in the cycle that switched DMA of sprite 0 on, asked by the CPU phase of it */
    bool sprite0_dma_began(void) const { return sprite0_began_ == bus_.cycles() + 1; }
#endif

#if US_VIC_ROW
    /** @brief Memory the matrix line is read from, for bus_byte() */
    void attach_mmu(const Mmu * mmu) { mmu_ = mmu; }
#endif

#if US_VIC_VSP
    /** @brief Corrupt RAM on VSP like a C64 with the VSP bug, nullptr for a stable one (default) */
    void set_vsp_bug(Ram * ram, uint32_t seed) { vsp_.enable(ram, seed); }
    const VicVspBug & vsp_bug(void) const { return vsp_; }
#endif

    /* Register state */
    data_t peek(uint8_t reg) const US_RAM_ATTR;

#if US_DEBUGGER
    /** @brief What io_read() returns, without its side effects */
    data_t io_peek(addr_t addr) override
    {
      catch_up_now();
      return peek(static_cast<uint8_t>(addr & 0x3f));
    }
    /** @brief bus_byte() that leaves row state alone */
    data_t peek_bus_byte(const Mmu & mmu);
    /**
     * @brief Line and cycle the CPU runs in
     *
     * @param held  VIC has run that cycle, see Bus::held()
     */
    void position(bool held, uint16_t & line, uint16_t & cycle);
    /** @brief Line that raises the raster interrupt */
    uint16_t raster_compare(void) const { return raster_irq_; }
#endif

    /** @brief Raster counter as $d011/$d012 shows it */
    uint16_t visible_raster(void) const US_RAM_ATTR;
    data_t irq_flags(void) const { return irq_flags_; }
    data_t irq_enable(void) const { return irq_enable_; }
    bool sprite_dma(uint8_t n) const { return ((sprites_.dma >> (n & 7)) & 1) != 0; }

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /**
     * @brief Capture every raster line while running (picture views and dumps only)
     *
     * With capture on the VIC walks every cycle (bad lines, VC/RC, memory accesses, sprites, borders),
     * draws into a 384x272 color index frame and sets the collision registers
     * $d01e and $d01f with their interrupt bits. Costs about a millisecond per frame
     * With capture off nothing of this runs and playback is unchanged
     * The first complete frame is ready one frame wrap after switching on
     *
     * @param on   switch capture on or off
     * @param mmu  memory the VIC reads (bank, character ROM overlay)
     * @param ram  color RAM
     */
    void set_line_capture(bool on, const Mmu * mmu = nullptr, const Ram * ram = nullptr);
    bool line_capture(void) const { return lines_ != nullptr; }

    /** @brief Last complete captured frame, kVicLineW * kVicLineH color indices, nullptr if none */
    const uint8_t * line_frame(void) const { return lines_ ? lines_->frame() : nullptr; }
#if US_DEBUGGER
    /** @brief Same with lines of the running frame on top, false if none */
    bool frame_so_far(std::vector<uint8_t> & to) const
    {
      return lines_ && lines_->so_far(raster_, timing_->lines_per_frame, to);
    }
#endif
#endif

  private:
    enum : data_t {
      kIrqRaster    = 0x01,
      kIrqSpriteBg  = 0x02, /* Set by line capture only */
      kIrqSprite    = 0x04, /* Same */
      kIrqLightpen  = 0x08,
      kIrqAny       = 0x80,
    };

    /* Registers by offset in the $d000 page */
    enum : uint8_t {
      kRegControl1  = 0x11,
      kRegRaster    = 0x12,
      kRegLightPenX = 0x13,
      kRegLightPenY = 0x14,
      kRegSprEnable = 0x15,
      kRegControl2  = 0x16,
      kRegSprYExp   = 0x17,
      kRegMemPtr    = 0x18,
      kRegIrqFlags  = 0x19,
      kRegIrqEnable = 0x1a,
      kRegSprSprCol = 0x1e,
      kRegSprBgCol  = 0x1f,
    };

    void update_irq_line(void) US_RAM_ATTR;
    void raise_irq(data_t source) US_RAM_ATTR;
    void set_raster_irq(uint16_t value) US_RAM_ATTR;
    void check_badline(void) US_RAM_ATTR;
    void update_ba(void) US_RAM_ATTR;
    void latch_light_pen(uint16_t x, bool held);
    void catch_up_now(void) US_RAM_ATTR;
    void skip(uint32_t n) US_RAM_ATTR;
    void start_of_line(void) US_RAM_ATTR;
    void end_of_line(void) US_RAM_ATTR;
    bool sprite_steals_cycle(uint16_t cycle) const US_RAM_ATTR;
    Bus & bus_;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    std::unique_ptr<VicLines> lines_;
    void capture_cycle(void);
#endif
    VideoModel model_ = VideoModel::Pal6569;
    const VicTiming * timing_ = &kVicTiming[0];
    VicFrameObserver * observer_ = nullptr;

    uint16_t cycle_ = 1;       /* 1 .. cycles_per_line */
    cycle_t ticks_ = 0;       /* Ticks advanced */
    cycle_t real_ticks_ = 0;  /* Ticks walked */
    uint16_t raster_ = 0;
    uint16_t raster_irq_ = 0;  /* 9 bits, $d012 and $d011 bit 7 */
    bool raster_held_ = false; /* Compare moves along with the counter, no edge */
    uint64_t frames_ = 0;

    bool badline_ = false;
    bool den_seen_ = false;    /* DEN set somewhere in raster $30 */
    bool ba_ = true;
    bool lp_high_ = true;      /* Light pen input */
    bool lp_latched_ = false;  /* Latched in this frame */

    data_t regs_[0x40] = { 0 };
    data_t irq_flags_ = 0;
    data_t irq_enable_ = 0;

    VicSprites sprites_;

#if US_VIC_ROW
    /* Row state for bus_byte() */
    const Mmu * mmu_ = nullptr;
    VicRow row_;
    uint16_t ba_fell_ = 1;     /* Cycle BA went low in */
    data_t ctrl1_before_ = 0;  /* $d011 before its last write */
    cycle_t ctrl1_ticks_ = 0;  /* Tick of that write */
    void follow_row(uint16_t end) { row_.follow(end, badline_, ba_fell_, regs_[kRegMemPtr], mmu_); }
#endif
#if US_VIC_VSP
    VicVspBug vsp_;
#endif

#if US_REU
    cycle_t sprite0_began_ = 0;  /* ticks_ of the cycle, see sprite0_dma_began() */
#endif
    uint8_t sprite_match_ = 0; /* Enabled sprites whose Y is the current line */

    /* Cycles of a line where sprite DMA pulls BA low, rebuilt when sprite DMA changes (DMA check cycles and cycle 16)
     * Edge list = cycles whose BA differs from the previous cycle (previous line last cycle precedes cycle 1)
     * Sprite windows are 5 cycles wide and 2 apart, they merge, only the union edges count */
    static constexpr uint16_t kMaxLineCycles = 72; /* PAL 63, NTSC 65 */
    bool sprite_ba_low_[kMaxLineCycles] = { false };
    uint8_t sprite_ba_edges_[16] = { 0 };
    uint8_t sprite_ba_nedges_ = 0;
    bool sprite_ba_any_ = false;

    /** @brief Rebuild the two tables above from sprites_.dma */
    void rebuild_sprite_ba(void) US_RAM_ATTR;

    /** @brief Sprite DMA on and off, expansion flip-flop, display and counters of this cycle */
    void update_sprites(void) US_RAM_ATTR;
    void match_sprites(void) US_RAM_ATTR;
    void write_sprite_expand(data_t value) US_RAM_ATTR;
};

} /* namespace usbsid */

#endif /* _US_VIC_MOS6569_H_ */

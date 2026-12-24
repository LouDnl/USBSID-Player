/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * mos6569.cpp
 *
 * Cycle numbers follow Christian Bauer's "The MOS 6567/6569 video
 * controller (VIC-II) and its application in the Commodore 64"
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

#include "mos6569.h"
#include "mmu.h"

#include "util/logging.h"

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#include "mos6510.h"
#endif

namespace usbsid {

namespace {

/* Display window in raster lines, bad lines only occur inside it */
constexpr uint16_t kFirstDisplayLine = 0x30;
constexpr uint16_t kLastDisplayLine  = 0xf7;

/* Bad line: BA low from cycle 12 to 54 inclusive (3 cycles before the first character access)
 * CPU keeps running for the first 3, 40 cycles stolen */
constexpr uint16_t kBadlineBaFirst = 12;
constexpr uint16_t kBadlineBaLast  = 54;

/* Sprite n is fetched in cycles 58+2n and 59+2n, BA goes low 3 cycles earlier, wraps into the following line for the higher sprites */
constexpr uint16_t kSpriteFirstCycle = 58;

/* Sprite bookkeeping cycles: DMA switch on (Y matches) and the line counter that ends DMA */
constexpr uint16_t kSpriteDmaCycle   = 55;
constexpr uint16_t kSpriteCountCycle = 15;

/* Sprites are 21 lines tall, 42 when vertically expanded */
constexpr uint8_t kSpriteHeight = 21;

} /* namespace */

Mos6569::Mos6569(Bus & bus, VideoModel model)
  : bus_(bus)
{
  set_model(model);
  reset();
}

void Mos6569::set_model(VideoModel model)
{
  model_ = model;
  timing_ = &vic_timing(model);
  rebuild_sprite_ba();   /* Windows wrap on the line length */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (lines_) lines_->reset();
#endif
}

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
void Mos6569::set_line_capture(bool on, const Mmu * mmu, const Ram * ram)
{
  if (!on) {
    lines_.reset();
    return;
  }
  if (lines_) {
    if (mmu != nullptr && ram != nullptr) lines_->set_sources(mmu, ram);
    return;
  }
  if (mmu == nullptr || ram == nullptr) return;
  lines_.reset(new VicLines(mmu, ram));
}

/* Finish the line, collisions set the register on a 0 to nonzero change and raise their IRQ once */
void Mos6569::capture_line_end(void)
{
  const VicLineResult r = lines_->end_line(raster_, timing_->cycles_per_line,
                                           timing_->lines_per_frame);
  if (r.sprite_sprite != 0) {
    if (regs_[kRegSprSprCol] == 0) raise_irq(kIrqSprite);
    regs_[kRegSprSprCol] = static_cast<data_t>(regs_[kRegSprSprCol] | r.sprite_sprite);
  }
  if (r.sprite_data != 0) {
    if (regs_[kRegSprBgCol] == 0) raise_irq(kIrqSpriteBg);
    regs_[kRegSprBgCol] = static_cast<data_t>(regs_[kRegSprBgCol] | r.sprite_data);
  }
}
#endif

void Mos6569::reset(void)
{
  ticks_ = bus_.cycles();
  cycle_ = 1;
  raster_ = 0;
  raster_irq_ = 0;
  frames_ = 0;
  badline_ = false;
  den_seen_ = false;
  ba_ = true;

  for (uint8_t i = 0; i < 0x40; i++) regs_[i] = 0;
  /* Values the KERNAL finds on a real machine after reset */
  regs_[kRegControl1] = 0x1b;
  regs_[kRegControl2] = 0xc8;
  regs_[kRegMemPtr]   = 0x14;

  irq_flags_ = 0;
  irq_enable_ = 0;
  lp_high_ = true;
  lp_latched_ = false;

  for (uint8_t i = 0; i < 8; i++) {
    sprite_dma_[i] = false;
    sprite_line_[i] = 0;
    sprite_expand_toggle_[i] = false;
  }
  rebuild_sprite_ba();

  bus_.set_irq(IrqSource::Vic, false);
  bus_.set_ba(true);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (lines_) lines_->reset();
#endif
}

/* interrupts */

void Mos6569::update_irq_line(void)
{
  bus_.set_irq(IrqSource::Vic, (irq_flags_ & irq_enable_ & 0x0f) != 0);
}

void Mos6569::raise_irq(data_t source)
{
  irq_flags_ = static_cast<data_t>(irq_flags_ | source);
  update_irq_line();
}

/* Compare is edge triggered: a new value matching the current line raises at once */
void Mos6569::set_raster_irq(uint16_t value)
{
  if (value == raster_irq_) return;
  raster_irq_ = value;
  if (value == visible_raster()) raise_irq(kIrqRaster);
}

/* light pen */

/**
 * @brief Latch the beam position in $d013 and $d014, once per frame
 *
 * X counts pixels divided by two, 0 lies in cycle 14, the latch adds 2
 * The last raster line latches in its first cycle only. Cycle 1 of line 0 still counts for it,
 * the frame starts one cycle later
 */
void Mos6569::latch_light_pen(uint16_t x)
{
  if (lp_latched_) return;
  const uint16_t last = static_cast<uint16_t>(timing_->lines_per_frame - 1);
  const bool wrap = raster_ == 0 && cycle_ == 1;
  lp_latched_ = !wrap;
  if (raster_ == last && cycle_ > 1) return;
  regs_[kRegLightPenX] = static_cast<data_t>(x);
  regs_[kRegLightPenY] = static_cast<data_t>((wrap ? last : raster_) & 0xff);
  raise_irq(kIrqLightpen);
}

void Mos6569::set_light_pen(bool high)
{
  if (high == lp_high_) return;
  catch_up_now();
  lp_high_ = high;
  if (!high) {
    /* cycle_ is one past the cycle of the falling edge, the cycle the latch works in */
    const uint16_t cpl = timing_->cycles_per_line;
    uint16_t x = static_cast<uint16_t>((cycle_ >= 14) ? 4 * (cycle_ - 14)
                                                      : ((cpl == 63) ? 0xc8 : 0xcc) + 4 * (cycle_ - 1));
    if (cpl == 65 && cycle_ >= 63) x = static_cast<uint16_t>(x - 4); /* X stands still for one cycle */
    latch_light_pen(static_cast<uint16_t>(x + 2));
  }
  bus_.vic_rescheduled();
}

/* bad lines and BA */

void Mos6569::check_badline(void)
{
  /* Bad line: DEN set in the first display line, raster inside the window, low 3 raster bits equal the vertical scroll */
  const data_t yscroll = static_cast<data_t>(regs_[kRegControl1] & 0x07);
  badline_ = den_seen_ &&
             raster_ >= kFirstDisplayLine && raster_ <= kLastDisplayLine &&
             (static_cast<data_t>(raster_ & 0x07) == yscroll);
}

/**
 * @brief Work out the BA low cycles and the upcoming change from each of them
 *
 * Called when sprite DMA changes (cycle 55 or 15)
 */
void Mos6569::rebuild_sprite_ba(void)
{
  const uint16_t line = timing_->cycles_per_line;

  for (uint16_t c = 0; c <= line + 1; c++) sprite_ba_low_[c] = false;
  sprite_ba_any_ = false;

  for (uint8_t n = 0; n < 8; n++) {
    if (!sprite_dma_[n]) continue;
    sprite_ba_any_ = true;

    /* BA low from 3 cycles before the first fetch until the last, higher sprites wrap into the following line */
    const uint16_t first = static_cast<uint16_t>(kSpriteFirstCycle + 2 * n - 3);
    const uint16_t last  = static_cast<uint16_t>(kSpriteFirstCycle + 2 * n + 1);

    for (uint16_t c = first; c <= last; c++) {
      uint16_t wrapped = c;
      while (wrapped > line) wrapped = static_cast<uint16_t>(wrapped - line);
      sprite_ba_low_[wrapped] = true;
    }
  }

  /* Edges of the union: cycles whose BA differs from the previous cycle (before cycle 1 is the last cycle of the previous line) */
  sprite_ba_nedges_ = 0;
  for (uint16_t c = 1; c <= line; c++) {
    const bool before = (c == 1) ? sprite_ba_low_[line] : sprite_ba_low_[c - 1];
    if (sprite_ba_low_[c] != before &&
        sprite_ba_nedges_ < sizeof(sprite_ba_edges_)) {
      sprite_ba_edges_[sprite_ba_nedges_++] = static_cast<uint8_t>(c);
    }
  }
}

bool Mos6569::sprite_steals_cycle(uint16_t cycle) const
{
  return (cycle < kMaxLineCycles) ? sprite_ba_low_[cycle] : false;
}

void Mos6569::update_ba(void)
{
  bool low = false;

  if (badline_ && cycle_ >= kBadlineBaFirst && cycle_ <= kBadlineBaLast) {
    low = true;
  }
  if (!low && sprite_steals_cycle(cycle_)) {
    low = true;
  }

  if (low == ba_) {
    ba_ = !low;
    bus_.set_ba(ba_);
  }
}

/* the clock */

void Mos6569::start_of_line(void)
{
  /* DEN is sampled through the first display line */
  if (raster_ == kFirstDisplayLine) {
    if ((regs_[kRegControl1] & 0x10) != 0) den_seen_ = true;
  } else if (raster_ == 0) {
    den_seen_ = false;
  }

  check_badline();
}

void Mos6569::end_of_line(void)
{
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr)) capture_line_end();
#endif
  raster_ = static_cast<uint16_t>(raster_ + 1);
  if (raster_ >= timing_->lines_per_frame) {
    raster_ = 0;
    lp_latched_ = false;
    ++frames_;
    if (observer_ != nullptr) observer_->vic_frame_ended();
  }
  start_of_line();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr)) {
    uint8_t snap[0x2f];
    for (uint8_t i = 0; i < 0x2f; i++) snap[i] = regs_[i];
    lines_->begin_line(raster_, snap);
  }
#endif
}

/* scheduling */

uint32_t Mos6569::cycles_to_event(void) const
{
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  /* Capture reads memory in the cycle the chip does */
  if (US_UNLIKELY(lines_ != nullptr)) return 1;
#endif
  /* First display line samples DEN on every cycle */
  if (raster_ == kFirstDisplayLine && !den_seen_) return 1;

  /* Line boundary moves the raster, at frame end the SID layer flushes */
  uint16_t next = timing_->cycles_per_line;

  /* Sprites: cycle 55 (DMA switch on, Y matches), cycle 15 (line counter, once DMA is active)
   * and the start/stop edges of each 5 cycle BA pull */
  if (regs_[kRegSprEnable] != 0 && kSpriteDmaCycle >= cycle_ &&
      kSpriteDmaCycle < next) {
    next = kSpriteDmaCycle;
  }

  if (sprite_ba_any_) {
    /* Line counter and end of DMA at cycle 15 */
    if (kSpriteCountCycle >= cycle_ && kSpriteCountCycle < next) {
      next = kSpriteCountCycle;
    }

    /* Where BA changes, sprite_ba_edges_ holds the union edges (windows are 5 cycles wide and 2 apart) */
    for (uint8_t i = 0; i < sprite_ba_nedges_; i++) {
      const uint16_t at = sprite_ba_edges_[i];
      if (at >= cycle_ && at < next) next = at;
    }
  }

  /* BA drops for a bad line and returns after it */
  if (badline_) {
    if (kBadlineBaFirst >= cycle_ && kBadlineBaFirst < next) {
      next = kBadlineBaFirst;
    }
    const uint16_t after = kBadlineBaLast + 1;
    if (after >= cycle_ && after < next) next = after;
  }

  /* Raster compare at the top of the matching line */
  const bool compare_here = (raster_ != 0) ? (raster_ == raster_irq_)
                                           : (raster_irq_ == 0 || !lp_high_);
  if (compare_here) {
    const uint16_t at = (raster_ != 0) ? 1 : 2;
    if (at >= cycle_ && at < next) next = at;
  }

  return static_cast<uint32_t>(next - cycle_ + 1);
}

void Mos6569::skip(uint32_t n)
{
  cycle_ = static_cast<uint16_t>(cycle_ + n);
  ticks_ += n;
}

void Mos6569::catch_up(cycle_t target_ticks)
{
  while (ticks_ < target_ticks) {
    const cycle_t behind = target_ticks - ticks_;
    const uint32_t quiet = cycles_to_event();

    if (quiet > 1) {
      const uint64_t bulk =
        (behind < static_cast<cycle_t>(quiet - 1)) ? behind : (quiet - 1);
      if (bulk != 0) {
        skip(static_cast<uint32_t>(bulk));
        continue;
      }
    }
    tick();
  }
}

uint32_t Mos6569::cycles_to_frame_end(void)
{
  catch_up_now();

  const uint32_t line = timing_->cycles_per_line;
  const uint32_t lines_left =
    static_cast<uint32_t>(timing_->lines_per_frame - 1 - raster_);
  /* Rest of this line, then the whole lines after it */
  return (line - cycle_ + 1) + lines_left * line;
}

void Mos6569::catch_up_now(void)
{
  catch_up(bus_.catch_up_target());
}

void Mos6569::tick(void)
{
  ++ticks_;
  ++real_ticks_;
  /* Raster interrupt at the start of the line, line 0 one cycle later (counter wraps) */
  if (cycle_ == 1 && raster_ != 0) {
    if (raster_ == raster_irq_) raise_irq(kIrqRaster);
  } else if (cycle_ == 2 && raster_ == 0) {
    if (raster_irq_ == 0) raise_irq(kIrqRaster);
    /* A light pen line still low latches again at the top of the frame */
    if (!lp_high_) latch_light_pen((timing_->cycles_per_line == 65) ? 0xd5 : 0xd1);
  }

  /* DEN is sampled while the first display line runs */
  if (raster_ == kFirstDisplayLine && (regs_[kRegControl1] & 0x10) != 0 &&
      !den_seen_) {
    den_seen_ = true;
    check_badline();
  }

  /* Sprite DMA switches on in cycle 55 for each enabled sprite whose Y matches this line */
  if (cycle_ == kSpriteDmaCycle) {
    const data_t enabled = regs_[kRegSprEnable];
    const data_t line    = static_cast<data_t>(raster_ & 0xff);

    bool changed = false;
    for (uint8_t n = 0; n < 8; n++) {
      const data_t sprite_y = regs_[static_cast<uint8_t>(0x01 + 2 * n)];
      if ((enabled & (1u << n)) != 0 && sprite_y == line && !sprite_dma_[n]) {
        sprite_dma_[n] = true;
        sprite_line_[n] = 1; /* First of the 21 sprite lines */
        sprite_expand_toggle_[n] = false;
        changed = true;
      }
    }
    if (changed) rebuild_sprite_ba();
  }

  /* Sprite lines are counted after the fetch windows (sprite 7 runs from cycle 55 into cycle 10 of the following line) */
  if (cycle_ == kSpriteCountCycle) {
    const data_t expand = regs_[kRegSprYExp];
    bool changed = false;
    for (uint8_t n = 0; n < 8; n++) {
      if (!sprite_dma_[n]) continue;
      if ((expand & (1u << n)) != 0) {
        sprite_expand_toggle_[n] = !sprite_expand_toggle_[n];
        if (sprite_expand_toggle_[n]) continue;
      }
      if (++sprite_line_[n] > kSpriteHeight) {
        sprite_dma_[n] = false;
        changed = true;
      }
    }
    if (changed) rebuild_sprite_ba();
  }

  update_ba();

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr)) lines_->step(raster_, cycle_, regs_, badline_);
#endif

  if (++cycle_ > timing_->cycles_per_line) {
    cycle_ = 1;
    end_of_line();
  }
}

/* registers */

/**
 * @brief Raster counter as a read of $d011/$d012 sees it
 *
 * A CPU read follows the VIC phase of its cycle: cycle_ is one past the cycle being executed
 * Line increment is in the first cycle of a line, the wrap from the last line to line 0 is one cycle later
 * A read in cycle 1 shows the previous line, a read at the top of the frame shows the last line for two cycles
 * The raster IRQ for line 0 fires in cycle 2 (see tick())
 * The internal raster_ is unchanged (badline, sprite windows and display window use it)
 */
uint16_t Mos6569::visible_raster(void) const
{
  if (cycle_ == 1) {
    return static_cast<uint16_t>((raster_ != 0) ? (raster_ - 1)
                                                : (timing_->lines_per_frame - 1));
  }
  if (raster_ == 0 && cycle_ == 2) {
    return static_cast<uint16_t>(timing_->lines_per_frame - 1);
  }
  return raster_;
}

data_t Mos6569::bus_byte(const Mmu & mmu)
{
  catch_up_now();
  const data_t ctrl1 = regs_[kRegControl1];
  const data_t memptr = regs_[kRegMemPtr];
  const bool ecm = (ctrl1 & 0x40) != 0;
  const addr_t idle = ecm ? 0x39ff : 0x3fff;

  /* CPU read follows the VIC phase, cycle_ is one past the executing cycle */
  const uint16_t cyc = static_cast<uint16_t>((cycle_ == 1) ? timing_->cycles_per_line : cycle_ - 1);
  const uint16_t line = visible_raster();
  const uint16_t first = static_cast<uint16_t>(kFirstDisplayLine + (ctrl1 & 0x07));

  /* Display state runs 200 lines from the first bad line, g-accesses sit in cycles 16-55 */
  if (!den_seen_ || cyc < 16 || cyc > 55 || line < first || line >= first + 200) {
    return mmu.vic_read(idle);
  }
  const uint16_t y = static_cast<uint16_t>(line - first);
  const uint16_t vc = static_cast<uint16_t>((y >> 3) * 40 + (cyc - 16));
  const uint16_t rc = y & 0x07;

  if ((ctrl1 & 0x20) != 0) { /* bitmap, matrix byte unused */
    const addr_t base = static_cast<addr_t>((memptr & 0x08) << 10);
    return mmu.vic_read(static_cast<addr_t>(base + (vc << 3) + rc));
  }
  const addr_t matrix = static_cast<addr_t>((memptr & 0xf0) << 6);
  data_t glyph = mmu.vic_read(static_cast<addr_t>(matrix + vc));
  if (ecm) glyph &= 0x3f;
  const addr_t chars = static_cast<addr_t>((memptr & 0x0e) << 10);
  return mmu.vic_read(static_cast<addr_t>(chars + (glyph << 3) + rc));
}

data_t Mos6569::peek(uint8_t reg) const
{
  const uint8_t r = static_cast<uint8_t>(reg & 0x3f);
  switch (r) {
    case kRegControl1:
      return static_cast<data_t>((regs_[kRegControl1] & 0x7f) |
                                 ((visible_raster() & 0x100) ? 0x80 : 0x00));
    case kRegRaster:
      return static_cast<data_t>(visible_raster() & 0xff);
    case kRegIrqFlags:
      return static_cast<data_t>(
        irq_flags_ | 0x70 |
        (((irq_flags_ & irq_enable_ & 0x0f) != 0) ? kIrqAny : 0));
    case kRegIrqEnable:
      return static_cast<data_t>(irq_enable_ | 0xf0);
    case kRegControl2:
      return static_cast<data_t>(regs_[r] | 0xc0); /* Unused bits read 1 */
    case kRegMemPtr:
      return static_cast<data_t>(regs_[r] | 0x01);
    default:
      if (r >= 0x2f) return 0xff; /* Unconnected registers read $ff */
      if (r >= 0x20) return static_cast<data_t>(regs_[r] | 0xf0); /* 4 bit colors */
      return regs_[r];
  }
}

data_t Mos6569::io_read(addr_t addr)
{
  catch_up_now();
  const uint8_t r = static_cast<uint8_t>(addr & 0x3f);
  US_LOG_IF(vic_reg_reads, "[R VIC] $%04x:%02x raster %u cycle %u\n", addr,
            peek(r), raster_, cycle_);
  switch (r) {
    case kRegSprSprCol:
    case kRegSprBgCol: {
      /* Collision registers clear on read, only line capture sets them */
      const data_t value = regs_[r];
      regs_[r] = 0;
      return value;
    }
    default:
      return peek(r);
  }
}

void Mos6569::io_write(addr_t addr, data_t value)
{
  catch_up_now();
  const uint8_t r = static_cast<uint8_t>(addr & 0x3f);
  US_LOG_IF(vic_rw, "[W VIC] $%04x:%02x raster %u cycle %u\n", addr, value,
            raster_, cycle_);

  switch (r) {
    case kRegControl1:
      regs_[kRegControl1] = value;
      set_raster_irq(static_cast<uint16_t>((raster_irq_ & 0x00ff) |
                                           ((value & 0x80) ? 0x100 : 0)));
      /* Enabling the display inside the first display line counts
       * cycle_ is one past the cycle of the write: in cycle 1 it belongs to the line before,
       * DEN cleared there is gone before the first display line, DEN set there still counts for it */
      if (raster_ == kFirstDisplayLine) {
        if (cycle_ == 1) den_seen_ = false;
        if ((value & 0x10) != 0) den_seen_ = true;
      } else if (raster_ == kFirstDisplayLine + 1 && cycle_ == 1 && (value & 0x10) != 0) {
        den_seen_ = true;
      }
      check_badline();
      update_ba();
      break;

    case kRegRaster:
      set_raster_irq(static_cast<uint16_t>((raster_irq_ & 0x100) | value));
      break;

    case kRegSprEnable:
    case kRegSprYExp:
      regs_[r] = value;
      break;

    case kRegIrqFlags:
      /* Writing a 1 acknowledges that source */
      irq_flags_ = static_cast<data_t>(irq_flags_ & ~(value & 0x0f));
      update_irq_line();
      break;

    case kRegIrqEnable:
      irq_enable_ = static_cast<data_t>(value & 0x0f);
      update_irq_line();
      break;

    case kRegLightPenX:
    case kRegLightPenY:
    case kRegSprSprCol:
    case kRegSprBgCol:
      break; /* Read only */

    default:
      if (r < 0x2f) regs_[r] = value;
      break;
  }

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr) && r < 0x2f) {
    /* A late bad line halts the CPU in the opcode fetch after this write, without a CPU the bus reads $ff */
    if (r == kRegControl1 && bus_.cpu() != nullptr) lines_->note_fetch(bus_.cpu()->pc());
    lines_->note_write(cycle_, r, value);
  }
#endif

  /* Bus schedule may be outdated */
  bus_.vic_rescheduled();
}

} /* namespace usbsid */

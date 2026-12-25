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

/* Sprite cycles the same on every model, the others count from VicTiming::sprite_fetch */
constexpr uint16_t kSpriteCrunchCycle = 15;  /* A $d017 write in it damages MC */
constexpr uint16_t kSpriteCountCycle  = 16;  /* MCBASE takes MC over, DMA ends at 63 */
constexpr uint16_t kSpriteExpandCycle = 56;  /* Y expansion flip-flop toggles */

/* First of the two cycles that switch DMA on, sprite 0 pulls BA in the same cycle */
constexpr uint16_t kSpriteDmaLead = 3;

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

/* Draw one cycle, collisions set the register on a 0 to nonzero change and raise their IRQ once */
void Mos6569::capture_cycle(void)
{
  const VicCollisions r = lines_->step(*timing_, raster_, cycle_, regs_, badline_, !ba_, sprites_);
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

  raster_held_ = false;
  irq_flags_ = 0;
  irq_enable_ = 0;
  lp_high_ = true;
  lp_latched_ = false;

  sprites_ = VicSprites();
  sprite_match_ = 0;
#if US_REU
  sprite0_began_ = 0;
#endif
  rebuild_sprite_ba();
#if US_VIC_ROW
  row_.reset();
  ba_fell_ = 1;
  ctrl1_before_ = regs_[kRegControl1];
  ctrl1_ticks_ = ticks_;
#endif
#if US_VIC_VSP
  vsp_.restart();
#endif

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

/**
 * @brief Raster compare write
 *
 * Compare runs once per cycle after the counter and is edge triggered: a new value matching this
 * line raises. Written one cycle before a counter step it meets the following line, a match that
 * goes along with the counter is no edge
 */
void Mos6569::set_raster_irq(uint16_t value)
{
  if (value == raster_irq_) return;
  const uint16_t line = visible_raster();
  const bool matched = raster_irq_ == line;
  raster_irq_ = value;
  if (cycle_ == ((raster_ != 0) ? 1 : 2)) {
    raster_held_ = matched && value == raster_;
  } else if (value == line) {
    raise_irq(kIrqRaster);
  }
}

/* light pen */

/**
 * @brief Latch the beam position in $d013 and $d014, once per frame
 *
 * X counts pixels divided by two, 0 lies in cycle 14, the latch adds 2, on 8565 and 8562 1
 * The last raster line latches in its first cycle only. Cycle 1 of line 0 still counts for it,
 * the frame starts one cycle later
 *
 * @param x  position with the latch delay
 * @param held  line is still low at frame start, the only case that interrupts on 6569R1 and 6567R56A
 */
void Mos6569::latch_light_pen(uint16_t x, bool held)
{
  if (lp_latched_) return;
  const uint16_t last = static_cast<uint16_t>(timing_->lines_per_frame - 1);
  const bool wrap = raster_ == 0 && cycle_ == 1;
  lp_latched_ = !wrap;
  if (raster_ == last && cycle_ > 1) return;
  regs_[kRegLightPenX] = static_cast<data_t>(x);
  regs_[kRegLightPenY] = static_cast<data_t>((wrap ? last : raster_) & 0xff);
  if (kVicRevisions && !held &&
      (timing_->quirk == VicQuirk::OldPenIrq || timing_->quirk == VicQuirk::First6569)) return;
  raise_irq(kIrqLightpen);
}

void Mos6569::set_light_pen(bool high)
{
  if (high == lp_high_) return;
  catch_up_now();
  lp_high_ = high;
  /* Latch works one cycle after its edge. In cycle 2 of line 0 the retrigger at frame start comes
   * first, it finds the line low */
  if (!high && !(raster_ == 0 && cycle_ == 2)) {
    /* cycle_ is one past the cycle of the falling edge, the cycle the latch works in */
    const uint16_t cpl = timing_->cycles_per_line;
    uint16_t x = static_cast<uint16_t>((cycle_ >= 14) ? 4 * (cycle_ - 14)
                                                      : ((cpl == 63) ? 0xc8 : 0xcc) + 4 * (cycle_ - 1));
    if (cpl == 65 && cycle_ >= 63) x = static_cast<uint16_t>(x - 4); /* X stands still for one cycle */
    latch_light_pen(static_cast<uint16_t>(x + ((kVicRevisions && timing_->hmos) ? 1 : 2)), false);
  }
  bus_.vic_rescheduled();
}

/* bad lines and BA */

void Mos6569::check_badline(void)
{
  /* Bad line: DEN set in the first display line, raster inside the window, low 3 raster bits equal the vertical scroll */
  const data_t yscroll = static_cast<data_t>(regs_[kRegControl1] & 0x07);
  const bool bad = den_seen_ &&
                   raster_ >= kFirstDisplayLine && raster_ <= kLastDisplayLine &&
                   (static_cast<data_t>(raster_ & 0x07) == yscroll);
#if US_VIC_ROW
  if (bad != badline_) follow_row(cycle_);
#endif
  badline_ = bad;
}

/**
 * @brief Work out the BA low cycles and the upcoming change from each of them
 *
 * Called when sprite DMA changes
 */
void Mos6569::rebuild_sprite_ba(void)
{
  const uint16_t line = timing_->cycles_per_line;

  for (uint16_t c = 0; c <= line + 1; c++) sprite_ba_low_[c] = false;
  sprite_ba_any_ = false;

  for (uint8_t n = 0; n < 8; n++) {
    if (((sprites_.dma >> n) & 1) == 0) continue;
    sprite_ba_any_ = true;

    /* BA low from 3 cycles before the first fetch until the last, higher sprites wrap into the following line */
    const uint16_t first = static_cast<uint16_t>(timing_->sprite_fetch + 2 * n - kSpriteDmaLead);
    const uint16_t last  = static_cast<uint16_t>(timing_->sprite_fetch + 2 * n + 1);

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
#if US_VIC_ROW
    if (low) ba_fell_ = cycle_;
#endif
  }
}

/* sprites */

/* Enabled sprites with Y on this line, runs per line and on writes of the registers it reads */
void Mos6569::match_sprites(void)
{
  const data_t enabled = regs_[kRegSprEnable];
  const data_t line = static_cast<data_t>(raster_ & 0xff);
  sprite_match_ = 0;
  for (uint8_t n = 0; (enabled >> n) != 0; n++) {
    if (((enabled >> n) & 1) != 0 && regs_[1 + 2 * n] == line) {
      sprite_match_ = static_cast<uint8_t>(sprite_match_ | (1u << n));
    }
  }
}

/**
 * @brief Sprite logic of the current cycle
 *
 * DMA is checked in two cycles from sprite_fetch - 3 on, register writes between them count
 * MC is kept as the value after the three accesses of a row, they run from MCBASE on
 */
void Mos6569::update_sprites(void)
{
  if (cycle_ == kSpriteCountCycle) {
    const uint8_t before = sprites_.dma;
    for (uint8_t n = 0; n < 8; n++) {
      if (((sprites_.advance >> n) & 1) == 0) continue;
      sprites_.mcbase[n] = sprites_.mc[n];
      if (sprites_.mcbase[n] == 63) sprites_.dma = static_cast<uint8_t>(sprites_.dma & ~(1u << n));
    }
    if (sprites_.dma != before) rebuild_sprite_ba();
    return;
  }

  const uint16_t check = static_cast<uint16_t>(timing_->sprite_fetch - kSpriteDmaLead);
  const uint8_t start = static_cast<uint8_t>(sprite_match_ & ~sprites_.dma);
  if (start != 0 && (cycle_ == check || cycle_ == check + 1)) {
    for (uint8_t n = 0; n < 8; n++) {
      if (((start >> n) & 1) != 0) sprites_.mcbase[n] = 0;
    }
    sprites_.dma = static_cast<uint8_t>(sprites_.dma | start);
#if US_REU
    if ((start & 1) != 0) sprite0_began_ = ticks_;
#endif
    sprites_.advance = static_cast<uint8_t>(sprites_.advance | start);
    rebuild_sprite_ba();
  }

  if (cycle_ == kSpriteExpandCycle) {
    sprites_.advance = static_cast<uint8_t>(sprites_.advance ^ (sprites_.dma & regs_[kRegSprYExp]));
  }

  if (cycle_ == timing_->sprite_display) {
    sprites_.display = static_cast<uint8_t>((sprites_.display | sprite_match_) & sprites_.dma);
    for (uint8_t n = 0; n < 8; n++) {
      const uint8_t step = ((sprites_.dma >> n) & 1) ? 3 : 0;
      sprites_.mc[n] = static_cast<uint8_t>((sprites_.mcbase[n] + step) & 63);
    }
  }
}

/**
 * @brief $d017 write: a cleared bit holds the expansion flip-flop set
 *
 * In cycle 15 that meets the MC to MCBASE transfer: bits 0, 2 and 4 come out as OR of both,
 * bits 1, 3 and 5 as AND, the sprite goes on at another byte (sprite crunch)
 */
void Mos6569::write_sprite_expand(data_t value)
{
  regs_[kRegSprYExp] = value;
  const uint8_t set = static_cast<uint8_t>(~(value | sprites_.advance));
  if (set == 0) return;
  /* cycle_ is one past the cycle of the write */
  if (cycle_ == kSpriteCrunchCycle + 1) {
    for (uint8_t n = 0; n < 8; n++) {
      if (((set >> n) & 1) == 0) continue;
      const uint8_t base = sprites_.mcbase[n], mc = sprites_.mc[n];
      sprites_.mc[n] = static_cast<uint8_t>((0x2a & base & mc) | (0x15 & (base | mc)));
    }
  }
  sprites_.advance = static_cast<uint8_t>(sprites_.advance | set);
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
  match_sprites();
}

void Mos6569::end_of_line(void)
{
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr)) lines_->end_line(raster_, *timing_);
#endif
#if US_VIC_ROW
  row_.end_line(timing_->cycles_per_line, badline_, ba_fell_, regs_[kRegMemPtr], mmu_);
#endif
  raster_ = static_cast<uint16_t>(raster_ + 1);
  if (raster_ >= timing_->lines_per_frame) {
    raster_ = 0;
    lp_latched_ = false;
    ++frames_;
    if (observer_ != nullptr) observer_->vic_frame_ended();
  }
#if US_VIC_ROW
  row_.begin_line(raster_);
#endif
  start_of_line();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr)) lines_->begin_line(raster_);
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

  /* Sprites: DMA checks on a line one of them starts on. With DMA expansion flip-flop, display
   * and counters, plus the start/stop edges of each 5 cycle BA pull */
  const auto stop = [&](uint16_t at) { if (at >= cycle_ && at < next) next = at; };
  if ((sprite_match_ & ~sprites_.dma) != 0) {
    const uint16_t check = static_cast<uint16_t>(timing_->sprite_fetch - kSpriteDmaLead);
    stop(check);
    stop(static_cast<uint16_t>(check + 1));
  }
  if ((sprites_.dma | sprites_.display) != 0) stop(timing_->sprite_display);

  if (sprite_ba_any_) {
    stop(kSpriteCountCycle);
    if ((sprites_.dma & regs_[kRegSprYExp]) != 0) stop(kSpriteExpandCycle);

    /* Where BA changes, sprite_ba_edges_ holds the union edges (windows are 5 cycles wide and 2 apart) */
    for (uint8_t i = 0; i < sprite_ba_nedges_; i++) {
      stop(sprite_ba_edges_[i]);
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
    if (raster_ == raster_irq_ && !raster_held_) raise_irq(kIrqRaster);
    raster_held_ = false;
  } else if (cycle_ == 2 && raster_ == 0) {
    if (raster_irq_ == 0 && !raster_held_) raise_irq(kIrqRaster);
    raster_held_ = false;
    /* A light pen line still low latches again at the top of the frame */
    if (!lp_high_) latch_light_pen((timing_->cycles_per_line == 63) ? 0xd1 : 0xd5, true);
  }

  /* DEN is sampled while the first display line runs */
  if (raster_ == kFirstDisplayLine && (regs_[kRegControl1] & 0x10) != 0 &&
      !den_seen_) {
    den_seen_ = true;
    check_badline();
  }

#if US_VIC_ROW
  /* c-accesses are over, CPU gets its bus back and may change the matrix */
  if (badline_ && cycle_ == kBadlineBaLast + 1) follow_row(cycle_);
#endif

  if (cycle_ == kSpriteCountCycle || (cycle_ >= 55 && cycle_ <= 59)) update_sprites();

  update_ba();

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr)) capture_cycle();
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
  /* CPU read follows the VIC phase, cycle_ is one past the executing cycle */
  const uint16_t cyc = static_cast<uint16_t>((cycle_ == 1) ? timing_->cycles_per_line : cycle_ - 1);

#if US_VIC_ROW
  if (cycle_ != 1) follow_row(cyc);
  const data_t late = (ctrl1_ticks_ + 1 == ticks_) ? ctrl1_before_ : regs_[kRegControl1];
  return row_.phi1(mmu, *timing_, raster_, cyc, regs_, late, badline_, sprites_);
#else
  const data_t ctrl1 = regs_[kRegControl1];
  const data_t memptr = regs_[kRegMemPtr];
  const bool ecm = (ctrl1 & 0x40) != 0;
  const addr_t idle = ecm ? 0x39ff : 0x3fff;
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
#endif
}

#if US_DEBUGGER
data_t Mos6569::peek_bus_byte(const Mmu & mmu)
{
  catch_up_now();
  const VicRow keep = row_;
  const data_t value = bus_byte(mmu);
  row_ = keep;
  return value;
}

void Mos6569::position(bool held, uint16_t & line, uint16_t & cycle)
{
  catch_up_now();
  line = raster_;
  cycle = cycle_;
  if (!held) return;
  if (cycle > 1) {
    --cycle;
    return;
  }
  cycle = timing_->cycles_per_line;
  line = static_cast<uint16_t>(((line != 0) ? line : timing_->lines_per_frame) - 1);
}
#endif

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
      /* Collision registers clear on read, only capture sets them */
      const data_t value = regs_[r];
      regs_[r] = 0;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      if (US_UNLIKELY(lines_ != nullptr)) lines_->note_clear(value, r == kRegSprSprCol);
#endif
      return value;
    }
    default:
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      if (US_UNLIKELY(lines_ != nullptr)) lines_->note_bus(peek(r));
#endif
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
#if US_VIC_ROW
      ctrl1_before_ = regs_[kRegControl1];
      ctrl1_ticks_ = ticks_;
#endif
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
#if US_VIC_VSP
      if (US_UNLIKELY(vsp_.enabled()) && !badline_) {
        /* cycle_ is one access past this write, a rising bad line took row state there */
        check_badline();
        if (badline_ && row_.idle_access()) vsp_.trigger();
      }
#endif
      check_badline();
      update_ba();
      break;

    case kRegRaster:
      set_raster_irq(static_cast<uint16_t>((raster_irq_ & 0x100) | value));
      break;

    case kRegSprYExp:
      write_sprite_expand(value);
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
      if (r == kRegSprEnable || (r < 0x10 && (r & 1) != 0)) match_sprites();
      break;
  }

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (US_UNLIKELY(lines_ != nullptr)) {
    /* A late bad line halts the CPU in the opcode fetch after this write, without a CPU the bus reads $ff */
    if (r == kRegControl1 && bus_.cpu() != nullptr) lines_->note_fetch(bus_.cpu()->pc());
    lines_->note_write(r, value);
  }
#endif

  /* Bus schedule may be outdated */
  bus_.vic_rescheduled();
}

} /* namespace usbsid */

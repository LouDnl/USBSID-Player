/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_tee.cpp
 * See session_tee.h.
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

#include "session_tee.h"

#include "mos6581_8580.h"

namespace usbsid {

namespace {

/* First register past the real chips, where reSIDfp expects FM/OPL writes
 * ($df40 at local 0x00 is the index port, $df50 at 0x10 the data port) */
constexpr addr_t kFmOplRange = static_cast<addr_t>(kMaxSids * 0x20);
constexpr addr_t kFmOplAddrA = 0xdf40;
constexpr addr_t kFmOplAddrB = 0xdf50;

} /* namespace */

ScopeFanOut::ScopeFanOut(SidBackend & real, SidBackend & shadow)
  : real_(real), shadow_(shadow)
{
  follow_type();
}

void ScopeFanOut::anchor(void)
{
  clock_ = 0;
  anchor_ = (machine_ != nullptr) ? machine_->cycles() : 0;
  ahead_ = 0;
  fresh_ = true;
}

void ScopeFanOut::shadow_wait_(uint32_t cycles)
{
  while (cycles > 0xffffu) {
    shadow_.wait(0xffff);
    cycles -= 0xffffu;
  }
  if (cycles > 0) shadow_.wait(static_cast<uint16_t>(cycles));
}

void ScopeFanOut::catch_up(void)
{
  if (!shadow_on_ || machine_ == nullptr) return;
  const int64_t elapsed = static_cast<int64_t>(machine_->cycles() - anchor_);
  const int64_t gap = elapsed - static_cast<int64_t>(clock_);
  if (gap > 0 && gap <= kMaxCatchUp) {
    shadow_wait_(static_cast<uint32_t>(gap));
    clock_ += static_cast<uint64_t>(gap);
    ahead_ += static_cast<uint64_t>(gap);
  } else if (gap > kMaxCatchUp || gap < -kMaxCatchUp) {
    anchor();
  }
}

uint32_t ScopeFanOut::pending_(uint32_t cycles)
{
  const uint32_t given = (ahead_ < cycles) ? static_cast<uint32_t>(ahead_) : cycles;
  ahead_ -= given;
  return cycles - given;
}

void ScopeFanOut::real_took_time_(void)
{
  if (!shadow_on_) return;
  catch_up();
  ahead_ = 0;
}

void ScopeFanOut::write(addr_t reg, data_t value, uint16_t cycles)
{
  real_.write(reg, value, cycles);
  if (!shadow_on_) return;

  /* The access cost was taken off for hardware, the shadow has no bus */
  uint32_t total = cycles;
  if (machine_ != nullptr) {
    total += machine_->sid().config().access_overhead;
    /* A board with an FM chip sees $df40/$df50 as a chip register, reSIDfp wants them parked */
    const addr_t io = machine_->sid().io_addr();
    if (reg < kFmOplRange && (io == kFmOplAddrA || io == kFmOplAddrB)) {
      reg = static_cast<addr_t>(kFmOplRange + (io & 0x1f));
    } else if (reg < kFmOplRange) {
      /* -f and -fa moved the chips on the board, the shadow has the tune layout */
      reg = machine_->sid().logical_reg(reg);
      if (reg == kSidNotMapped) {
        total = pending_(total);
        ahead_ = 0;
        shadow_wait_(total);
        clock_ += total;
        return;
      }
    }
  }
  /* Delta of real backend spans frame ends that catch_up() gave already */
  total = pending_(total);
  ahead_ = 0;
  if (fresh_ && machine_ != nullptr) {
    /* Time before anchor() is not part of shadow */
    const uint64_t elapsed = static_cast<uint64_t>(machine_->cycles() - anchor_);
    const uint64_t room = elapsed > clock_ ? elapsed - clock_ : 0;
    if (total > room) total = static_cast<uint32_t>(room);
    fresh_ = false;
  }
  while (total > 0xffffu) {
    shadow_.wait(0xffff);
    clock_ += 0xffffu;
    total -= 0xffffu;
  }
  shadow_.write(reg, value, static_cast<uint16_t>(total));
  clock_ += total;
  ++shadow_writes_;
}

data_t ScopeFanOut::read(addr_t reg, uint16_t cycles)
{
  real_took_time_();
  return real_.read(reg, cycles);
}

void ScopeFanOut::note_read(addr_t reg, data_t value, uint16_t cycles)
{
  real_took_time_();
  real_.note_read(reg, value, cycles);
}

void ScopeFanOut::wait(uint16_t cycles)
{
  real_.wait(cycles);
  if (!shadow_on_) return;
  const uint32_t rest = pending_(cycles);
  shadow_wait_(rest);
  clock_ += rest;
}

void ScopeFanOut::flush(void)
{
  real_.flush();
  if (shadow_on_) shadow_.flush();
}

void ScopeFanOut::reset(void)
{
  real_.reset();
  if (!shadow_on_) return;
  shadow_.reset();
  anchor();
}

AudioSinkOptions ScopeTeeSink::default_shadow_options(void)
{
  AudioSinkOptions o;
  o.quality = SoftSidQuality::Fast;
  o.muted = true;
  o.soft_workers = ResidFpSidBackend::default_workers();
  return o;
}

ScopeTeeSink::ScopeTeeSink(std::unique_ptr<SessionSink> real,
                           const AudioSinkOptions & shadow_options)
  : real_(std::move(real)),
    shadow_([&shadow_options]() {
      AudioSinkOptions o = shadow_options;
      o.muted = true;
      return o;
    }()),
    fan_(real_->backend(), shadow_.backend())
{
}

ScopeTeeSink::~ScopeTeeSink(void) = default;

bool ScopeTeeSink::attach(Machine & machine)
{
  machine_ = &machine;
  active_ = false;
  held_ = false;
  fan_.set_shadow(false);
  fan_.bind(&machine);
  /* Shadow first, the real output sets the hardware layout and wins */
  shadow_ok_ = shadow_.attach(machine);
  if (!real_->attach(machine)) return false;
  fan_.follow_type();
  machine.set_sid_backend(fan_);
  return true;
}

bool ScopeTeeSink::prepare(Machine & machine, const SidFile * tune)
{
  if (!real_->prepare(machine, tune)) return false;
  active_ = false;
  fan_.set_shadow(false);
  /* The shadow attaches itself as software SID: access cost 0, idle time on
   * and its own backend. None of that may reach the real output */
  SidConfig & config = machine.sid().config();
  const uint8_t overhead = config.access_overhead;
  const bool idle = config.render_idle;
  shadow_ok_ = shadow_ok_ && shadow_.prepare(machine, tune);
  config.access_overhead = overhead;
  config.render_idle = idle;
  machine.set_sid_backend(fan_);
  return true;
}

void ScopeTeeSink::frame_begin(void)
{
  real_->frame_begin();
  sync_();
}

bool ScopeTeeSink::frame_done(const std::atomic<bool> & stopping)
{
  if (active_) {
    fan_.catch_up();
    shadow_.frame_done(stopping);
  }
  return real_->frame_done(stopping);
}

void ScopeTeeSink::silence(Machine & machine)
{
  real_->silence(machine);
  held_ = true;
  hold_();
}

void ScopeTeeSink::restore(Machine & machine)
{
  real_->restore(machine);
  held_ = false;
  sync_();
}

void ScopeTeeSink::detach(Machine & machine)
{
  real_->detach(machine);
  held_ = true;
  hold_();
}

ScopeWindow ScopeTeeSink::read_scope(int16_t * out, size_t frames, size_t capacity,
                                     int16_t * fm, int16_t * mix) const
{
  if (!want_.load()) {
    /* Sizes only */
    ScopeWindow w = shadow_.read_scope(nullptr, 0, 0);
    w.frames = 0;
    w.fm_used = false;
    return w;
  }
  return shadow_.read_scope(out, frames, capacity, fm, mix);
}

void ScopeTeeSink::sync_(void)
{
  const bool want = want_.load() || tapped_;
  if (want && shadow_ok_ && !held_ && !active_) {
    activate_();
  } else if (!want && (active_ || shadow_.scope())) {
    /* Also after a hold, the shadow still records */
    deactivate_();
  }
}

void ScopeTeeSink::activate_(void)
{
  if (machine_ == nullptr) return;
  shadow_.set_scope(true);
  /* Applies the scope setting and replays the register file */
  shadow_.restore(*machine_);
  fan_.anchor();
  fan_.set_shadow(true);
  active_ = true;
}

void ScopeTeeSink::deactivate_(void)
{
  fan_.set_shadow(false);
  active_ = false;
  shadow_.set_scope(false);
  /* Applies the setting, rings are released */
  shadow_.frame_done(never_);
  if (machine_ != nullptr) shadow_.silence(*machine_);
}

void ScopeTeeSink::hold_(void)
{
  if (!active_) return;
  fan_.set_shadow(false);
  active_ = false;
  if (machine_ != nullptr) shadow_.silence(*machine_);
}

} /* namespace usbsid */

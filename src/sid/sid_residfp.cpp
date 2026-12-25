/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * sid_residfp.cpp
 * Bridges the shape differences described in sid_residfp.h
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

#include "sid_residfp.h"

#include <algorithm>
#include <cmath>

#include "residfp.h"

#include "machine.h"
#include "mos6581_8580.h"

#if US_SOFTSID_THREADS && !defined(RESIDFP_NOISE_CURSOR)
#error "US_SOFTSID_THREADS needs RESIDFP_NOISE_CURSOR (patches/residfp/0003-noise-cursor.patch)"
#endif

namespace usbsid {

namespace {

/* Largest delta the seam can carry, scratch buffers are sized for it once
 * reSIDfp emits at most one sample per cycle, costs 128 KB of host memory */
constexpr size_t kMaxDelta = 0x10000;

/* Output rate bounds for set_speed(). Above ~215 kHz the intermediate rate of the
 * two pass sinc resampler drops below the output rate */
constexpr double kMinOutRate = 4000.0;
constexpr double kMaxOutRate = 192000.0;
constexpr double kMinSpeed = 0.1;
constexpr double kMaxSpeed = 8.0;

/* Registers at or above this are the kFmOplParkBase block (mos6581_8580.cpp)
 * $df40/$df50 with no SID claiming them, kMaxSids * 0x20 is exactly kFmOplParkBase */
constexpr addr_t kFmOplRange = static_cast<addr_t>(kMaxSids * 0x20);

/* Scope frames kept for a reader that falls behind, about a second at 48 kHz. Older ones are dropped */
constexpr size_t kScopeMaxFrames = 0x10000;

#if US_SOFTSID_THREADS
/* Batch limits of the event log, a frontend that takes output every frame flushes long before */
constexpr uint64_t kBatchCycles = 0x20000;
constexpr size_t kBatchEvents = 0x4000;
#endif

} /* namespace */

ResidFpSidBackend::ResidFpSidBackend(void)
{
  ResidFpSidBackend::set_backend_type(SidBackendType::ReSIDfp);
}

ResidFpSidBackend::~ResidFpSidBackend(void)
{
#if US_SOFTSID_THREADS
  /* Render what is logged, the shared dither cursor moves as with one thread */
  flush_();
  pool_stop_();
#endif
  for (uint8_t i = 0; i < kMaxSoftSids; i++) {
    delete sid_[i];
    sid_[i] = nullptr;
  }
}

bool ResidFpSidBackend::configure(uint8_t chips, double clock_hz,
                                  unsigned sample_rate, SoftSidQuality quality,
                                  SoftSidModel model, bool stereo)
{
#if US_SOFTSID_THREADS
  flush_();
  ready_ = false;
  update_mode_();
#else
  ready_ = false;
#endif
  if (chips < 1) chips = 1;
  if (chips > kMaxSoftSids) chips = kMaxSoftSids;
  if (clock_hz <= 0.0 || sample_rate == 0) return false;

  const reSIDfp::SamplingMethod method =
    (quality == SoftSidQuality::Good) ? reSIDfp::RESAMPLE : reSIDfp::DECIMATE;
  const reSIDfp::ChipModel chip_model =
    (model == SoftSidModel::Csg8580) ? reSIDfp::CSG8580 : reSIDfp::MOS6581;

  sample_rate_ = sample_rate;
  out_rate_ = speed_rate_();

  for (uint8_t i = 0; i < chips; i++) {
    if (sid_[i] == nullptr) sid_[i] = new reSIDfp::residfp();
    if (!sid_[i]->setChipModel(chip_model)) return false;
    /* Model first, the sampling parameters are derived from the clock */
    if (!sid_[i]->setSamplingParameters(clock_hz, method,
                                        static_cast<double>(out_rate_))) {
      return false;
    }
    sid_[i]->reset();
    apply_filter_(i, true, filter_);
  }
  /* Drop the chips above the new count */
  for (uint8_t i = chips; i < kMaxSoftSids; i++) {
    delete sid_[i];
    sid_[i] = nullptr;
  }

  chips_ = chips;
  clock_hz_ = clock_hz;
  quality_ = quality;
  stereo_ = stereo;
  /* Chips start Center, see set_pan() */
  for (uint8_t i = 0; i < kMaxSoftSids; i++) pan_[i] = SidPan::Center;
  recompute_pan_headroom();
  scratch_.assign(kMaxDelta, 0);
  mix_.assign(kMaxDelta, 0);
  mix_r_.assign(stereo_ ? kMaxDelta : 0, 0);
  fm_scratch_.assign(stereo_ ? kMaxDelta : 0, 0);
  out_.clear();
  taken_ = 0;
  scope_.clear();
  scope_fm_.clear();
  scope_taken_ = 0;
  produced_ = 0;
  clipped_ = 0;
  fm_writes_ = 0;
  ready_ = true;
#if US_SOFTSID_THREADS
  /* Chips were reset, $17 and $18 read 0 */
  std::fill(std::begin(res_filt_), std::end(res_filt_), 0);
  std::fill(std::begin(mode_vol_), std::end(mode_vol_), 0);
  update_mode_();
#endif
  return true;
}

unsigned ResidFpSidBackend::speed_rate_(void) const
{
  double rate = static_cast<double>(sample_rate_) / speed_;
  if (rate < kMinOutRate) rate = kMinOutRate;
  if (rate > kMaxOutRate) rate = kMaxOutRate;
  return static_cast<unsigned>(std::lround(rate));
}

double ResidFpSidBackend::set_speed(double mult)
{
  if (!(mult > 0.0)) mult = 1.0;
  if (mult < kMinSpeed) mult = kMinSpeed;
  if (mult > kMaxSpeed) mult = kMaxSpeed;
#if US_SOFTSID_THREADS
  flush_();
#endif
  speed_ = mult;
  if (!ready_) return speed();

  const unsigned rate = speed_rate_();
  if (rate == out_rate_) return speed();

  /* Swaps the resampler only, voice/envelope/filter state carries on */
  const reSIDfp::SamplingMethod method =
    (quality_ == SoftSidQuality::Good) ? reSIDfp::RESAMPLE : reSIDfp::DECIMATE;
  for (uint8_t i = 0; i < chips_; i++) {
    if (sid_[i] == nullptr) continue;
    if (!sid_[i]->setSamplingParameters(clock_hz_, method,
                                        static_cast<double>(rate))) {
      /* Put back the chips already switched, keep the old rate. */
      for (uint8_t j = 0; j < i; j++) {
        if (sid_[j] != nullptr) {
          sid_[j]->setSamplingParameters(clock_hz_, method,
                                         static_cast<double>(out_rate_));
        }
      }
      return speed();
    }
  }
  out_rate_ = rate;
  fm_.set_rate(out_rate_);
  return speed();
}

void ResidFpSidBackend::set_filter(const SoftSidFilter & filter)
{
#if US_SOFTSID_THREADS
  flush_();
#endif
  const SoftSidFilter was = filter_;
  filter_ = filter;
  for (uint8_t i = 0; i < chips_; i++) {
    if (sid_[i] != nullptr) apply_filter_(i, false, was);
  }
}

void ResidFpSidBackend::apply_filter_(uint8_t chip, bool all, const SoftSidFilter & was)
{
  reSIDfp::residfp * sid = sid_[chip];
  const SoftSidFilter & f = filter_;
  if (all || f.enabled != was.enabled) sid->enableFilter(f.enabled);
  if (all || f.curve_6581 != was.curve_6581) sid->setFilter6581Curve(f.curve_6581);
  if (all || f.range_6581 != was.range_6581) sid->setFilter6581Range(f.range_6581);
  if (all || f.curve_8580 != was.curve_8580) sid->setFilter8580Curve(f.curve_8580);
  if (all || f.waveforms != was.waveforms) {
    sid->setCombinedWaveforms(
      (f.waveforms == SoftSidWaveforms::Weak)   ? reSIDfp::WEAK :
      (f.waveforms == SoftSidWaveforms::Strong) ? reSIDfp::STRONG : reSIDfp::AVERAGE);
  }
}

void ResidFpSidBackend::set_pan(uint8_t chip, SidPan pan)
{
  if (chip < 1 || chip > kMaxSoftSids) return;
#if US_SOFTSID_THREADS
  flush_();
#endif
  pan_[chip - 1] = pan;
  recompute_pan_headroom();
}

void ResidFpSidBackend::recompute_pan_headroom(void)
{
  uint8_t l = 0, r = 0;
  for (uint8_t i = 0; i < chips_; i++) {
    if (pan_[i] != SidPan::Right)  l++; /* Left or Center */
    if (pan_[i] != SidPan::Left)   r++; /* Right or Center */
  }
  pan_count_l_ = (l > 0) ? l : 1;
  pan_count_r_ = (r > 0) ? r : 1;
}

void ResidFpSidBackend::attach(Machine & machine)
{
#if US_SOFTSID_THREADS
  flush_();
#endif
  machine.set_sid_backend(*this);
  /* Software SID has no access cycle to deduct, see the header */
  machine.sid().config().access_overhead = 0;
  /* Software SID needs the idle time too, see SidConfig::render_idle */
  machine.sid().config().render_idle = true;

  /* Inherit the chips as the tune programmed them, attach can happen after playback started
   * Replay the write mirror $00 to $18 per chip, master volume ($18) and gates survive
   * Envelope positions cannot be inherited */
  Mos6581_8580 & sid = machine.sid();
  for (uint8_t chip = 0; chip < chips_; chip++) {
    if (sid_[chip] == nullptr) continue;
    for (uint8_t reg = 0x00; reg <= 0x18; reg++) {
      const data_t value = sid.peek(static_cast<data_t>((chip << 5) | reg));
      sid_[chip]->write(reg, value);
#if US_SOFTSID_THREADS
      note_reg_(chip, reg, value);
#endif
    }
  }
}

void ResidFpSidBackend::advance(uint32_t cycles)
{
  if (!ready_ || cycles == 0) return;

  cycles_clocked_ += cycles;

  /* Skipped stretch, account the time and clock nothing, see set_render() */
  if (!render_) return;

#if US_SOFTSID_THREADS
  /* Chips clock later on the lanes, see flush_log_() */
  if (threaded_) {
    log_event_(cycles, 0, 0, kEvGap);
    return;
  }
#endif

  uint32_t left = cycles;
  while (left > 0) {
    const uint32_t step = (left > kMaxDelta) ? static_cast<uint32_t>(kMaxDelta)
                                             : left;
    left -= step;

    /* Chip one sets the sample count of this step, the rest are summed onto it
     * Stereo: samples go to mix_ (left), mix_r_ (right) or both per pan_[], hard panning
     * Mono: summed into mix_ only */
    if (scope_on_) sid_[0]->setScopeTap(tap_.data());
    const int n = sid_[0]->clock(step, scratch_.data());
    size_t scope_base = 0;
    if (scope_on_ && n > 0) {
      scope_base = open_scope_(n);
      store_scope_(0, n, scope_base, tap_.data());
    }
    mix_first_(scratch_.data(), n);

    /* Clock every chip each step, most steps produce no samples */
    for (uint8_t c = 1; c < chips_; c++) {
      if (sid_[c] == nullptr) continue;
      if (scope_on_) sid_[c]->setScopeTap(tap_.data());
      const int m = sid_[c]->clock(step, scratch_.data());
      const int k = (m < n) ? m : n;
      if (scope_on_ && k > 0) store_scope_(c, k, scope_base, tap_.data());
      mix_add_(c, scratch_.data(), k);
    }

    if (n <= 0) continue;
    emit_(n);
  }

  reclaim_();
}

size_t ResidFpSidBackend::open_scope_(int n)
{
  const size_t base = scope_.size();
  scope_.resize(base + static_cast<size_t>(n) * scope_voices(), 0);
  scope_fm_.resize(scope_fm_.size() + static_cast<size_t>(n), 0);
  return base;
}

void ResidFpSidBackend::mix_first_(const int16_t * src, int n)
{
  if (stereo_) {
    const bool l0 = (pan_[0] != SidPan::Right);
    const bool r0 = (pan_[0] != SidPan::Left);
    for (int s = 0; s < n; s++) {
      mix_[static_cast<size_t>(s)]   = l0 ? src[s] : 0;
      mix_r_[static_cast<size_t>(s)] = r0 ? src[s] : 0;
    }
  } else {
    for (int s = 0; s < n; s++) mix_[static_cast<size_t>(s)] = src[s];
  }
}

void ResidFpSidBackend::mix_add_(uint8_t chip, const int16_t * src, int k)
{
  if (stereo_) {
    const bool lc = (pan_[chip] != SidPan::Right);
    const bool rc = (pan_[chip] != SidPan::Left);
    if (lc) for (int s = 0; s < k; s++) mix_[static_cast<size_t>(s)]   += src[s];
    if (rc) for (int s = 0; s < k; s++) mix_r_[static_cast<size_t>(s)] += src[s];
  } else {
    for (int s = 0; s < k; s++) mix_[static_cast<size_t>(s)] += src[s];
  }
}

void ResidFpSidBackend::emit_(int n)
{
  /* Divide by the per-channel headroom (chips_ mono, pan_count_l_/pan_count_r_ stereo)
   * See recompute_pan_headroom(). A clamp would distort on loud multi-chip passages
   * The clamp below is a guard with a counter */
  const size_t before = out_.size();
  if (stereo_) {
    for (int s = 0; s < n; s++) {
      int32_t l = mix_[static_cast<size_t>(s)];
      int32_t r = mix_r_[static_cast<size_t>(s)];
      if (pan_count_l_ > 1) l /= static_cast<int32_t>(pan_count_l_);
      if (pan_count_r_ > 1) r /= static_cast<int32_t>(pan_count_r_);
      /* sid_gain_ before the clamp, unity by default, see set_sid_gain() */
      if (sid_gain_ != 1.0f) {
        l = static_cast<int32_t>(std::lround(l * sid_gain_));
        r = static_cast<int32_t>(std::lround(r * sid_gain_));
      }
      if (l > 32767) { l = 32767; clipped_++; } else if (l < -32768) { l = -32768; clipped_++; }
      if (r > 32767) { r = 32767; clipped_++; } else if (r < -32768) { r = -32768; clipped_++; }
      out_.push_back(static_cast<int16_t>(l));
      out_.push_back(static_cast<int16_t>(r));
    }
    /* FM has no pan yet (always center), rendered once as it is stateful
     * Into fm_scratch_ (zeroed first), then added to both channels */
    if (fm_.ready()) {
      std::fill(fm_scratch_.begin(), fm_scratch_.begin() + n, 0);
      fm_.mix_into(fm_scratch_.data(), static_cast<size_t>(n));
      if (scope_on_) {
        std::copy(fm_scratch_.begin(), fm_scratch_.begin() + n,
                  scope_fm_.end() - n);
      }
      for (int s = 0; s < n; s++) {
        const size_t li = before + static_cast<size_t>(s) * 2;
        const int32_t add = fm_scratch_[static_cast<size_t>(s)];
        int32_t l = static_cast<int32_t>(out_[li]) + add;
        int32_t r = static_cast<int32_t>(out_[li + 1]) + add;
        if (l > 32767) { l = 32767; clipped_++; } else if (l < -32768) { l = -32768; clipped_++; }
        if (r > 32767) { r = 32767; clipped_++; } else if (r < -32768) { r = -32768; clipped_++; }
        out_[li]     = static_cast<int16_t>(l);
        out_[li + 1] = static_cast<int16_t>(r);
      }
    }
  } else {
    for (int s = 0; s < n; s++) {
      int32_t v = mix_[static_cast<size_t>(s)];
      if (chips_ > 1) v /= static_cast<int32_t>(chips_);
      if (sid_gain_ != 1.0f) v = static_cast<int32_t>(std::lround(v * sid_gain_));
      if (v > 32767) { v = 32767; clipped_++; }
      else if (v < -32768) { v = -32768; clipped_++; }
      out_.push_back(static_cast<int16_t>(v));
    }
    /* Sum FM onto the SID voices, built once a tune writes to it */
    if (fm_.ready()) {
      /* FM trace of this step sits at end of scope_fm_ */
      int16_t * tap = scope_on_ ? scope_fm_.data() + (scope_fm_.size() - static_cast<size_t>(n))
                                : nullptr;
      fm_.mix_into(out_.data() + before, static_cast<size_t>(n), tap);
    }
  }
  produced_ += static_cast<uint64_t>(n);
}

void ResidFpSidBackend::reclaim_(void)
{
  /* Reclaim handed out space when worth the move
   * taken_ counts frames, out_ elements (channels() per frame) */
  const size_t taken_elems = taken_ * channels();
  if (taken_ > 0 && taken_elems >= out_.size() / 2 && taken_ > 4096) {
    out_.erase(out_.begin(), out_.begin() + static_cast<long>(taken_elems));
    taken_ = 0;
  }

  /* Same for the scope frames, after dropping unread ones */
  if (scope_on_) {
    const size_t v = scope_voices();
    const size_t waiting = scope_.size() / v - scope_taken_;
    if (waiting > kScopeMaxFrames) scope_taken_ += waiting - kScopeMaxFrames;
    if (scope_taken_ > 4096 && scope_taken_ * v >= scope_.size() / 2) {
      scope_.erase(scope_.begin(),
                   scope_.begin() + static_cast<long>(scope_taken_ * v));
      scope_fm_.erase(scope_fm_.begin(),
                      scope_fm_.begin() + static_cast<long>(scope_taken_));
      scope_taken_ = 0;
    }
  }
}

void ResidFpSidBackend::store_scope_(uint8_t chip, int count, size_t base, const int16_t * src)
{
  const size_t v = scope_voices();
  int16_t * dst = scope_.data() + base + 3u * chip;
  for (int s = 0; s < count; s++, dst += v, src += 3) {
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
  }
}

unsigned ResidFpSidBackend::default_workers(void)
{
#if US_SOFTSID_THREADS
  return std::min(4u, std::thread::hardware_concurrency() / 2u);
#else
  return 0;
#endif
}

#if US_SOFTSID_THREADS
void ResidFpSidBackend::log_event_(uint32_t cycles, addr_t reg, data_t value, uint8_t kind)
{
  if (cycles == 0 && kind == kEvGap) return;
  log_.push_back({ cycles, reg, value, kind });
  log_cycles_ += cycles;
  log_steps_ += (static_cast<size_t>(cycles) + kMaxDelta - 1) / kMaxDelta;
  if (log_cycles_ >= kBatchCycles || log_.size() >= kBatchEvents) flush_log_();
}

void ResidFpSidBackend::flush_log_(void)
{
  /* Dither cursor per step and chip in one thread clock order: chip 1 to chip N each step
   * Register writes between steps change draws per cycle, see note_reg_() */
  int * shared = sid_[0]->sharedNoiseCursor();
  int cursor = *shared;
  for (uint8_t c = 0; c < chips_; c++) {
    lanes_[c].counts.resize(log_steps_);
    lanes_[c].cursor_at.resize(log_steps_);
  }
  size_t k = 0;
  for (const SoftEvent & ev : log_) {
    uint32_t left = ev.cycles;
    while (left > 0) {
      const uint32_t step = (left > kMaxDelta) ? static_cast<uint32_t>(kMaxDelta) : left;
      left -= step;
      for (uint8_t c = 0; c < chips_; c++) {
        if (sid_[c] == nullptr) continue;
        lanes_[c].cursor_at[k] = cursor;
        cursor = (cursor + noise_draws_(c) * static_cast<int>(step)) & 0x3ff;
      }
      k++;
    }
    if (ev.kind == kEvSid) {
      note_reg_(static_cast<uint8_t>(ev.reg >> 5), static_cast<uint8_t>(ev.reg & 0x1f), ev.value);
    }
  }

  /* Clock: lane 0 on calling thread, lanes 1 and up on workers */
  for (uint8_t c = 0; c < chips_; c++) {
    if (sid_[c] != nullptr) sid_[c]->setNoiseCursor(&lanes_[c].cursor);
  }
  if (!pool_.empty()) {
    {
      std::lock_guard<std::mutex> lk(pool_lock_);
      pool_pending_ = static_cast<unsigned>(pool_.size());
      ++pool_gen_;
    }
    pool_go_.notify_all();
  }
  render_lane_(0);
  if (!pool_.empty()) {
    std::unique_lock<std::mutex> lk(pool_lock_);
    pool_done_.wait(lk, [this] { return pool_pending_ == 0; });
  }
  for (uint8_t c = 0; c < chips_; c++) {
    if (sid_[c] != nullptr) sid_[c]->setNoiseCursor(nullptr);
  }
  *shared = cursor;

  /* Mix in log order, same steps, order and FM points as advance() and write() */
  for (uint8_t c = 0; c < chips_; c++) lane_read_[c] = 0;
  k = 0;
  for (const SoftEvent & ev : log_) {
    if (ev.cycles > 0) {
      uint32_t left = ev.cycles;
      while (left > 0) {
        const uint32_t step = (left > kMaxDelta) ? static_cast<uint32_t>(kMaxDelta) : left;
        left -= step;

        const SoftLane & first = lanes_[0];
        const int n = first.counts[k];
        size_t scope_base = 0;
        if (scope_on_ && n > 0) {
          scope_base = open_scope_(n);
          store_scope_(0, n, scope_base, first.tap.data() + 3 * lane_read_[0]);
        }
        mix_first_(first.samples.data() + lane_read_[0], n);
        if (n > 0) lane_read_[0] += static_cast<size_t>(n);

        for (uint8_t c = 1; c < chips_; c++) {
          if (sid_[c] == nullptr) continue;
          const SoftLane & lane = lanes_[c];
          const int m = lane.counts[k];
          const int kk = (m < n) ? m : n;
          if (scope_on_ && kk > 0) {
            store_scope_(c, kk, scope_base, lane.tap.data() + 3 * lane_read_[c]);
          }
          mix_add_(c, lane.samples.data() + lane_read_[c], kk);
          if (m > 0) lane_read_[c] += static_cast<size_t>(m);
        }
        k++;

        if (n > 0) emit_(n);
      }
      reclaim_();
    }
    if (ev.kind == kEvFm) {
      if (!fm_.ready()) fm_.configure(out_rate_);
      const uint8_t opl_reg = ((ev.reg & 0x1f) == 0x10) ? kFmDataReg : kFmAddressReg;
      fm_.bus_write(opl_reg, ev.value);
    }
  }

  log_.clear();
  log_cycles_ = 0;
  log_steps_ = 0;
}

void ResidFpSidBackend::render_lane_(unsigned lane)
{
  const unsigned lanes = static_cast<unsigned>(pool_.size()) + 1u;
  for (unsigned c = lane; c < chips_; c += lanes) {
    reSIDfp::residfp * sid = sid_[c];
    if (sid == nullptr) continue;
    SoftLane & out = lanes_[c];
    size_t used = 0;
    size_t k = 0;
    for (const SoftEvent & ev : log_) {
      uint32_t left = ev.cycles;
      while (left > 0) {
        const uint32_t step = (left > kMaxDelta) ? static_cast<uint32_t>(kMaxDelta) : left;
        left -= step;
        /* Room for one sample per cycle, sizes settle after the first batches */
        if (out.samples.size() < used + step) out.samples.resize(used + step);
        if (scope_on_) {
          if (out.tap.size() < 3 * (used + step)) out.tap.resize(3 * (used + step));
          sid->setScopeTap(out.tap.data() + 3 * used);
        }
        out.cursor = out.cursor_at[k];
        const int m = sid->clock(step, out.samples.data() + used);
        out.counts[k++] = m;
        if (m > 0) used += static_cast<size_t>(m);
      }
      if (ev.kind == kEvSid && (ev.reg >> 5) == c) {
        sid->write(static_cast<int>(ev.reg & 0x1f), ev.value);
      }
    }
  }
}

void ResidFpSidBackend::pool_main_(unsigned lane, uint64_t seen)
{
  for (;;) {
    {
      std::unique_lock<std::mutex> lk(pool_lock_);
      pool_go_.wait(lk, [this, seen] { return pool_quit_ || pool_gen_ != seen; });
      if (pool_quit_) return;
      seen = pool_gen_;
    }
    render_lane_(lane);
    {
      std::lock_guard<std::mutex> lk(pool_lock_);
      if (--pool_pending_ == 0) pool_done_.notify_one();
    }
  }
}

void ResidFpSidBackend::pool_stop_(void)
{
  if (pool_.empty()) return;
  {
    std::lock_guard<std::mutex> lk(pool_lock_);
    pool_quit_ = true;
  }
  pool_go_.notify_all();
  for (std::thread & t : pool_) t.join();
  pool_.clear();
  pool_quit_ = false;
}

void ResidFpSidBackend::set_workers(unsigned n)
{
  flush_();
  if (n > kMaxSoftSids - 1u) n = kMaxSoftSids - 1u;
  if (n != pool_.size()) {
    pool_stop_();
    pool_.reserve(n);
    for (unsigned i = 0; i < n; i++) {
      pool_.emplace_back(&ResidFpSidBackend::pool_main_, this, i + 1u, pool_gen_);
    }
  }
  workers_ = n;
  update_mode_();
}

void ResidFpSidBackend::update_mode_(void)
{
  threaded_ = workers_ > 0 && ready_ && render_ && chips_ >= kSoftThreadMinChips;
  /* Chips run behind the emulation while threaded, voice 3 reads go to virtual voice 3 */
  set_v3_virtual(threaded_);
}

size_t ResidFpSidBackend::available(void)
{
  flush_();
  return out_.size() / channels() - taken_;
}
#endif

void ResidFpSidBackend::set_scope(bool on)
{
  if (on == scope_on_) return;
#if US_SOFTSID_THREADS
  flush_();
#endif
  scope_on_ = on;
  scope_.clear();
  scope_fm_.clear();
  scope_taken_ = 0;
  if (on) {
    tap_.assign(kMaxDelta * 3, 0);
    /* Silent scope frame per rendered frame not yet taken, keeps take_scope() in line with take() */
    if (ready_) {
      scope_.assign(available() * scope_voices(), 0);
      scope_fm_.assign(available(), 0);
    }
    return;
  }
  for (uint8_t i = 0; i < kMaxSoftSids; i++) {
    if (sid_[i] != nullptr) sid_[i]->setScopeTap(nullptr);
  }
  std::vector<int16_t>().swap(tap_);
  std::vector<int16_t>().swap(scope_);
  std::vector<int16_t>().swap(scope_fm_);
}

size_t ResidFpSidBackend::take_scope(int16_t * out, size_t frames, unsigned voices,
                                     int16_t * fm)
{
#if US_SOFTSID_THREADS
  flush_();
#endif
  const unsigned all = scope_voices();
  if (out == nullptr || frames == 0 || all == 0 || !scope_on_) return 0;
  if (voices > all) voices = all;
  const size_t have = scope_.size() / all - scope_taken_;
  const size_t n = (frames < have) ? frames : have;
  const int16_t * src = scope_.data() + scope_taken_ * all;
  for (size_t f = 0; f < n; f++, src += all, out += voices) {
    std::copy(src, src + voices, out);
  }
  if (fm != nullptr) {
    const auto from = scope_fm_.begin() + static_cast<long>(scope_taken_);
    std::copy(from, from + static_cast<long>(n), fm);
  }
  scope_taken_ += n;
  return n;
}

void ResidFpSidBackend::write(addr_t reg, data_t value, uint16_t cycles)
{
  if (!ready_) return;

#if US_SOFTSID_THREADS
  /* Logged with its gap, chips and FM/OPL take it in flush_log_() */
  if (threaded_) {
    cycles_clocked_ += cycles;
    if (reg >= kFmOplRange) {
      fm_writes_++;
      log_event_(cycles, reg, value, kEvFm);
      return;
    }
    const uint8_t chip = static_cast<uint8_t>(reg >> 5);
    const bool known = (chip < chips_ && sid_[chip] != nullptr);
    log_event_(cycles, reg, value, known ? kEvSid : kEvGap);
    return;
  }
#endif

  /* kFmOplRange and up is $df40/$df50 with no SID claiming them
   * The gap is honoured, the write goes to the OplChip and is counted */
  if (reg >= kFmOplRange) {
    advance(cycles);
    fm_writes_++;
    /* Local offset in the kFmOplParkBase block is 0 for $df40 (index port) or 0x10 for $df50 (data port)
     * See translate() in mos6581_8580.cpp, mapped to the kFmAddressReg/kFmDataReg pair for OplChip::bus_write() */
    if (!fm_.ready()) fm_.configure(out_rate_);
    const uint8_t opl_reg = ((reg & 0x1f) == 0x10) ? kFmDataReg : kFmAddressReg;
    fm_.bus_write(opl_reg, value);
    return;
  }

  /* Gap first, then the write */
  advance(cycles);

  const uint8_t chip = static_cast<uint8_t>(reg >> 5);
  if (chip >= chips_ || sid_[chip] == nullptr) return;
  sid_[chip]->write(static_cast<int>(reg & 0x1f), value);
#if US_SOFTSID_THREADS
  note_reg_(chip, static_cast<uint8_t>(reg & 0x1f), value);
#endif
}

data_t ResidFpSidBackend::read(addr_t reg, uint16_t cycles)
{
  if (!ready_) return 0xff;
  advance(cycles);
#if US_SOFTSID_THREADS
  /* Chip state up to this cycle. Threaded mode sends voice 3 reads to virtual voice 3 instead, see set_workers() */
  flush_();
#endif

  if (reg >= kFmOplRange) return 0xff;
  const uint8_t chip = static_cast<uint8_t>(reg >> 5);
  if (chip >= chips_ || sid_[chip] == nullptr) return 0xff;
  return static_cast<data_t>(sid_[chip]->read(static_cast<int>(reg & 0x1f)));
}

void ResidFpSidBackend::wait(uint16_t cycles)
{
  advance(cycles);
}


void ResidFpSidBackend::reset(void)
{
#if US_SOFTSID_THREADS
  flush_();
  std::fill(std::begin(res_filt_), std::end(res_filt_), 0);
  std::fill(std::begin(mode_vol_), std::end(mode_vol_), 0);
#endif
  for (uint8_t i = 0; i < chips_; i++) {
    if (sid_[i] != nullptr) sid_[i]->reset();
  }
  discard();
  produced_ = 0;
  clipped_ = 0;
  fm_writes_ = 0;
  /* The OPL belongs to the tune that programmed it */
  fm_.reset();
  cycles_clocked_ = 0;
}

size_t ResidFpSidBackend::take(int16_t * out, size_t frames)
{
#if US_SOFTSID_THREADS
  flush_();
#endif
  if (out == nullptr || frames == 0) return 0;
  const unsigned ch = channels();
  /* taken_ counts frames, out_ elements (interleaved L/R when stereo) */
  const size_t have = (out_.size() / ch) - taken_;
  const size_t n = (frames < have) ? frames : have;
  if (n != 0) {
    const size_t from = taken_ * ch;
    const size_t count = n * ch;
    std::copy(out_.begin() + static_cast<long>(from),
              out_.begin() + static_cast<long>(from + count), out);
    taken_ += n;
  }
  return n;
}

void ResidFpSidBackend::discard(void)
{
#if US_SOFTSID_THREADS
  /* Chips clock what is logged, only output is dropped */
  flush_();
#endif
  out_.clear();
  taken_ = 0;
  scope_.clear();
  scope_fm_.clear();
  scope_taken_ = 0;
}

} /* namespace usbsid */

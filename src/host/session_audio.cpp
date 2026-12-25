/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_audio.cpp
 * See session_audio.h.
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

#include "session_audio.h"

#include <algorithm>
#include <chrono>
#include <thread>

#include "mos6581_8580.h"

namespace usbsid {

namespace {

/* Frames taken from synthesis per step, bounds scope buffer and lock time */
constexpr size_t kChunkFrames = 1024;
/* AudioOut ring floor, frames */
constexpr size_t kMinRingFrames = 1024;
/* Ring covers this much queued audio at least */
constexpr unsigned kScopeQueueMs = 1000;

/** @brief Percent volume to a gain, negative is 0 */
float gain(int percent)
{
  return static_cast<float>((percent < 0) ? 0 : percent) / 100.0f;
}

/**
 * @brief Replay the register file of every chip into a backend
 *
 * @param machine  source of the register file
 * @param out      backend to write to
 */
void replay_registers(Machine & machine, SidBackend & out)
{
  Mos6581_8580 & sid = machine.sid();
  const uint8_t chips = (sid.config().count == 0) ? 1 : sid.config().count;
  for (uint8_t c = 0; c < chips; c++) {
    for (data_t r = 0; r <= 0x18; r++) {
      const addr_t logical = static_cast<addr_t>(c * 0x20 + r);
      const addr_t reg = sid.physical_reg(logical);
      if (reg == kSidNotMapped) continue;
      out.write(reg, sid.output_value(logical), 4);
    }
  }
  out.flush();
}

} /* namespace */

AudioSessionSink::AudioSessionSink(const AudioSinkOptions & options)
  : options_(options)
{
  buf_.resize(65536);
  scope_buf_.resize(kChunkFrames * 3u * kMaxSoftSids);
  fm_buf_.resize(kChunkFrames);
  for (std::atomic<SidPan> & p : pans_) p.store(SidPan::Center);
  set_volume(options_.sid_volume, options_.fm_volume);
}

AudioSessionSink::~AudioSessionSink(void)
{
  audio_.close();
}

bool AudioSessionSink::attach(Machine & machine)
{
  if (!audio_.is_open()) {
    /* open() replaces queue read_scope() looks at */
    std::lock_guard<std::mutex> lk(scope_lock_);
    const unsigned ch = options_.stereo ? 2 : 1;
    const bool opened = options_.muted
      ? audio_.open_null(options_.rate, ch)
      : audio_.open(options_.rate, ch, options_.buffer_ms);
    if (!opened) return false;
  }
  machine.set_sid_backend(soft_);
  return true;
}

bool AudioSessionSink::prepare(Machine & machine, const SidFile * tune)
{
  /* Chip count and Auto model from file, programs use the count Session::begin set from the PRG/P00 options */
  const SoftSidModel model = pick_soft_sid_model(
    options_.model, (tune != nullptr) ? tune->sid_model : SidModel::Unknown);
  const uint8_t cfg_chips = machine.sid().config().count;
  const uint8_t chips = static_cast<uint8_t>(
    (tune != nullptr) ? tune->sid_count : cfg_chips);
  const uint32_t clock_hz = machine.vic().timing().clock_hz;

#if US_SOFTSID_THREADS
  /* Threads start once and stay over tunes, see ResidFpSidBackend::set_workers() */
  soft_.set_workers(options_.soft_workers);
#endif
  if (!soft_.configure(chips, static_cast<double>(clock_hz), audio_.rate(),
                       options_.quality, model, options_.stereo)) {
    return false;
  }
  {
    std::lock_guard<std::mutex> lk(ctl_lock_);
    tune_layout_ = (tune != nullptr) ? tune->pan_layout : SidPanLayout::Standard;
    tune_mode_ = (tune != nullptr) ? tune->pan_mode : SidPanMode::Direct;
    for (uint8_t c = 0; c < kMaxSids; c++) {
      tune_pan_[c] = (tune != nullptr) ? tune->sid_pan[c] : SidPan::Center;
    }
    pan_chips_.store(soft_.chips());
    publish_pans_();
    /* configure() put every chip Center */
    ctl_dirty_.store(true);
  }
  apply_controls_();
  {
    std::lock_guard<std::mutex> lk(scope_lock_);
    scope_voices_ = soft_.scope_voices();
    scope_rate_ = soft_.sample_rate();
    scope_channels_ = soft_.channels();
    size_ring_();
  }
  soft_.attach(machine);
  held_ = false;
  fm_used_.store(false);
  load_.reset();
  frame_timed_ = false;
  return true;
}

void AudioSessionSink::frame_begin(void)
{
  frame_t0_ = std::chrono::steady_clock::now();
  frame_timed_ = true;
}

bool AudioSessionSink::frame_done(const std::atomic<bool> & stopping)
{
  using Clock = std::chrono::steady_clock;
  /* Frame time runs from frame_begin(), from entry without one */
  const Clock::time_point from = frame_timed_ ? frame_t0_ : Clock::now();
  frame_timed_ = false;
  Clock::duration waited{};
  size_t produced = 0;
  apply_controls_();
  fm_used_.store(soft_.fm_used());
  const size_t ch = soft_.channels();
  const unsigned voices = soft_.scope() ? soft_.scope_voices() : 0u;
  const size_t chunk = std::min(kChunkFrames, buf_.size() / ch);
  size_t got;
  while ((got = soft_.take(buf_.data(), chunk)) != 0) {
    produced += got;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /* Every sample, a stalled device drops some further down */
    if (tap_ != nullptr) {
      tap_->audio(buf_.data(), got, static_cast<unsigned>(ch), audio_.rate());
    }
#endif
    if (voices != 0) {
      const size_t have = soft_.take_scope(scope_buf_.data(), got, voices, fm_buf_.data());
      std::fill(scope_buf_.begin() + static_cast<long>(have * voices),
                scope_buf_.begin() + static_cast<long>(got * voices),
                static_cast<int16_t>(0));
      std::fill(fm_buf_.begin() + static_cast<long>(have),
                fm_buf_.begin() + static_cast<long>(got),
                static_cast<int16_t>(0));
    }
    const size_t n = got * ch;
    size_t at = 0;
    while (at < n) {
      size_t put;
      {
        /* Queued frames only, dropped ones never reach ring */
        std::lock_guard<std::mutex> lk(scope_lock_);
        put = audio_.push(buf_.data() + at, n - at);
        const bool rec = (voices != 0);
        ring_.push(rec ? scope_buf_.data() + (at / ch) * voices : nullptr, put / ch);
        fm_ring_.push(rec ? fm_buf_.data() + at / ch : nullptr, put / ch);
        mix_ring_.push(rec ? buf_.data() + at : nullptr, put / ch);
      }
      at += put;
      if (put == 0) {
        /* A null device is never full, do not wait on it */
        if (options_.muted) break;
        /* Ring full, device is the clock */
        if (stopping) return true;
        /* Stalled device, drop the rest and pace on wall_clock() */
        if (audio_.stalled()) break;
        const Clock::time_point t = Clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        waited += Clock::now() - t;
      }
    }
  }
  const std::chrono::duration<double> busy = Clock::now() - from - waited;
  if (audio_.rate() != 0) {
    load_.add(busy.count(), static_cast<double>(produced) / audio_.rate());
  }
  return audio_.is_open();
}

void AudioSessionSink::silence(Machine & machine)
{
  (void)machine;
#if US_DEBUGGER
  /* Steps of a debugger play into a silenced output */
  if (held_) soft_.discard();
#endif
  if (held_) return;
  held_ = true;
  held_since_ = audio_.underruns();
  soft_.discard();
}

void AudioSessionSink::restore(Machine & machine)
{
  if (held_) {
    held_ = false;
    held_total_ += audio_.underruns() - held_since_;
  }
  apply_controls_();
  replay_registers(machine, soft_);
}

void AudioSessionSink::detach(Machine & machine)
{
  silence(machine);
}

ScopeWindow AudioSessionSink::read_scope(int16_t * out, size_t frames,
                                         size_t capacity, int16_t * fm,
                                         int16_t * mix) const
{
  ScopeWindow w;
  std::lock_guard<std::mutex> lk(scope_lock_);
  w.voices = scope_voices_;
  w.rate = scope_rate_;
  w.channels = scope_channels_;
  w.fm_used = fm_used_.load();
  if (out == nullptr || w.voices == 0 || !scope_want_.load()) return w;
  w.frames = std::min(std::min(frames, kScopeWindowFrames), capacity / w.voices);
  if (ring_.voices() != w.voices) {
    /* Not applied by engine thread yet */
    std::fill(out, out + w.frames * w.voices, static_cast<int16_t>(0));
    if (fm != nullptr) std::fill(fm, fm + w.frames, static_cast<int16_t>(0));
    if (mix != nullptr) std::fill(mix, mix + w.frames * w.channels, static_cast<int16_t>(0));
    return w;
  }
  /* One heard position for all traces */
  const size_t behind = audio_.queued() / audio_.channels();
  ring_.read(out, w.frames, behind);
  fm_ring_.read(fm, w.frames, behind);
  mix_ring_.read(mix, w.frames, behind);
  return w;
}

void AudioSessionSink::set_filter(const SoftSidFilter & filter)
{
  std::lock_guard<std::mutex> lk(ctl_lock_);
  filter_ = filter;
  have_filter_ = true;
  ctl_dirty_.store(true);
}

void AudioSessionSink::set_panning(bool stereo, int layout, int mode, int single)
{
  std::lock_guard<std::mutex> lk(ctl_lock_);
  have_pan_ = true;
  pan_stereo_ = stereo;
  layout_ = layout;
  mode_ = mode;
  single_ = single;
  publish_pans_();
  ctl_dirty_.store(true);
}

SidPan AudioSessionSink::pan(uint8_t chip) const
{
  if (chip < 1 || chip > pan_chips_.load()) return SidPan::Center;
  return pans_[chip - 1].load();
}

void AudioSessionSink::publish_pans_(void)
{
  const uint8_t n = pan_chips_.load();
  SidPan pans[kMaxSids];
  for (uint8_t c = 0; c < kMaxSids; c++) pans[c] = SidPan::Center;
  if (!options_.stereo) {
    /* Mono mix, all Center */
  } else if (!have_pan_) {
    for (uint8_t c = 0; c < n; c++) pans[c] = tune_pan_[c];
  } else if (pan_stereo_ && n == 1) {
    pans[0] = (single_ == 0) ? SidPan::Left
            : (single_ == 2) ? SidPan::Right : SidPan::Center;
  } else if (pan_stereo_ && n > 1) {
    const int layout = (layout_ < 0) ? static_cast<int>(tune_layout_) : layout_;
    const int mode = (mode_ < 0) ? static_cast<int>(tune_mode_) : mode_;
    compute_panning(static_cast<SidPanLayout>(layout & 3),
                    static_cast<SidPanMode>(mode & 3), n, pans);
  }
  for (uint8_t c = 0; c < kMaxSids; c++) pans_[c].store(pans[c]);
}

void AudioSessionSink::apply_controls_(void)
{
  soft_.set_sid_gain(gain(sid_volume_.load()));
  soft_.set_fm_gain(gain(fm_volume_.load()));

  const bool scope = scope_want_.load();
  if (scope != soft_.scope()) {
    soft_.set_scope(scope);
    std::lock_guard<std::mutex> lk(scope_lock_);
    size_ring_();
  }

  if (!ctl_dirty_.exchange(false)) return;
  bool have_filter;
  SoftSidFilter filter;
  SidPan pans[kMaxSids];
  {
    std::lock_guard<std::mutex> lk(ctl_lock_);
    have_filter = have_filter_;
    filter = filter_;
    for (uint8_t c = 0; c < kMaxSids; c++) pans[c] = pans_[c].load();
  }
  /* Outside lock, filter tables take time to build */
  if (have_filter) soft_.set_filter(filter);
  for (uint8_t c = 0; c < soft_.chips(); c++) {
    soft_.set_pan(static_cast<uint8_t>(c + 1), pans[c]);
  }
}

void AudioSessionSink::size_ring_(void)
{
  if (!soft_.scope() || scope_voices_ == 0) {
    ring_.release();
    fm_ring_.release();
    mix_ring_.release();
    return;
  }
  const unsigned ms = std::max(options_.buffer_ms, kScopeQueueMs);
  const size_t frames = (static_cast<size_t>(scope_rate_) * ms) / 1000u +
                        kMinRingFrames + kScopeWindowFrames;
  ring_.configure(scope_voices_, frames);
  fm_ring_.configure(1, frames);
  mix_ring_.configure(scope_channels_, frames);
}

uint64_t AudioSessionSink::underruns(void) const
{
  const uint64_t now = audio_.underruns();
  const uint64_t held = held_ ? (now - held_since_) : 0;
  return now - held_total_ - held;
}

} /* namespace usbsid */

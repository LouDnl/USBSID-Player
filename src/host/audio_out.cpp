/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * audio_out.cpp
 * The one translation unit that compiles miniaudio (see header)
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

#include "audio_out.h"

#include <chrono>
#include <cstring>
#include <thread>

/* miniaudio is vendored under lib/miniaudio (public domain or MIT-0)
 * Decoders and the other unused parts are disabled to cut build time */
#define MA_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#include "miniaudio.h"

namespace usbsid {

namespace {

/* Device callback with the miniaudio signature, runs on the audio thread
 * No allocating, locking or touching main thread data except the ring tail */
void us_audio_callback(ma_device * dev, void * output, const void * input,
                       ma_uint32 frames)
{
  (void)input;
  if (dev == nullptr || output == nullptr) return;
  AudioOut * self = static_cast<AudioOut *>(dev->pUserData);
  if (self == nullptr) return;
  /* miniaudio frames are audio frames, fill() wants raw interleaved samples */
  self->fill(static_cast<int16_t *>(output), frames * self->channels());
}

/** @brief Steady clock in microseconds, lock free */
int64_t steady_us(void)
{
  return std::chrono::duration_cast<std::chrono::microseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
}

} /* namespace */

AudioOut::~AudioOut(void)
{
  close();
}

void AudioOut::fill(int16_t * out, size_t frames)
{
  if (out == nullptr) return;
  last_fill_us_.store(steady_us(), std::memory_order_relaxed);
  const size_t got = pop(out, frames);
  if (got < frames) {
    /* Silence for the rest, counted as underrun */
    std::memset(out + got, 0, (frames - got) * sizeof(int16_t));
    underruns_.fetch_add(frames - got, std::memory_order_relaxed);
  }
}

bool AudioOut::open(unsigned rate, unsigned channels, unsigned buffer_ms)
{
  close();
  if (rate == 0) { error_ = "sample rate of zero"; return false; }
  if (channels < 1 || channels > 2) { error_ = "channels must be 1 or 2"; return false; }

  ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
  cfg.playback.format = ma_format_s16;
  cfg.playback.channels = channels;
  cfg.sampleRate = rate;
  cfg.dataCallback = &us_audio_callback;
  cfg.pUserData = this;

  ma_device * dev = new ma_device();
  if (ma_device_init(nullptr, &cfg, dev) != MA_SUCCESS) {
    delete dev;
    error_ = "no audio device could be opened";
    return false;
  }

  /* Rate the device actually gave, synthesis is configured for this */
  rate_ = dev->sampleRate;
  if (rate_ == 0) rate_ = rate;
  channels_ = channels;

  const size_t ms = (buffer_ms < 20u) ? 20u : buffer_ms;
  /* Ring holds raw interleaved samples, frames * channels_ */
  size_t frames = (static_cast<size_t>(rate_) * ms) / 1000u;
  if (frames < 1024) frames = 1024;
  ring_.assign(frames * channels_ + 1, 0);   /* One spare, full differs from empty */
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
  underruns_.store(0, std::memory_order_relaxed);
  /* Stall time counts from the start */
  last_fill_us_.store(steady_us(), std::memory_order_relaxed);

  if (ma_device_start(dev) != MA_SUCCESS) {
    ma_device_uninit(dev);
    delete dev;
    error_ = "the audio device would not start";
    return false;
  }

  device_ = dev;
  open_ = true;
  error_ = "";
  return true;
}

bool AudioOut::open_null(unsigned rate, unsigned channels)
{
  close();
  if (rate == 0) { error_ = "sample rate of zero"; return false; }
  if (channels < 1 || channels > 2) { error_ = "channels must be 1 or 2"; return false; }
  rate_ = rate;
  channels_ = channels;
  underruns_.store(0, std::memory_order_relaxed);
  last_fill_us_.store(steady_us(), std::memory_order_relaxed);
  null_ = true;
  open_ = true;
  error_ = "";
  return true;
}

void AudioOut::close(void)
{
  if (device_ != nullptr) {
    ma_device * dev = static_cast<ma_device *>(device_);
    device_ = nullptr;
    /* ma_device_uninit() can block forever on PipeWire/PulseAudio (corked stream
     * on a suspended sink), detached thread, leaked if it never finishes */
    std::thread([dev] {
      ma_device_uninit(dev);
      delete dev;
    }).detach();
  }
  open_ = false;
  null_ = false;
  ring_.clear();
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
}

size_t AudioOut::space(void) const
{
  /* A null device never fills */
  if (null_) return static_cast<size_t>(-1);
  if (ring_.empty()) return 0;
  const size_t cap = ring_.size();
  const size_t h = head_.load(std::memory_order_relaxed);
  const size_t t = tail_.load(std::memory_order_acquire);
  return (t + cap - h - 1) % cap;
}

size_t AudioOut::queued(void) const
{
  if (ring_.empty()) return 0;
  const size_t cap = ring_.size();
  const size_t h = head_.load(std::memory_order_acquire);
  const size_t t = tail_.load(std::memory_order_relaxed);
  return (h + cap - t) % cap;
}

size_t AudioOut::push(const int16_t * samples, size_t n)
{
  if (null_) return n;
  if (samples == nullptr || ring_.empty()) return 0;
  const size_t cap = ring_.size();
  size_t h = head_.load(std::memory_order_relaxed);
  const size_t t = tail_.load(std::memory_order_acquire);
  const size_t room = (t + cap - h - 1) % cap;
  const size_t take = (n < room) ? n : room;

  for (size_t i = 0; i < take; i++) {
    ring_[h] = samples[i];
    h = (h + 1) % cap;
  }
  /* Release, samples must be visible before the index */
  head_.store(h, std::memory_order_release);
  return take;
}

size_t AudioOut::pop(int16_t * out, size_t n)
{
  if (out == nullptr || ring_.empty()) return 0;
  const size_t cap = ring_.size();
  const size_t h = head_.load(std::memory_order_acquire);
  size_t t = tail_.load(std::memory_order_relaxed);
  const size_t have = (h + cap - t) % cap;
  const size_t give = (n < have) ? n : have;

  for (size_t i = 0; i < give; i++) {
    out[i] = ring_[t];
    t = (t + 1) % cap;
  }
  tail_.store(t, std::memory_order_release);
  return give;
}

bool AudioOut::stalled(void) const
{
  if (!open_) return true;
  /* Nothing calls back on a null device, it is never late */
  if (null_) return false;
  const int64_t last = last_fill_us_.load(std::memory_order_relaxed);
  return steady_us() - last >= kStallMs * 1000;
}

void AudioOut::drain(void)
{
  if (!open_) return;
  /* Play out what is queued, bounded in case the device stopped consuming */
  for (int i = 0; i < 400 && queued() > 0 && !stalled(); i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

} /* namespace usbsid */

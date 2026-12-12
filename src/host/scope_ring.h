/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * scope_ring.h
 * History of per voice scope frames, read behind newest frame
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
#ifndef _US_HOST_SCOPE_RING_H_
#define _US_HOST_SCOPE_RING_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace usbsid {

/**
 * @brief Ring of scope frames, counted in step with audio frames
 *
 * Every audio frame queued for output is pushed once, recorded or not,
 * reader finds heard frame by count of frames still queued
 * No locking, owner guards every call
 */
class ScopeRing
{
  public:
    /**
     * @brief Set values per frame and frames kept, history dropped on change
     *
     * @param voices    values per frame
     * @param capacity  frames kept
     */
    void configure(unsigned voices, size_t capacity)
    {
      if (voices == voices_ && capacity == capacity_) return;
      voices_ = voices;
      capacity_ = capacity;
      data_.assign(static_cast<size_t>(voices) * capacity, 0);
      first_ = end_;
    }

    /** @brief Free storage and drop history, count carries on */
    void release(void)
    {
      std::vector<int16_t>().swap(data_);
      voices_ = 0;
      capacity_ = 0;
      first_ = end_;
    }

    /** @brief Values per frame, 0 when not configured */
    unsigned voices(void) const { return voices_; }

    /**
     * @brief Append frames
     *
     * @param src     frames * voices() values, nullptr for unrecorded frames (history dropped)
     * @param frames  frame count
     */
    void push(const int16_t * src, size_t frames)
    {
      if (src == nullptr || capacity_ == 0 || voices_ == 0) {
        end_ += frames;
        first_ = end_;
        return;
      }
      if (frames > capacity_) {
        const size_t skip = frames - capacity_;
        src += skip * voices_;
        end_ += skip;
        frames = capacity_;
      }
      while (frames > 0) {
        const size_t at = static_cast<size_t>(end_ % capacity_);
        const size_t run = std::min(frames, capacity_ - at);
        std::copy(src, src + run * voices_, data_.data() + at * voices_);
        src += run * voices_;
        end_ += run;
        frames -= run;
      }
    }

    /**
     * @brief Copy window of frames, oldest first, frames without history are 0
     *
     * @param out     room for frames * voices() values
     * @param frames  window length
     * @param behind  frames between window end and newest frame pushed
     */
    void read(int16_t * out, size_t frames, size_t behind) const
    {
      if (out == nullptr || voices_ == 0) return;
      std::fill(out, out + frames * voices_, static_cast<int16_t>(0));
      if (capacity_ == 0 || end_ <= behind) return;
      const uint64_t stop = end_ - behind;
      uint64_t from = (stop > frames) ? stop - frames : 0;
      /* Missing frames lead window */
      int16_t * dst = out + static_cast<size_t>(frames - (stop - from)) * voices_;
      const uint64_t oldest =
        std::max(first_, (end_ > capacity_) ? end_ - capacity_ : 0);
      if (from < oldest) {
        if (oldest >= stop) return;
        dst += static_cast<size_t>(oldest - from) * voices_;
        from = oldest;
      }
      while (from < stop) {
        const size_t at = static_cast<size_t>(from % capacity_);
        const size_t run = std::min(static_cast<size_t>(stop - from), capacity_ - at);
        const int16_t * src = data_.data() + at * voices_;
        std::copy(src, src + run * voices_, dst);
        dst += run * voices_;
        from += run;
      }
    }

  private:
    std::vector<int16_t> data_;
    unsigned voices_ = 0;
    size_t capacity_ = 0;
    uint64_t end_ = 0;    /* frames pushed */
    uint64_t first_ = 0;  /* oldest frame with history */
};

} /* namespace usbsid */

#endif /* _US_HOST_SCOPE_RING_H_ */

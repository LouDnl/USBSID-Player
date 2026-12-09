/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * midi_rx_queue.h
 * Host MIDI input bytes on their way to MC68B50 receive register:
 * filled by MIDI driver thread, drained by emulation thread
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
#ifndef _US_CART_MIDI_RX_QUEUE_H_
#define _US_CART_MIDI_RX_QUEUE_H_

#include <stddef.h>
#include <stdint.h>
#include <mutex>

namespace usbsid {

/**
 * @brief Fixed size byte ring with lock, host builds only
 *
 * Byte arriving on full ring is dropped and counted: MIDI input runs
 * ahead of C64 program reading $de07 (paused player, slow poll loop)
 */
class MidiRxQueue
{
  public:
    static constexpr size_t kSize = 4096;

    /** @brief Queue bytes, return count dropped on full ring */
    size_t push(const uint8_t * bytes, size_t count)
    {
      std::lock_guard<std::mutex> lock(mutex_);
      size_t lost = 0;
      for (size_t i = 0; i < count; i++) {
        if (used_ == kSize) { ++lost; continue; }
        ring_[(head_ + used_) % kSize] = bytes[i];
        ++used_;
      }
      received_ += count;
      dropped_ += lost;
      return lost;
    }

    /** @brief Take oldest byte, false if empty */
    bool pop(uint8_t & byte)
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (used_ == 0) return false;
      byte = ring_[head_];
      head_ = (head_ + 1) % kSize;
      --used_;
      return true;
    }

    size_t size(void)
    {
      std::lock_guard<std::mutex> lock(mutex_);
      return used_;
    }

    /** @brief Bytes handed to push() since start, dropped ones included */
    uint64_t received(void)
    {
      std::lock_guard<std::mutex> lock(mutex_);
      return received_;
    }

    /** @brief Bytes lost on full ring since start */
    uint64_t dropped(void)
    {
      std::lock_guard<std::mutex> lock(mutex_);
      return dropped_;
    }

  private:
    std::mutex mutex_;
    uint8_t ring_[kSize] = {};
    size_t head_ = 0;
    size_t used_ = 0;
    uint64_t received_ = 0;
    uint64_t dropped_ = 0;
};

} /* namespace usbsid */

#endif /* _US_CART_MIDI_RX_QUEUE_H_ */

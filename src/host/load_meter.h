/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * load_meter.h
 * Engine load: work time over audio time, smoothed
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
#ifndef _US_HOST_LOAD_METER_H_
#define _US_HOST_LOAD_METER_H_

#include <atomic>
#include <cmath>

namespace usbsid {

/**
 * @brief Percentage of work time over audio time produced
 *
 * Both sums decay over audio time, window is about one second
 * One writer thread, percent() is safe from any thread
 */
class LoadMeter
{
  public:
    /** @brief Forget history */
    void reset(void)
    {
      busy_ = 0.0;
      audio_ = 0.0;
      percent_.store(0.0f);
    }

    /**
     * @brief Count one stretch of work
     *
     * Work without audio is carried over to following stretch with audio
     *
     * @param busy_s   seconds spent working, waits excluded
     * @param audio_s  seconds of audio produced
     */
    void add(double busy_s, double audio_s)
    {
      const double keep = std::exp(-audio_s / kWindowS);
      busy_ = busy_ * keep + busy_s;
      audio_ = audio_ * keep + audio_s;
      if (audio_ > 0.0) percent_.store(static_cast<float>(100.0 * busy_ / audio_));
    }

    /** @brief Load in percent, above 100 is slower than real time */
    float percent(void) const { return percent_.load(); }

    static constexpr double kWindowS = 1.0;

  private:
    double busy_ = 0.0;
    double audio_ = 0.0;
    std::atomic<float> percent_{ 0.0f };
};

} /* namespace usbsid */

#endif /* _US_HOST_LOAD_METER_H_ */

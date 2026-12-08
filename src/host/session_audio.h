/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_audio.h
 * Session output to the default audio device, reSIDfp through AudioOut
 * Device ring is the clock, wall clock while it stalls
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
#ifndef _US_HOST_SESSION_AUDIO_H_
#define _US_HOST_SESSION_AUDIO_H_

#include <vector>

#include "audio_out.h"
#include "session.h"
#include "sid_residfp.h"

namespace usbsid {

/** @brief Chip model wanted by user, Auto follows tune header */
enum class SoftSidModelChoice : uint8_t { Auto, Mos6581, Csg8580 };

/**
 * @brief Chip model to synthesise, for all chips
 *
 * @param choice  forced model, or Auto: 8580 only for 8580 header, else 6581
 * @param header  model of tune header, Unknown for programs
 */
inline SoftSidModel pick_soft_sid_model(SoftSidModelChoice choice, SidModel header)
{
  if (choice == SoftSidModelChoice::Mos6581) return SoftSidModel::Mos6581;
  if (choice == SoftSidModelChoice::Csg8580) return SoftSidModel::Csg8580;
  return (header == SidModel::Mos8580) ? SoftSidModel::Csg8580 : SoftSidModel::Mos6581;
}

/** @brief Software synthesis settings for AudioSessionSink */
struct AudioSinkOptions {
  unsigned rate = 48000;                 /* asked of the device, it may differ */
  bool stereo = false;                   /* pan multi-SID tunes per the v5 hint */
  SoftSidQuality quality = SoftSidQuality::Good;
  SoftSidModelChoice model = SoftSidModelChoice::Auto;
  int sid_volume = 100;                  /* percent, 0-300 */
  int fm_volume = 100;                   /* percent, 0-300 */
  unsigned buffer_ms = 120;              /* ring between emulation and device */
};

/** @brief reSIDfp into the default audio device */
class AudioSessionSink final : public SessionSink
{
  public:
    explicit AudioSessionSink(const AudioSinkOptions & options = AudioSinkOptions{});
    ~AudioSessionSink(void) override;

    const char * name(void) const override { return "audio"; }
    SidBackend & backend(void) override { return soft_; }
    bool attach(Machine & machine) override;
    bool prepare(Machine & machine, const SidFile * tune) override;
    bool frame_done(const std::atomic<bool> & stopping) override;
    /** @brief Wall clock pacing only while the device is stalled */
    bool wall_clock(void) const override { return audio_.stalled(); }
    void silence(Machine & machine) override;
    void restore(Machine & machine) override;
    void detach(Machine & machine) override;
    uint64_t underruns(void) const override;
    uint64_t clipped(void) const override { return soft_.clipped(); }

    /** @brief Device error text after a failed attach() */
    const char * error(void) const { return audio_.error(); }

  private:
    AudioSinkOptions options_;
    ResidFpSidBackend soft_;
    AudioOut audio_;
    std::vector<int16_t> buf_;
    bool held_ = false;            /* silenced, nothing pushed */
    uint64_t held_since_ = 0;      /* underruns when the hold started */
    uint64_t held_total_ = 0;      /* underruns counted while held */
};

} /* namespace usbsid */

#endif /* _US_HOST_SESSION_AUDIO_H_ */

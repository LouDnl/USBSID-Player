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

#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

#include "audio_out.h"
#include "load_meter.h"
#include "scope_ring.h"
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
  bool muted = false;                    /* no device, synthesis for the scope only */
  unsigned soft_workers = 0;             /* reSIDfp worker threads, 0 = engine thread only (US_SOFTSID_THREADS builds) */
};

/** @brief Longest window AudioSessionSink::read_scope() returns, in frames */
inline constexpr size_t kScopeWindowFrames = 8192;

/** @brief Result of AudioSessionSink::read_scope() */
struct ScopeWindow {
  size_t frames = 0;    /* written, 0 when scope is off, unprepared or out too small */
  unsigned voices = 0;  /* values per frame, 3 per chip, 0 before prepare() */
  unsigned rate = 0;    /* frames per second, 0 before prepare() */
  unsigned channels = 0;  /* mix values per frame, 1 mono or 2 L/R, 0 before prepare() */
  bool fm_used = false;   /* tune has written to FM/OPL */
};

/**
 * @brief reSIDfp into default audio device, or into a null device when muted
 *
 * Scope, volume, filter and panning calls are safe from any thread while sink lives
 * Settings reach synthesis in prepare(), restore() and frame_done(),
 * none of which run while session is paused, seeking or ended
 */
class AudioSessionSink final : public SessionSink
{
  public:
    explicit AudioSessionSink(const AudioSinkOptions & options = AudioSinkOptions{});
    ~AudioSessionSink(void) override;

    const char * name(void) const override { return "audio"; }
    SidBackend & backend(void) override { return soft_; }
    bool attach(Machine & machine) override;
    bool prepare(Machine & machine, const SidFile * tune) override;
    void frame_begin(void) override;
    bool frame_done(const std::atomic<bool> & stopping) override;
    /** @brief Wall clock pacing only while the device is stalled */
    bool wall_clock(void) const override { return audio_.stalled(); }
    void silence(Machine & machine) override;
    void restore(Machine & machine) override;
    void detach(Machine & machine) override;
    uint64_t underruns(void) const override;
    uint64_t clipped(void) const override { return soft_.clipped(); }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    void set_audio_tap(SessionTap * tap) override { tap_ = tap; }
#endif

    /** @brief Device error text after a failed attach() */
    const char * error(void) const { return audio_.error(); }

    /**
     * @brief Record voice, FM and mix output for read_scope(), or stop, any thread
     *
     * @param on  true to record
     */
    void set_scope(bool on) { scope_want_.store(on); }

    /** @brief Was scope recording asked for, any thread */
    bool scope(void) const { return scope_want_.load(); }

    /**
     * @brief Copy latest scope frames ending at heard position, any thread
     *
     * Consumes nothing. Heard position is frames queued for output less frames
     * still in queue, device latency not counted
     * out gets frames * voices values, oldest first, chip 1 voices 1-3, chip 2
     * voices 1-3 and on. Frames without history are 0
     * fm and mix cover same frames as out. fm is FM/OPL alone at mix level,
     * mix is final output as queued for device, L, R pairs when stereo
     * Full scale of fm and mix is output full scale
     *
     * @param out       room for capacity values
     * @param frames    window length, clamped to kScopeWindowFrames and capacity / voices
     * @param capacity  values out holds
     * @param fm        room for frames values, or nullptr
     * @param mix       room for frames * channels values, frames * 2 always fits, or nullptr
     */
    ScopeWindow read_scope(int16_t * out, size_t frames, size_t capacity,
                           int16_t * fm = nullptr, int16_t * mix = nullptr) const;

    /** @brief Has tune written to FM/OPL, as of last frame_done(), any thread */
    bool fm_used(void) const { return fm_used_.load(); }

    /**
     * @brief Engine load in percent, any thread
     *
     * Emulation and synthesis time over audio time produced, waits on full ring
     * excluded, smoothed over about one second. Above 100 is too slow
     * 0 before first frame, keeps last value while paused or seeking
     */
    float load(void) const { return load_.percent(); }

    /**
     * @brief Set SID and FM volume, heard after the queued audio, kept over tunes, any thread
     *
     * @param sid_percent  0-300
     * @param fm_percent   0-300
     */
    void set_volume(int sid_percent, int fm_percent)
    {
      sid_volume_.store(sid_percent);
      fm_volume_.store(fm_percent);
    }

    /**
     * @brief Set filter of every chip, kept over tunes, any thread
     *
     * A 6581 curve or range change rebuilds reSIDfp tables on engine thread
     *
     * @param filter  new settings
     */
    void set_filter(const SoftSidFilter & filter);

    /**
     * @brief Place chips in stereo mix, kept over tunes, any thread
     *
     * Needs AudioSinkOptions::stereo. Until first call, tune hint applies
     *
     * @param stereo  false puts every chip Center, true pans
     * @param layout  v5 panning layout 0-3 for several chips, -1 for tune hint
     * @param mode    v5 panning mode 0-3 for several chips, -1 for tune hint
     * @param single  one chip tunes: 0 left, 1 center, 2 right
     */
    void set_panning(bool stereo, int layout, int mode, int single);

    /** @brief Stereo position of chip from 1, Center if no such chip, any thread */
    SidPan pan(uint8_t chip) const;

  private:
    /** @brief Work out chip positions, ctl_lock_ held */
    void publish_pans_(void);
    /** @brief Hand settings to synthesis, engine thread */
    void apply_controls_(void);
    /** @brief Size or free scope rings to match synthesis, scope_lock_ held */
    void size_ring_(void);

    AudioSinkOptions options_;
    ResidFpSidBackend soft_;
    AudioOut audio_;
    std::vector<int16_t> buf_;
    bool held_ = false;            /* silenced, nothing pushed */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    SessionTap * tap_ = nullptr;   /* engine thread only */
#endif
    uint64_t held_since_ = 0;      /* underruns when the hold started */
    uint64_t held_total_ = 0;      /* underruns counted while held */

    /* Scope. scope_lock_ guards rings, scope_voices_, scope_rate_,
     * scope_channels_ and keeps rings in step with audio queue */
    std::atomic<bool> scope_want_{ false };
    mutable std::mutex scope_lock_;
    ScopeRing ring_;              /* voices */
    ScopeRing fm_ring_;           /* FM/OPL alone */
    ScopeRing mix_ring_;          /* final output */
    unsigned scope_voices_ = 0;
    unsigned scope_rate_ = 0;
    unsigned scope_channels_ = 0;
    std::vector<int16_t> scope_buf_;  /* engine thread only */
    std::vector<int16_t> fm_buf_;     /* engine thread only */
    std::atomic<bool> fm_used_{ false };

    /* Engine load, engine thread only apart from load_.percent() */
    LoadMeter load_;
    std::chrono::steady_clock::time_point frame_t0_;
    bool frame_timed_ = false;

    /* Volume in percent, read by synthesis */
    std::atomic<int> sid_volume_{ 100 };
    std::atomic<int> fm_volume_{ 100 };

    /* Filter and panning. ctl_lock_ guards everything down to single_ */
    std::mutex ctl_lock_;
    std::atomic<bool> ctl_dirty_{ false };
    bool have_filter_ = false;
    SoftSidFilter filter_;
    SidPanLayout tune_layout_ = SidPanLayout::Standard;
    SidPanMode tune_mode_ = SidPanMode::Direct;
    SidPan tune_pan_[kMaxSids] = {};
    bool have_pan_ = false;
    bool pan_stereo_ = false;
    int layout_ = -1;
    int mode_ = -1;
    int single_ = 1;
    /* Positions in effect, written under ctl_lock_, read from any thread */
    std::atomic<uint8_t> pan_chips_{ 0 };
    std::atomic<SidPan> pans_[kMaxSids] = {};
};

} /* namespace usbsid */

#endif /* _US_HOST_SESSION_AUDIO_H_ */

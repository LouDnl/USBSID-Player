/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_tee.h
 * Scope tee: any session output plus a muted reSIDfp that feeds the scope
 * or a tap. Real output is paced and written as before, the shadow only renders
 * while the scope is on or a tap is set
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
#ifndef _US_HOST_SESSION_TEE_H_
#define _US_HOST_SESSION_TEE_H_

#include <atomic>
#include <cstdint>
#include <memory>

#include "session.h"
#include "session_audio.h"

namespace usbsid {

/**
 * @brief Backend that hands every call to a real backend and, while on, to a shadow
 *
 * Reads and read notes reach the real backend only. Backend type follows the real one
 * Engine thread only, apart from the const getters
 */
class ScopeFanOut final : public SidBackend
{
  public:
    /**
     * @param real    receives everything
     * @param shadow  receives writes, waits, flushes and resets while on
     */
    ScopeFanOut(SidBackend & real, SidBackend & shadow);

    /** @brief Machine for access cost, FM address and cycle count, nullptr to unbind */
    void bind(Machine * machine) { machine_ = machine; }

    /** @brief Take over the backend type of the real backend */
    void follow_type(void) { set_backend_type(real_.get_backend_type()); }

    /** @brief Start or stop feeding the shadow */
    void set_shadow(bool on) { shadow_on_ = on; }
    bool shadow_on(void) const { return shadow_on_; }

    /** @brief Count machine time from this point, shadow clock from zero */
    void anchor(void);

    /**
     * @brief Clock the shadow up to machine time, end of frame
     *
     * Covers idle time a board path never sends. A gap beyond kMaxCatchUp
     * (program boot, cycle reset) moves the anchor instead
     */
    void catch_up(void);

    /** @brief Writes handed to the shadow since construction */
    uint64_t shadow_writes(void) const { return shadow_writes_; }

    /** @brief Cycles handed to the shadow since anchor() */
    uint64_t shadow_cycles(void) const { return clock_; }

    /** @brief Largest idle gap catch_up() feeds, in cycles */
    static constexpr int64_t kMaxCatchUp = 100000;

    void write(addr_t reg, data_t value, uint16_t cycles) override;
    data_t read(addr_t reg, uint16_t cycles) override;
    void note_read(addr_t reg, data_t value, uint16_t cycles) override;
    void wait(uint16_t cycles) override;
    void flush(void) override;
    void reset(void) override;

  private:
    /** @brief Give the shadow cycles of time with no write */
    void shadow_wait_(uint32_t cycles);

    /** @brief Part of a delta that catch_up() has not given to shadow yet */
    uint32_t pending_(uint32_t cycles);

    /** @brief Real backend took all pending time: catch shadow up first */
    void real_took_time_(void);

    SidBackend & real_;
    SidBackend & shadow_;
    Machine * machine_ = nullptr;
    bool shadow_on_ = false;
    uint64_t clock_ = 0;           /* cycles given to shadow since anchor() */
    cycle_t anchor_ = 0;           /* machine cycle at anchor() */
    uint64_t ahead_ = 0;           /* cycles of catch_up() that real deltas still hold */
    bool fresh_ = true;            /* first delta after anchor() reaches back before it */
    uint64_t shadow_writes_ = 0;
};

/**
 * @brief Any session output plus a muted reSIDfp for the scope
 *
 * The real output keeps pacing, writes and answers reads as without the tee
 * The shadow is an AudioSessionSink on a null device. While the scope is off it
 * gets no writes and renders nothing. set_scope(true) is picked up by the engine
 * thread at the next frame_begin() or restore(): the shadow then replays the
 * register file and runs along from mid song
 *
 * Thread rules as AudioSessionSink: set_scope(), scope(), read_scope(),
 * fm_used() and load() from any thread, the rest from the engine thread
 *
 * Limits: FM/OPL state is not replayed on a mid song start, a chip written
 * before the start stays silent until the tune writes it again. Register
 * shifts of -f and -fa reach the shadow as the board sees them
 */
class ScopeTeeSink final : public SessionSink
{
  public:
    /** @brief Shadow settings for a scope: muted, Fast resampler, mono */
    static AudioSinkOptions default_shadow_options(void);

    /**
     * @param real            output that plays, owned
     * @param shadow_options  settings of the shadow, muted is forced on
     */
    explicit ScopeTeeSink(std::unique_ptr<SessionSink> real,
                          const AudioSinkOptions & shadow_options = default_shadow_options());
    ~ScopeTeeSink(void) override;

    /**
     * @brief Give a tap the samples of the shadow, on by default
     *
     * Off: a tap neither starts the shadow nor gets samples. Call before playback
     *
     * @param on  false for a tee that serves a scope only
     */
    void set_tap_audio(bool on) { tap_audio_ = on; }

    /** @brief The wrapped output */
    SessionSink & real(void) { return *real_; }

    const char * name(void) const override { return real_->name(); }
    SidBackend & backend(void) override { return fan_; }
    bool attach(Machine & machine) override;
    bool prepare(Machine & machine, const SidFile * tune) override;
    void frame_begin(void) override;
    bool frame_done(const std::atomic<bool> & stopping) override;
    bool wall_clock(void) const override { return real_->wall_clock(); }
    bool lags_audio(void) const override { return real_->lags_audio(); }
    void silence(Machine & machine) override;
    void restore(Machine & machine) override;
    void detach(Machine & machine) override;
    uint64_t underruns(void) const override { return real_->underruns(); }
    uint64_t clipped(void) const override { return real_->clipped(); }
    bool takes_disk(void) const override { return real_->takes_disk(); }
    void set_file(const data_t * bytes, size_t len, bool is_sid) override
    {
      real_->set_file(bytes, len, is_sid);
    }
    void song_started(uint16_t song, uint32_t length_ms, bool more) override
    {
      real_->song_started(song, length_ms, more);
    }
    void stopped(void) override { real_->stopped(); }
    void paused(bool paused) override { real_->paused(paused); }
    void mute(uint8_t chip, uint8_t voice, bool muted) override
    {
      real_->mute(chip, voice, muted);
    }
    bool can_seek(void) const override { return real_->can_seek(); }
    SidBackend * seek_backend(void) override { return real_->seek_backend(); }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /** @brief Samples of the shadow, which runs while a tap is set */
    void set_audio_tap(SessionTap * tap) override
    {
      if (!tap_audio_) return;
      tapped_ = (tap != nullptr);
      shadow_.set_audio_tap(tap);
    }
#endif

    /** @brief Record voice, FM and mix output for read_scope(), or stop, any thread */
    void set_scope(bool on) { want_.store(on); }

    /** @brief Was the scope asked for, any thread */
    bool scope(void) const { return want_.load(); }

    /**
     * @brief Copy latest scope frames, any thread, see AudioSessionSink::read_scope()
     *
     * frames is 0 while the scope is off or the shadow has not started yet
     * The newest frame is the latest emulated one, the output may play later (network queue)
     */
    ScopeWindow read_scope(int16_t * out, size_t frames, size_t capacity,
                           int16_t * fm = nullptr, int16_t * mix = nullptr) const;

    /** @brief Has the tune written to FM/OPL, false while the scope is off, any thread */
    bool fm_used(void) const { return want_.load() && shadow_.fm_used(); }

    /** @brief Load of the shadow synthesis in percent, 0 while the scope is off, any thread */
    float load(void) const { return want_.load() ? shadow_.load() : 0.0f; }

    /** @brief Is the shadow receiving writes, engine thread */
    bool shadow_active(void) const { return active_; }

    /** @brief The fan-out, for counters */
    const ScopeFanOut & fan_out(void) const { return fan_; }

  private:
    /** @brief Start or stop the shadow to match set_scope(), engine thread */
    void sync_(void);
    void activate_(void);
    void deactivate_(void);
    /** @brief Stop feeding the shadow and drop what it rendered */
    void hold_(void);

    std::unique_ptr<SessionSink> real_;
    AudioSessionSink shadow_;
    ScopeFanOut fan_;
    Machine * machine_ = nullptr;
    std::atomic<bool> want_{ false };
    std::atomic<bool> never_{ false };   /* for the shadow frame_done() */
    bool shadow_ok_ = false;    /* shadow configured for this tune */
    bool active_ = false;       /* engine thread only */
    bool held_ = true;          /* silenced, paused or no song, engine thread only */
    bool tapped_ = false;       /* a tap takes shadow samples, engine thread only */
    bool tap_audio_ = true;     /* set_tap_audio() */
};

} /* namespace usbsid */

#endif /* _US_HOST_SESSION_TEE_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_onboard.h
 * Session output to the onboard player of a USBSID-Pico
 * Board plays own copy of file, session emulates along (for scope traces)
 * and follows board play time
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
#ifndef _US_HOST_SESSION_ONBOARD_H_
#define _US_HOST_SESSION_ONBOARD_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "session.h"

namespace usbsid {

/** @brief Largest file board takes, upload size field is 16 bit */
constexpr size_t kOnboardMaxFileBytes = 65535;

/** @brief Chips onboard player mutes, counted from 1 */
constexpr uint8_t kOnboardChips = 4;

/** @brief Player commands without argument */
enum class OnboardCommand : uint8_t {
  Start,
  Stop,   /* ignored by paused board */
  Pause,  /* toggle */
  Prev,
};

/**
 * @brief Command channel of one board with onboard player
 *
 * Used by one thread at once. Replies have to time out
 */
class OnboardDevice
{
  public:
    virtual ~OnboardDevice(void) = default;

    /** @brief Open first board without touching its SID state */
    virtual bool open(void) = 0;
    virtual void close(void) = 0;

    /** @brief True when board is unplugged or stopped taking writes */
    virtual bool lost(void) = 0;

    /** @brief 1 with onboard player, 0 without, -1 when features cannot be read */
    virtual int has_player(void) = 0;

    /** @brief SIDs in board config, -1 when unreadable */
    virtual int sid_count(void) = 0;

    virtual bool upload(const data_t * bytes, size_t len, bool is_sid) = 0;
    virtual bool set_playtime(uint32_t ms) = 0;

    /** @brief Load uploaded file, see onboard_load_plan() for arg */
    virtual bool load(uint8_t arg) = 0;

    virtual bool command(OnboardCommand cmd) = 0;

    /** @brief Mute state of chip 1-4, voice 0 for the chip, chip 0 and voice 0 for all */
    virtual bool mute(uint8_t chip, uint8_t voice, bool muted) = 0;

    virtual bool ffwd(bool on) = 0;

    /** @brief Play time of current song in ms, -1 on failure */
    virtual long play_time(void) = 0;
};

/** @brief Board reached through USBSID driver (session_onboard_usb.cpp) */
std::unique_ptr<OnboardDevice> make_onboard_usb_device(void);

/** @brief Intervals of onboard sink in ms */
struct OnboardTiming {
  uint32_t poll_ms = 250;         /* play time poll */
  uint32_t settle_ms = 100;       /* after STOP */
  uint32_t start_ms = 8000;       /* load to first play time of SID tune */
  uint32_t start_boot_ms = 15000; /* same for programs, they boot first */
};

/** @brief Result of probe() */
enum class OnboardSupport : uint8_t {
  NoBoard,   /* none found or it cannot be opened */
  NoPlayer,  /* firmware without onboard player */
  Ready,
};

/**
 * @brief First USBSID-Pico plays file on its own
 *
 * Worker thread owns board. Session calls hand it wanted state, frame_done()
 * holds engine until board play time reaches emulated song time. Seeking is
 * not available
 */
class OnboardSessionSink final : public SessionSink
{
  public:
    /**
     * @param device  board, see make_onboard_usb_device()
     * @param timing  intervals, shorter ones are for tests
     */
    explicit OnboardSessionSink(std::unique_ptr<OnboardDevice> device,
                                const OnboardTiming & timing = OnboardTiming());
    ~OnboardSessionSink(void) override;

    OnboardSessionSink(const OnboardSessionSink &) = delete;
    OnboardSessionSink & operator=(const OnboardSessionSink &) = delete;

    /**
     * @brief Open board and check its firmware, blocks, any thread
     *
     * Board stays open until detach()
     */
    OnboardSupport probe(void);

    /** @brief Short text of last failure, empty without one, any thread */
    std::string error(void) const;

    const char * name(void) const override { return "onboard"; }
    SidBackend & backend(void) override { return backend_; }
    bool attach(Machine & machine) override;
    bool prepare(Machine & machine, const SidFile * tune) override;
    bool frame_done(const std::atomic<bool> & stopping) override;
    bool wall_clock(void) const override { return false; }
    void detach(Machine & machine) override;
    void set_file(const data_t * bytes, size_t len, bool is_sid) override;
    void song_started(uint16_t song, uint32_t length_ms, bool more) override;
    void stopped(void) override;
    void paused(bool paused) override;
    void mute(uint8_t chip, uint8_t voice, bool muted) override;
    bool can_seek(void) const override { return false; }
    bool takes_disk(void) const override { return false; }

  private:
    using Clock = std::chrono::steady_clock;

    /** @brief What session asks for */
    struct Wanted {
      bool playing = false;
      bool paused = false;
      uint32_t generation = 0;  /* advances on every song start and stop */
      uint16_t song = 0;        /* 0: default */
      uint32_t length_ms = 0;
      bool more = false;        /* session advances at length_ms */
      uint8_t chip_mute = 0;                     /* bit 0 = chip 1 */
      uint8_t voice_mute[kOnboardChips] = { 0 }; /* bits 0-2 = voices 1-3 */
    };

    /* Any thread */
    void signal_(void);
    void request_close_(void);

    /* Worker thread */
    void work_(void);
    void reconcile_(void);
    void open_board_(void);
    void close_board_(void);
    void start_song_(void);
    void halt_(void);
    void await_start_(void);
    void poll_(void);
    void toggle_pause_(void);
    void sync_mutes_(const Wanted & want);
    void fail_(const char * message, bool silence = true);
    void sleep_(uint32_t ms) const;

    /** @brief Board play time estimate, lock_ held */
    double board_ms_(Clock::time_point now) const;

    std::unique_ptr<OnboardDevice> device_;
    const OnboardTiming timing_;
    NullSidBackend backend_;

    mutable std::mutex lock_;
    std::condition_variable work_cv_;   /* wakes worker */
    std::condition_variable state_cv_;  /* wakes callers and frame_done() */

    /* Guarded by lock_ */
    Wanted want_;
    std::vector<data_t> file_;
    bool file_is_sid_ = true;
    uint32_t file_generation_ = 0;
    uint16_t default_song_ = 1;
    bool boots_ = false;            /* program or BASIC tune */
    double frame_ms_ = 0.0;
    uint64_t frames_ = 0;           /* frame_done() calls of current song */
    uint32_t signals_ = 0;
    uint32_t open_requests_ = 0, open_done_ = 0;
    uint32_t close_requests_ = 0, close_done_ = 0;
    bool quit_ = false;
    OnboardSupport support_ = OnboardSupport::NoBoard;
    bool ready_ = false;
    bool failed_ = false;
    int board_sids_ = -1;           /* read at open, programs emulate this many */
    std::string error_;
    uint32_t clock_generation_ = 0; /* song of published play time */
    double clock_ms_ = 0.0;
    Clock::time_point clock_at_;
    bool clock_free_ = false;       /* board reached its max, wall clock runs on */
    bool clock_missed_ = false;     /* last poll failed, wall clock runs until a reading */

    /* Worker thread only */
    bool open_ = false;
    bool used_ = false;             /* board got player commands since open */
    bool running_ = false;          /* load is out without STOP */
    bool confirmed_ = false;        /* its play time moved */
    bool board_paused_ = false;
    uint32_t done_generation_ = 0;
    uint32_t sent_file_ = 0;
    uint32_t load_generation_ = 0;
    uint32_t baseline_ms_ = 0;      /* play time before load */
    uint32_t last_ms_ = 0;
    uint32_t max_ms_ = 0;
    uint32_t start_limit_ms_ = 0;
    int failed_polls_ = 0;
    uint8_t sent_chip_mute_ = 0;
    uint8_t sent_voice_mute_[kOnboardChips] = { 0 };
    Clock::time_point load_at_;
    Clock::time_point poll_at_;

    std::thread worker_;            /* last, starts after all state */
};

} /* namespace usbsid */

#endif /* _US_HOST_SESSION_ONBOARD_H_ */

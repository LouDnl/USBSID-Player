/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * sidemu_update.h
 * SIDEmu firmware update runner: six C64 PRGs run in the emulator against a real board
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
#ifndef _US_HOST_SIDEMU_UPDATE_H_
#define _US_HOST_SIDEMU_UPDATE_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "machine.h"
#include "player.h"
#include "types.h"

namespace usbsid {

/** @brief Outcome of SIDEmu update run */
struct SidemuResult {
  bool ok = false;          /* all parts ended with expected border */
  int part = 0;             /* 0 based part running at end of run, last part on success */
  uint8_t border = 0;       /* border color nybble at part end, 0xff if unfinished */
  std::string reason;       /* empty on success */
};

/**
 * @brief Run six SIDEmu firmware update PRGs through emulated C64
 *
 * Send register traffic to SID backend of machine. Require real reads
 * (SidConfig::real_reads) and, on real board, UsbSidBackend::open_sync() or
 * set_pause_reads(). Take pace from backend, or from set_realtime()
 *
 * Run core 1 parts 1 to 3, then core 2 parts 1 to 3. Boot machine before first
 * part, chain every part into running machine without reset
 * Expect yellow border after parts 1 and 2 of each core, green after part 3
 */
class SidemuUpdate
{
  public:
    using Print = std::function<void(const std::string &)>;

    static constexpr int kParts = 6;
    /** @brief Default per part limit in emulated frames (60 s at 60 Hz) */
    static constexpr uint32_t kDefaultTimeoutFrames = 3600;
    /** @brief Default per part wall clock limit in milliseconds */
    static constexpr uint32_t kDefaultWallMs = 300000;

    /**
     * @brief Set up runner with default file list
     *
     * @param machine  machine with SID backend and real_reads set up
     * @param player   player on that machine
     * @param dir      directory holding six PRG files
     * @param print    sink for progress lines and screen grabs, may be empty
     * @param ansi     true for 24-bit color screen grabs
     */
    SidemuUpdate(Machine & machine, Player & player, const std::string & dir,
                 Print print, bool ansi = true);

    /**
     * @brief Replace default file list with custom PRG files
     *
     * Call before prepare(), set_part() and run(). Skip core and flags check
     * Expect border from flags byte at $0bd9 (bit 1: green, else yellow) when
     * file reaches $0bdd, else green for last file and yellow for others
     *
     * @param names  one or more BASIC start PRGs, absolute or relative to
     *               directory, run in given order
     */
    void set_files(std::vector<std::string> names);
    /** @brief Return number of parts in current list */
    int parts(void) const { return static_cast<int>(names_.size()); }
    /** @brief Return file name of part (0 based), empty when out of range */
    std::string name(int part) const;

    /** @brief Return default list file name of part 0 to 5, else nullptr */
    static const char * file_name(int part);
    /**
     * @brief Return border color due after default list part: 7 for parts 1 and
     * 2 of each core, 5 for part 3
     */
    static uint8_t expected_border(int part);

    /** @brief Set per part limit in emulated frames */
    void set_timeout_frames(uint32_t frames) { timeout_frames_ = frames; }
    /** @brief Set per part wall clock limit in milliseconds, 0 for none */
    void set_wall_ms(uint32_t ms) { wall_ms_ = ms; }
    /**
     * @brief Hold emulation to wall clock, one frame period per frame
     *
     * Use with cycle timed ring: board replays writes in real time, reads must
     * not overtake them. Off by default (tests, sync mode)
     */
    void set_realtime(bool on) { realtime_ = on; }

    /** @brief Set abort check, polled every frame, true aborts run */
    void set_cancel(std::function<bool()> cancel) { cancel_ = std::move(cancel); }

    /**
     * @brief Load all listed files and check each as set_part() does
     *
     * run() calls this unless set_part() supplied every part
     *
     * @param error  receives reason on failure
     * @return true when all files pass
     */
    bool prepare(std::string & error);

    /**
     * @brief Supply bytes of one part instead of reading its file
     *
     * Check BASIC start load address, plus core and flags for default list
     * run() uses supplied bytes only when every part is supplied, otherwise
     * prepare() reloads all parts from files
     *
     * @param part   0 based index, below parts()
     * @param bytes  whole PRG
     * @param error  receives reason on failure
     * @return true when part is accepted
     */
    bool set_part(int part, std::vector<data_t> bytes, std::string & error);

    /** @brief Run all parts, stop at first failure */
    SidemuResult run(void);

  private:
    /** @brief Run one frame instruction by instruction, track program */
    void run_frame_sampled(bool & started, bool & done, uint8_t & border);
    bool ready_on_screen(void) const;
    void say(const std::string & text) const;
    /** @brief Fill expected_ for every part, note files of unknown layout */
    void derive_expected(void);

    Machine & machine_;
    Player & player_;
    std::string dir_;
    Print print_;
    bool ansi_;
    bool realtime_ = false;
    uint32_t timeout_frames_ = kDefaultTimeoutFrames;
    uint32_t wall_ms_ = kDefaultWallMs;
    std::function<bool()> cancel_;
    bool custom_ = false;
    std::vector<std::string> names_;
    std::vector<char> have_;
    std::vector<uint8_t> expected_;  /* per part, set by run() */
    std::vector<std::vector<data_t>> files_;
};

} /* namespace usbsid */

#endif /* _US_HOST_SIDEMU_UPDATE_H_ */

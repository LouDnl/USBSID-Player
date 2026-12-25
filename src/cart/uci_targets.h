/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci_targets.h
 * Command targets of the Ultimate Command Interface: DOS and control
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
#ifndef _US_CART_UCI_TARGETS_H_
#define _US_CART_UCI_TARGETS_H_

#include "types.h"

#if US_UCI

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "cart/uci_files.h"

namespace usbsid {

/** @brief Bytes on their way to or from expansion RAM */
struct UciBlock {
  std::unique_ptr<data_t[]> data; /* nullptr without memory */
  uint32_t size = 0;

  bool allocate(uint32_t bytes);
};

/** @brief Command with all it needs to know about the machine */
struct UciJob {
  bool more = false;           /* Rest of the last reply instead of a command */
  std::vector<data_t> bytes;
  std::vector<addr_t> sids;    /* Addresses of the SID chips */
  bool turbo = false;          /* Speed registers are there */
  uint32_t reu_size = 0;       /* Expansion RAM fitted, 0 for none */
  UciBlock reu;                /* What uci_reu_range() asked for */
};

struct UciReply {
  std::vector<data_t> data;
  std::string status;
  bool last = true;
  UciBlock reu;                /* Goes into expansion RAM */
  uint32_t reu_at = 0;
};

/** @brief When to give up on a command */
struct UciLimit {
  std::chrono::steady_clock::time_point end;
  const std::atomic<bool> & abort; /* Ends a load early, never a save */
  const std::atomic<bool> & drop;  /* Nobody waits for the reply */

  bool over(void) const { return drop || std::chrono::steady_clock::now() >= end; }
};

/**
 * @brief Range of expansion RAM a command saves to a file, clipped to the RAM fitted
 *
 * @return false for other commands and for an empty range
 */
bool uci_reu_range(const std::vector<data_t> & bytes, uint32_t reu_size, uint32_t & at, uint32_t & size);

/** @brief Ultimate DOS: one folder and one open file */
class UciDos
{
  public:
    explicit UciDos(UciFolder & folder) : folder_(folder) {}
    void reset(void);
    void command(const UciJob & job, UciReply & reply, const UciLimit & limit);
    void more(UciReply & reply);

  private:
    enum class Reading : uint8_t { Nothing, File, Folder };

    void info(const UciPath & path, UciReply & reply) const;
    void change_dir(const std::string & to, UciReply & reply);
    UciErr copy(const std::string & name, const std::string & to, const UciLimit & limit);
    void load_reu(const UciJob & job, UciReply & reply, const UciLimit & limit);
    void save_reu(const UciJob & job, UciReply & reply, const UciLimit & limit);

    UciFolder & folder_;
    UciPath path_;
    UciFile file_;
    std::vector<UciEntry> entries_;
    size_t entry_count_ = 0;     /* Set by the open command only */
    size_t entry_ = 0;
    unsigned remaining_ = 0;
    Reading reading_ = Reading::Nothing;
};

/** @brief All targets, one command at a time */
class UciTargets
{
  public:
    enum : uint8_t { kDos1 = 1, kDos2 = 2, kControl = 4, kTargetMask = 0x0f, kNoReply = 0x80 };

    UciFolder folder;

    /** @brief Close files, back to the top folder */
    void reset(void);
    void run(const UciJob & job, UciReply & reply, const UciLimit & limit);

  private:
    void control(const UciJob & job, UciReply & reply, const UciLimit & limit);
    void control_reu(const UciJob & job, bool save, UciReply & reply, const UciLimit & limit);

    UciDos dos1_{folder};
    UciDos dos2_{folder};
    uint8_t target_ = 0;
};

} /* namespace usbsid */

#endif /* US_UCI */

#endif /* _US_CART_UCI_TARGETS_H_ */

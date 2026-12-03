/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * sidemu_update.cpp
 * SIDEmu firmware update runner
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

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>

#include "screen_text.h"
#include "sidemu_update.h"

namespace usbsid {

namespace {

const char * const kNames[SidemuUpdate::kParts] = {
  "sidemu_fw_core1_1_of_3.prg", "sidemu_fw_core1_2_of_3.prg", "sidemu_fw_core1_3_of_3.prg",
  "sidemu_fw_core2_1_of_3.prg", "sidemu_fw_core2_2_of_3.prg", "sidemu_fw_core2_3_of_3.prg",
};

/* Parameter bytes $0bd8 (core select) and $0bd9 (flags), PRG load $0801 */
constexpr size_t kCoreOffset = 0x3d9;
constexpr size_t kFlagsOffset = 0x3da;
constexpr size_t kParamEnd = 0x3de;      /* file offset of $0bdd, block count */
constexpr uint8_t kBorderRed = 2;
constexpr addr_t kProgLow = 0x0801;
constexpr addr_t kProgHigh = 0x9fff;   /* BASIC and KERNAL ROM above */

/* Flags byte per part of one core: erase, write, final */
constexpr uint8_t kFlagsOfPart[3] = { 0x01, 0x00, 0x02 };

}

SidemuUpdate::SidemuUpdate(Machine & machine, Player & player, const std::string & dir,
                           Print print, bool ansi)
  : machine_(machine), player_(player), dir_(dir), print_(std::move(print)), ansi_(ansi)
{
  set_files(std::vector<std::string>(kNames, kNames + kParts));
  custom_ = false;
}

void SidemuUpdate::set_files(std::vector<std::string> names)
{
  custom_ = true;
  names_ = std::move(names);
  have_.assign(names_.size(), 0);
  files_.assign(names_.size(), std::vector<data_t>());
  expected_.assign(names_.size(), 7);
}

std::string SidemuUpdate::name(int part) const
{
  return (part >= 0 && part < parts()) ? names_[static_cast<size_t>(part)] : std::string();
}

void SidemuUpdate::derive_expected(void)
{
  expected_.assign(names_.size(), 7);
  for (int i = 0; i < parts(); i++) {
    const size_t at = static_cast<size_t>(i);
    if (!custom_) { expected_[at] = expected_border(i); continue; }
    const std::vector<data_t> & bytes = files_[at];
    if (bytes.size() > kParamEnd) {
      expected_[at] = (bytes[kFlagsOffset] & 0x02) ? 5 : 7;
    } else {
      expected_[at] = (i == parts() - 1) ? 5 : 7;
      say(names_[at] + ": layout unknown, expecting border " +
          c64_color_name(expected_[at]) + " (last file green, others yellow)\n");
    }
  }
}

const char * SidemuUpdate::file_name(int part)
{
  return (part >= 0 && part < kParts) ? kNames[part] : nullptr;
}

uint8_t SidemuUpdate::expected_border(int part)
{
  return ((part % 3) == 2) ? 5 : 7;
}

void SidemuUpdate::say(const std::string & text) const
{
  if (print_) print_(text);
}

bool SidemuUpdate::prepare(std::string & error)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  std::vector<fs::path> paths;
  for (const std::string & name : names_) {
    const fs::path given(name);
    paths.push_back(given.is_absolute() ? given : fs::path(dir_) / name);
    if (!fs::is_regular_file(paths.back(), ec)) {
      error = "missing file " + name + (given.is_absolute() ? std::string() : " in " + dir_);
      return false;
    }
  }
  for (int i = 0; i < parts(); i++) {
    const std::string & name = names_[static_cast<size_t>(i)];
    FILE * f = fopen(paths[static_cast<size_t>(i)].string().c_str(), "rb");
    if (f == nullptr) { error = "cannot open " + name; return false; }
    std::vector<data_t> bytes;
    data_t buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) bytes.insert(bytes.end(), buf, buf + got);
    fclose(f);
    if (!set_part(i, std::move(bytes), error)) return false;
  }
  return true;
}

bool SidemuUpdate::set_part(int part, std::vector<data_t> bytes, std::string & error)
{
  if (part < 0 || part >= parts()) { error = "part out of range"; return false; }
  const std::string & name = names_[static_cast<size_t>(part)];
  if (custom_) {
    /* Require BASIC start PRG, load address $0801 */
    if (bytes.size() < 4 || bytes[0] != 0x01 || bytes[1] != 0x08) {
      error = name + " is not BASIC start PRG";
      return false;
    }
  } else {
    if (bytes.size() <= kFlagsOffset || bytes[0] != 0x01 || bytes[1] != 0x08) {
      error = name + " is not SIDEmu update program";
      return false;
    }
    const uint8_t core = static_cast<uint8_t>(part / 3);
    const uint8_t flags = kFlagsOfPart[part % 3];
    if (bytes[kCoreOffset] != core || bytes[kFlagsOffset] != flags) {
      char msg[160];
      snprintf(msg, sizeof(msg), "%s carries core %u flags %u, name says core %u flags %u",
               name.c_str(), bytes[kCoreOffset], bytes[kFlagsOffset], core, flags);
      error = msg;
      return false;
    }
  }
  files_[static_cast<size_t>(part)] = std::move(bytes);
  have_[static_cast<size_t>(part)] = 1;
  return true;
}

bool SidemuUpdate::ready_on_screen(void) const
{
  static const data_t ready[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2e }; /* READY. */
  Ram & ram = machine_.ram();
  for (addr_t base = 0x0400; base + sizeof(ready) < 0x07e8; base++) {
    size_t i = 0;
    while (i < sizeof(ready) && ram.dma_read(static_cast<addr_t>(base + i)) == ready[i]) i++;
    if (i == sizeof(ready)) return true;
  }
  return false;
}

/**
 * @brief Run one frame instruction by instruction to catch short parts too
 *
 * Latch border on each PC exit from program space, last exit being RTS to BASIC
 * Finish needs I flag clear, PC outside program space and READY. on screen
 * (program clears screen on entry). Border alone proves nothing: erase phase
 * cycles all colors
 *
 * @param started  set once PC enters RAM program space
 * @param done     set once program has returned to BASIC prompt
 * @param border   latched border color
 */
void SidemuUpdate::run_frame_sampled(bool & started, bool & done, uint8_t & border)
{
  Mos6510 & cpu = machine_.cpu();
  Mos6569 & vic = machine_.vic();
  machine_.keyboard().tick_frame();
  const uint64_t target = vic.frames() + 1;
  bool was_in_prog = false;
  while (vic.frames() < target && !done) {
    machine_.step_instruction();
    if (cpu.jammed()) return;
    const addr_t pc = cpu.pc();
    const bool in_prog = pc >= kProgLow && pc <= kProgHigh;
    if (in_prog) started = true;
    else if (was_in_prog) border = vic.peek(0x20) & 0x0f;
    was_in_prog = in_prog;
    if (!started || in_prog || (cpu.p() & kFlagI) != 0 || player_.typing()) continue;
    if (ready_on_screen()) done = true;
  }
}

SidemuResult SidemuUpdate::run(void)
{
  SidemuResult res;
  std::string error;
  bool all = true;
  for (char h : have_) all = all && h != 0;
  if (!all && !prepare(error)) {
    res.reason = error;
    say("FAIL: " + error + "\n");
    return res;
  }

  /* Keep frame deadline across parts: pace typing between parts too */
  const VicTiming & vt = machine_.vic().timing();
  const auto period = std::chrono::nanoseconds(
    static_cast<long long>(vt.cycles_per_line) * vt.lines_per_frame * 1000000000ll / vt.clock_hz);
  auto deadline = std::chrono::steady_clock::now();

  derive_expected();
  const int total = parts();
  for (int part = 0; part < total; part++) {
    res.part = part;
    const std::vector<data_t> & bytes = files_[static_cast<size_t>(part)];
    char line[160];
    snprintf(line, sizeof(line), "Part %d of %d: %s, expects border %s\n", part + 1, total,
             names_[static_cast<size_t>(part)].c_str(), c64_color_name(expected_[static_cast<size_t>(part)]));
    say(line);

    bool ok;
    if (part == 0) {
      /* Keep boot SID writes (KERNAL init) off real backend */
      SidBackend & real = machine_.sid().backend();
      NullSidBackend quiet;
      machine_.set_sid_backend(quiet);
      /* Boot empty BASIC program: init_prg() runs frames after RUN, short part 1
       * would end unseen there */
      static const data_t idle[] = { 0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x80, 0x00, 0x00, 0x00 };
      ok = player_.load_prg(idle, sizeof(idle)) && player_.init_prg();
      machine_.set_sid_backend(real);
      machine_.sid().resync();
      if (ok) say("Booted\n");
    } else {
      ok = true;
    }
    ok = ok && player_.chain_prg(bytes.data(), bytes.size());
    if (!ok) {
      res.border = 0xff;
      res.reason = "cannot start part " + std::to_string(part + 1);
      say("FAIL: " + res.reason + "\n");
      return res;
    }

    const auto t0 = std::chrono::steady_clock::now();
    bool started = false;
    bool done = false;
    uint8_t latched = 0xff;
    uint32_t frames = 0;
    std::string abort_reason;
    while (!done) {
      if (cancel_ && cancel_()) { abort_reason = "cancelled"; break; }
      if (frames >= timeout_frames_) {
        abort_reason = std::string("timeout after ") + std::to_string(frames) + " frames, program " +
                       (started ? "started" : "never started");
        break;
      }
      if (wall_ms_ != 0) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - t0).count();
        if (ms > static_cast<long long>(wall_ms_)) {
          abort_reason = std::string("wall clock limit after ") + std::to_string(frames) + " frames";
          break;
        }
      }
      run_frame_sampled(started, done, latched);
      ++frames;
      if (realtime_) {
        deadline += period;
        const auto now = std::chrono::steady_clock::now();
        if (now > deadline + period) deadline = now;   /* late: no catch up burst */
        else std::this_thread::sleep_until(deadline);
      }
      if (machine_.cpu().jammed()) { abort_reason = "CPU jammed"; break; }
    }

    if (!done) {
      res.border = 0xff;
      res.reason = abort_reason;
      say("Screen at abort:\n" + screen_grab(machine_, ansi_));
      say("FAIL: part " + std::to_string(part + 1) + ": " + res.reason + "\n");
      return res;
    }

    const uint8_t border = (latched != 0xff) ? latched : static_cast<uint8_t>(machine_.vic().peek(0x20) & 0x0f);
    res.border = border;
    say(screen_grab(machine_, ansi_));
    snprintf(line, sizeof(line), "Part %d finished after %u frames, border %s (expected %s)\n",
             part + 1, frames, c64_color_name(border), c64_color_name(expected_[static_cast<size_t>(part)]));
    say(line);

    if (border == kBorderRed) {
      res.reason = "part " + std::to_string(part + 1) + " ended with red border (error)";
    } else if (border != expected_[static_cast<size_t>(part)]) {
      res.reason = std::string("part ") + std::to_string(part + 1) + " ended with border " +
                   c64_color_name(border) + ", expected " + c64_color_name(expected_[static_cast<size_t>(part)]) +
                   " (verdict read may be unreliable, rerun with --sidemu-trace --sidemu-settle 50)";
    }
    if (!res.reason.empty()) {
      say("FAIL: " + res.reason + "\n");
      return res;
    }
  }

  res.ok = true;
  res.part = total - 1;
  say("SUCCESS: all " + std::to_string(total) + " parts finished with expected border\n");
  return res;
}

} /* namespace usbsid */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_asid.cpp
 * See session_asid.h.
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

#include "session_asid.h"

#include <algorithm>

#include "mos6581_8580.h"
#include "vic_timing.h"

#if defined(__LINUX_ALSA__)
#include <alsa/asoundlib.h>
#endif

namespace usbsid {

namespace {

/* Play rate is read from CIA1 over the first frames of a song */
constexpr unsigned kSpeedFrames = 8;
/* Frames between two looks for the port, about a second */
constexpr unsigned kAliveFrames = 50;
/* FM/OPL writes arrive past the last SID: index at +$00, data at +$10 */
constexpr addr_t kFmIndex = kMaxSids * 0x20;
constexpr addr_t kFmData = kFmIndex + 0x10;

/** @brief False when RtMidi cannot be used: it crashes without an ALSA sequencer */
bool midi_system(void)
{
#if defined(__LINUX_ALSA__)
  snd_seq_t * seq = nullptr;
  if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, SND_SEQ_NONBLOCK) < 0) return false;
  snd_seq_close(seq);
#endif
  return true;
}

/** @brief Name that tells one opened port apart */
std::string watched_name(const std::string & full)
{
#if defined(_WIN32)
  /* The appended index moves when an earlier device goes */
  return asid_port_name(full);
#else
  return full;
#endif
}

size_t count_watched(const std::vector<std::string> & names, const std::string & watched)
{
  size_t n = 0;
  for (const std::string & name : names) n += (watched_name(name) == watched) ? 1 : 0;
  return n;
}

} /* namespace */

std::string asid_port_name(const std::string & full)
{
#if defined(__APPLE__)
  return full;
#else
  const char * const digits = "0123456789";
  size_t end = full.find_last_not_of(digits);
  if (end == std::string::npos || end + 1 == full.size()) return full;
#if !defined(_WIN32)
  /* "client:port 20:0" */
  if (full[end] != ':') return full;
  const size_t client = end;
  end = full.find_last_not_of(digits, client - 1);
  if (end == std::string::npos || end + 1 == client) return full;
#endif
  if (full[end] != ' ' || end == 0) return full;
  return full.substr(0, end);
#endif
}

bool asid_list_ports(std::vector<AsidPort> & ports)
{
  ports.clear();
  if (!midi_system()) return false;
  for (const std::string & full : ASIDBackend::port_names()) {
    AsidPort port;
    port.name = asid_port_name(full);
    for (const AsidPort & other : ports) port.nth += (other.name == port.name) ? 1 : 0;
    ports.push_back(port);
  }
  return true;
}

AsidSessionSink::AsidSessionSink(std::string port, int nth, uint8_t prg_sids)
  : port_(std::move(port)), nth_(nth),
    prg_sids_(std::min<uint8_t>(std::max<uint8_t>(prg_sids, 1), ASID_MAXSID)),
    live_(*this), quiet_(*this)
{
}

AsidSessionSink::~AsidSessionSink(void)
{
  asid_.asid_close();
}

bool AsidSessionSink::open_(void)
{
  if (port_.empty()) { error_ = "no MIDI port chosen for ASID"; return false; }
  if (!midi_system()) { error_ = "no MIDI system on this computer"; return false; }
  const std::vector<std::string> names = ASIDBackend::port_names();
  if (names.empty()) { error_ = "no MIDI output ports"; return false; }
  int seen = 0;
  for (size_t i = 0; i < names.size(); i++) {
    if (asid_port_name(names[i]) != port_ || seen++ != nth_) continue;
    if (!asid_.asid_init(static_cast<int>(i), 1, &names[i]) || !asid_.is_connected()) {
      asid_.asid_close();
      error_ = "cannot open MIDI port " + port_;
      return false;
    }
    opened_ = watched_name(names[i]);
    opened_count_ = count_watched(names, opened_);
    return true;
  }
  error_ = "MIDI port not found: " + port_;
  return false;
}

/** @brief A vanished port takes writes without an error, look for its name */
bool AsidSessionSink::present_(void)
{
  return count_watched(asid_.open_port_names(), opened_) >= opened_count_;
}

bool AsidSessionSink::attach(Machine & machine)
{
  error_.clear();
  if (!is_open_) {
    if (!open_()) return false;
    is_open_ = true;
  }
  /* The receiver has its own layout: SIDs in tune order, FM/OPL in messages of its own */
  SidConfig & config = machine.sid().config();
  config.access_overhead = 1;
  config.render_idle = false;
  config.sids_socket_one = 1;
  config.sids_socket_two = 0;
  config.fmopl_sid = -1;
  config.force_socket_two = false;
  config.force_address = false;
  machine_ = &machine;
  held_ = false;
  sent_chips_ = 0;
  sent_fm_ = false;
  machine.set_sid_backend(live_);
  return true;
}

bool AsidSessionSink::prepare(Machine & machine, const SidFile * tune)
{
  tune_ = tune;
  multiplier_ = 1;
  forget_();
  if (tune == nullptr) {
    /* A program has no chip count */
    SidConfig & config = machine.sid().config();
    config.count = prg_sids_;
    for (uint8_t i = 0; i < kMaxSids; i++) {
      if (i >= prg_sids_) config.base[i] = 0;
    }
  } else {
    asid_.sendSIDEnvironment(vic_is_pal(machine.video_model()), multiplier_);
    asid_.sendSIDType(tune->sid_model == SidModel::Mos6581);
  }
  return asid_.is_connected();
}

bool AsidSessionSink::frame_done(const std::atomic<bool> & stopping)
{
  (void)stopping;
  if (held_) return true;
  if (frames_ < kSpeedFrames) {
    ++frames_;
    check_speed_();
  }
  if (++alive_ >= kAliveFrames) {
    alive_ = 0;
    if (!present_()) {
      error_ = "MIDI port is gone: " + port_;
      return false;
    }
  }
  return true;
}

/** @brief Send environment message again when play calls per frame change */
void AsidSessionSink::check_speed_(void)
{
  if (tune_ == nullptr || machine_ == nullptr) return;
  const int multiplier = asid_speed_multiplier(
    tune_->song_uses_cia(song_), machine_->cia1().latch_a(),
    vic_cycles_per_frame(machine_->video_model()));
  if (multiplier == multiplier_) return;
  asid_.sendSIDEnvironment(vic_is_pal(machine_->video_model()), multiplier);
  multiplier_ = multiplier;
}

/** @brief Follow the FM/OPL register file */
void AsidSessionSink::record_(addr_t reg, data_t value)
{
  if (reg < kFmIndex) return;
  if ((reg & 0x1f) == 0x10) {
    fm_[fm_index_] = value;
    fm_written_[fm_index_] = true;
  } else {
    fm_index_ = static_cast<uint8_t>(value);
  }
}

void AsidSessionSink::forget_(void)
{
  std::fill(fm_, fm_ + 256, static_cast<data_t>(0));
  std::fill(fm_written_, fm_written_ + 256, false);
  fm_index_ = 0;
}

void AsidSessionSink::send_fm_(uint8_t index, data_t value)
{
  asid_.write(kFmIndex, index, 0);
  asid_.write(kFmData, value, 0);
}

/** @brief Zero every SID written so far, attenuate and release all FM/OPL voices */
void AsidSessionSink::hush_(void)
{
  asid_.reset(); /* Drop what was not sent */
  for (uint8_t c = 0; c < ASID_MAXSID; c++) {
    if ((sent_chips_ & (1u << c)) == 0) continue;
    for (data_t r = 0; r <= 0x18; r++) asid_.write(static_cast<addr_t>(c * 0x20 + r), 0x00, 0);
  }
  if (sent_fm_) {
    /* Total level of operators, gaps in range are no registers */
    for (unsigned r = 0x40; r <= 0x55; r++) {
      if ((r & 0x07) < 6) send_fm_(static_cast<uint8_t>(r), 0x3f);
    }
    for (unsigned r = 0xb0; r <= 0xb8; r++) {
      send_fm_(static_cast<uint8_t>(r), static_cast<data_t>(fm_[r] & ~0x20));
    }
    send_fm_(0xbd, static_cast<data_t>(fm_[0xbd] & ~0x1f));
  }
  asid_.flush();
  sent_chips_ = 0;
  sent_fm_ = false;
}

void AsidSessionSink::silence(Machine & machine)
{
  (void)machine;
  if (!is_open_ || held_) return;
  held_ = true;
  hush_();
}

void AsidSessionSink::restore(Machine & machine)
{
  if (!is_open_) return;
  held_ = false;
  /* A seek skips frames that tell speed */
  if (frames_ < kSpeedFrames) check_speed_();
  asid_.reset();
  Mos6581_8580 & sid = machine.sid();
  const uint8_t chips = std::min<uint8_t>(std::max<uint8_t>(sid.config().count, 1), ASID_MAXSID);
  for (uint8_t c = 0; c < chips; c++) {
    for (data_t r = 0; r <= 0x18; r++) {
      const addr_t reg = static_cast<addr_t>(c * 0x20 + r);
      data_t value = sid.mask_for_output(reg, sid.peek(reg));
      if (r == 0x18 && (sid.chip_mute() & (1u << c))) value &= 0xf0;
      asid_.write(reg, value, 0);
    }
    sent_chips_ = static_cast<uint8_t>(sent_chips_ | (1u << c));
  }
  /* Settings first, then pitch, key on last */
  const auto send = [this](unsigned r) {
    if (!fm_written_[r]) return;
    send_fm_(static_cast<uint8_t>(r), fm_[r]);
    sent_fm_ = true;
  };
  send(0x01);
  send(0x08);
  for (unsigned r = 0x20; r <= 0xf5; r++) {
    if (r < 0xa0 || r > 0xbd) send(r);
  }
  for (unsigned r = 0xa0; r <= 0xa8; r++) send(r);
  for (unsigned r = 0xc0; r <= 0xc8; r++) send(r);
  send(0xbd);
  for (unsigned r = 0xb0; r <= 0xb8; r++) send(r);
  if (sent_fm_) asid_.write(kFmIndex, fm_index_, 0); /* Index of the following data write */
  asid_.flush();
}

void AsidSessionSink::detach(Machine & machine)
{
  if (!is_open_) return;
  silence(machine);
  asid_.asid_close(); /* Ends play mode */
  is_open_ = false;
  machine_ = nullptr;
}

void AsidSessionSink::song_started(uint16_t song, uint32_t length_ms, bool more)
{
  (void)length_ms; (void)more;
  song_ = song;
  frames_ = 0;
  alive_ = 0;
  /* A song chosen after the end of one */
  if (held_ && machine_ != nullptr) restore(*machine_);
}

void AsidSessionSink::Live::write(addr_t reg, data_t value, uint16_t cycles)
{
  sink_.record_(reg, value);
  if (sink_.held_) return;
  if (reg >= kFmIndex) {
    sink_.sent_fm_ = true;
  } else if ((reg >> 5) < ASID_MAXSID) {
    sink_.sent_chips_ = static_cast<uint8_t>(sink_.sent_chips_ | (1u << (reg >> 5)));
  }
  sink_.asid_.write(reg, value, cycles);
}

void AsidSessionSink::Live::flush(void)
{
  if (!sink_.held_) sink_.asid_.flush();
}

void AsidSessionSink::Live::reset(void)
{
  /* Another song starts: nothing of the old one keeps sounding */
  if (!sink_.held_ && (sink_.sent_chips_ != 0 || sink_.sent_fm_)) sink_.hush_();
  else sink_.asid_.reset();
  sink_.forget_();
}

} /* namespace usbsid */

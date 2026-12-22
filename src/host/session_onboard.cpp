/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_onboard.cpp
 * See session_onboard.h.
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

#include "session_onboard.h"

#include <algorithm>

#include "machine.h"
#include "mos6581_8580.h"
#include "onboard_map.h"
#include "sidfile.h"
#include "vic_timing.h"

namespace usbsid {

namespace {

/* Failed polls in a row before board counts as gone, start of song only */
constexpr int kMaxFailedPolls = 8;
/* First play time may lead time since load by this much */
constexpr uint32_t kStartSlackMs = 500;
/* frame_done() check interval, also bounds stop latency */
constexpr auto kFrameWait = std::chrono::milliseconds(5);

/** @brief Whole milliseconds between two points */
uint32_t ms_between(std::chrono::steady_clock::time_point from,
                    std::chrono::steady_clock::time_point to)
{
  return static_cast<uint32_t>(
    std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count());
}

} /* namespace */

OnboardSessionSink::OnboardSessionSink(std::unique_ptr<OnboardDevice> device,
                                       const OnboardTiming & timing)
  : device_(std::move(device)), timing_(timing)
{
  worker_ = std::thread(&OnboardSessionSink::work_, this);
}

OnboardSessionSink::~OnboardSessionSink(void)
{
  request_close_();
  {
    std::lock_guard<std::mutex> lk(lock_);
    quit_ = true;
    signal_();
  }
  worker_.join();
}

/* ---- session side ------------------------------------------------------- */

/** @brief Wake worker for changed state (lock_ held) */
void OnboardSessionSink::signal_(void)
{
  ++signals_;
  work_cv_.notify_all();
}

OnboardSupport OnboardSessionSink::probe(void)
{
  std::unique_lock<std::mutex> lk(lock_);
  if (ready_) return OnboardSupport::Ready;
  const uint32_t request = ++open_requests_;
  signal_();
  state_cv_.wait(lk, [this, request](void) { return open_done_ >= request; });
  return support_;
}

std::string OnboardSessionSink::error(void) const
{
  std::lock_guard<std::mutex> lk(lock_);
  return error_;
}

bool OnboardSessionSink::attach(Machine & machine)
{
  /* Emulation feeds no hardware, drop layout and access cost of earlier output */
  SidConfig & config = machine.sid().config();
  const SidConfig defaults;
  config.access_overhead = 0;
  config.render_idle = false;
  config.sids_socket_one = defaults.sids_socket_one;
  config.sids_socket_two = defaults.sids_socket_two;
  config.fmopl_sid = defaults.fmopl_sid;
  machine.set_sid_backend(backend_);
  return probe() == OnboardSupport::Ready;
}

bool OnboardSessionSink::prepare(Machine & machine, const SidFile * tune)
{
  std::lock_guard<std::mutex> lk(lock_);
  if (file_.size() > kOnboardMaxFileBytes) {
    error_ = "file too large for the board (max 65535 bytes)";
    return false;
  }
  /* Program carries no SID setup: board plays it on own config, traces match that */
  if (!file_is_sid_ && board_sids_ >= 1 && board_sids_ <= kOnboardChips) {
    SidConfig & config = machine.sid().config();
    config.count = static_cast<uint8_t>(board_sids_);
    for (uint8_t i = 0; i < kMaxSids; i++) {
      config.base[i] = (i < config.count) ? session_default_sid_base(i) : 0;
    }
  }
  default_song_ = (tune != nullptr) ? tune->start_song : 1;
  boots_ = !file_is_sid_ || (tune != nullptr && tune->is_basic);
  frame_ms_ = 1000.0 * static_cast<double>(vic_cycles_per_frame(machine.video_model())) /
              static_cast<double>(machine.vic().timing().clock_hz);
  return true;
}

void OnboardSessionSink::set_file(const data_t * bytes, size_t len, bool is_sid)
{
  std::lock_guard<std::mutex> lk(lock_);
  file_.assign(bytes, bytes + len);
  file_is_sid_ = is_sid;
  ++file_generation_;
}

void OnboardSessionSink::song_started(uint16_t song, uint32_t length_ms, bool more)
{
  std::lock_guard<std::mutex> lk(lock_);
  want_.playing = true;
  want_.paused = false;
  want_.song = song;
  want_.length_ms = length_ms;
  want_.more = more;
  ++want_.generation;
  frames_ = 0;
  signal_();
}

void OnboardSessionSink::stopped(void)
{
  std::lock_guard<std::mutex> lk(lock_);
  if (!want_.playing) return;
  want_.playing = false;
  want_.paused = false;
  ++want_.generation;
  signal_();
  state_cv_.notify_all();
}

void OnboardSessionSink::paused(bool paused)
{
  std::lock_guard<std::mutex> lk(lock_);
  if (paused == want_.paused) return;
  const Clock::time_point now = Clock::now();
  if (paused) clock_ms_ = board_ms_(now); /* Freeze estimate */
  want_.paused = paused;
  clock_at_ = now;
  signal_();
}

void OnboardSessionSink::mute(uint8_t chip, uint8_t voice, bool muted)
{
  if (chip < 1 || chip > kOnboardChips || voice > 3) return;
  std::lock_guard<std::mutex> lk(lock_);
  uint8_t & mask = (voice == 0) ? want_.chip_mute : want_.voice_mute[chip - 1];
  const uint8_t bit = static_cast<uint8_t>(1u << ((voice == 0) ? chip - 1 : voice - 1));
  mask = static_cast<uint8_t>(muted ? (mask | bit) : (mask & ~bit));
  signal_();
}

double OnboardSessionSink::board_ms_(Clock::time_point now) const
{
  if (want_.paused) return clock_ms_;
  double ahead = std::chrono::duration<double, std::milli>(now - clock_at_).count();
  /* Between polls, never run far past last reading */
  if (!clock_free_ && !clock_missed_) ahead = std::min(ahead, 1.25 * timing_.poll_ms);
  return clock_ms_ + ahead;
}

bool OnboardSessionSink::frame_done(const std::atomic<bool> & stopping)
{
  std::unique_lock<std::mutex> lk(lock_);
  if (failed_) return false;
  if (!want_.playing) return true;
  const double target = static_cast<double>(++frames_) * frame_ms_;
  while (!stopping) {
    if (failed_) return false;
    if (!want_.playing) break;
    if (clock_generation_ == want_.generation && board_ms_(Clock::now()) + 1.0 >= target) break;
    state_cv_.wait_for(lk, kFrameWait);
  }
  return true;
}

/** @brief Close board on worker and wait for it */
void OnboardSessionSink::request_close_(void)
{
  std::unique_lock<std::mutex> lk(lock_);
  want_.playing = false;
  want_.paused = false;
  ++want_.generation;
  const uint32_t request = ++close_requests_;
  signal_();
  state_cv_.wait(lk, [this, request](void) { return close_done_ >= request; });
}

void OnboardSessionSink::detach(Machine & machine)
{
  (void)machine;
  request_close_();
}

/* ---- worker ------------------------------------------------------------- */

void OnboardSessionSink::work_(void)
{
  std::unique_lock<std::mutex> lk(lock_);
  for (;;) {
    const uint32_t seen = signals_;
    if (close_done_ != close_requests_) {
      const uint32_t request = close_requests_;
      lk.unlock();
      close_board_();
      lk.lock();
      close_done_ = request;
      state_cv_.notify_all();
      continue;
    }
    if (open_done_ != open_requests_) {
      const uint32_t request = open_requests_;
      lk.unlock();
      open_board_();
      lk.lock();
      open_done_ = request;
      state_cv_.notify_all();
      continue;
    }
    if (quit_) break;

    lk.unlock();
    reconcile_();
    lk.lock();

    const Clock::time_point until = (open_ && running_)
      ? poll_at_ : Clock::now() + std::chrono::milliseconds(timing_.poll_ms);
    work_cv_.wait_until(lk, until, [this, seen](void) { return signals_ != seen; });
  }
}

/** @brief Bring board in line with wanted state */
void OnboardSessionSink::reconcile_(void)
{
  if (!open_) return;
  Wanted want;
  {
    std::lock_guard<std::mutex> lk(lock_);
    if (failed_) return;
    want = want_;
  }
  if (device_->lost()) {
    fail_("lost contact with the board", false);
    return;
  }

  if (want.generation != done_generation_) {
    if (want.playing) {
      start_song_();
    } else {
      done_generation_ = want.generation;
      if (running_) halt_();
    }
    return;
  }

  if (!running_) return;
  if (Clock::now() >= poll_at_) poll_();
  if (!running_) return;
  /* PAUSE before start is lost, on board stopped at its max it resumes */
  const bool at_max = max_ms_ != kOnboardNoLimit && last_ms_ >= max_ms_;
  if (confirmed_ && want.paused != board_paused_ && !(want.paused && at_max)) toggle_pause_();
  if (running_) sync_mutes_(want);
}

void OnboardSessionSink::open_board_(void)
{
  {
    std::lock_guard<std::mutex> lk(lock_);
    if (ready_) return;
  }
  if (open_) device_->close();
  open_ = used_ = running_ = confirmed_ = board_paused_ = false;
  sent_file_ = 0;

  OnboardSupport support = OnboardSupport::NoBoard;
  int sids = -1;
  if (device_->open()) {
    int has = device_->has_player();
    if (has < 0) has = (device_->play_time() >= 0) ? 1 : 0;
    if (has > 0) {
      support = OnboardSupport::Ready;
      open_ = true;
      sids = device_->sid_count();
    } else {
      support = OnboardSupport::NoPlayer;
      device_->close();
    }
  }

  std::lock_guard<std::mutex> lk(lock_);
  done_generation_ = want_.generation; /* Earlier song requests are void */
  support_ = support;
  board_sids_ = sids;
  ready_ = (support == OnboardSupport::Ready);
  failed_ = false;
  error_ = ready_ ? ""
         : (support == OnboardSupport::NoPlayer) ? "no onboard player in this firmware"
                                                 : "no USBSID-Pico board found";
}

/** @brief Leave board silent and close it */
void OnboardSessionSink::close_board_(void)
{
  if (open_ && used_ && !device_->lost()) {
    if (running_ && !confirmed_) await_start_();
    device_->ffwd(false);
    if (board_paused_) toggle_pause_();
    if (sent_chip_mute_ != 0 ||
        std::any_of(sent_voice_mute_, sent_voice_mute_ + kOnboardChips,
                    [](uint8_t m) { return m != 0; })) {
      device_->mute(0, 0, false);
    }
    device_->command(OnboardCommand::Stop);
    sleep_(timing_.settle_ms);
  }
  if (open_) device_->close();
  open_ = used_ = running_ = confirmed_ = board_paused_ = false;

  std::lock_guard<std::mutex> lk(lock_);
  ready_ = false;
}

/**
 * @brief Load wanted song, upload file first when it is new
 *
 * STOP goes first: old play time above new max would cancel load on board
 */
void OnboardSessionSink::start_song_(void)
{
  used_ = true;
  halt_();

  Wanted want;
  std::vector<data_t> file;
  bool is_sid = true;
  bool boots = false;
  uint32_t file_generation = 0;
  uint16_t default_song = 1;
  {
    /* Latest request wins, song changes during halt_() collapse */
    std::lock_guard<std::mutex> lk(lock_);
    if (failed_ || !want_.playing) return;
    want = want_;
    file_generation = file_generation_;
    if (file_generation != sent_file_) file = file_;
    is_sid = file_is_sid_;
    boots = boots_;
    default_song = default_song_;
  }

  if (file_generation != sent_file_) {
    if (!device_->upload(file.data(), file.size(), is_sid)) {
      fail_("upload to the board failed");
      return;
    }
    sent_file_ = file_generation;
    std::lock_guard<std::mutex> lk(lock_);
    if (want_.generation != want.generation) return; /* Start over */
  }
  done_generation_ = want.generation;

  const long before = device_->play_time();
  baseline_ms_ = (before > 0) ? static_cast<uint32_t>(before) : 0;
  max_ms_ = onboard_board_max_ms(want.length_ms, want.more);
  const OnboardLoadPlan plan = onboard_load_plan(want.song, default_song);
  if (!device_->set_playtime(max_ms_) || !device_->load(plan.load_arg) ||
      !device_->command(OnboardCommand::Start) ||
      (plan.prev_after && !device_->command(OnboardCommand::Prev)) ||
      !device_->mute(0, 0, false)) {
    fail_("the board does not take commands");
    return;
  }
  sent_chip_mute_ = 0;
  std::fill(sent_voice_mute_, sent_voice_mute_ + kOnboardChips, 0);

  running_ = true;
  confirmed_ = false;
  load_generation_ = want.generation;
  load_at_ = Clock::now();
  start_limit_ms_ = boots ? timing_.start_boot_ms : timing_.start_ms;
  poll_at_ = load_at_ + std::chrono::milliseconds(timing_.poll_ms / 5);
  failed_polls_ = 0;
  last_ms_ = 0;
  sync_mutes_(want);
}

/** @brief Stop board: unpause, STOP, give player some frames */
void OnboardSessionSink::halt_(void)
{
  /* STOP is lost while board still boots */
  if (running_ && !confirmed_) await_start_();
  {
    std::lock_guard<std::mutex> lk(lock_);
    if (failed_) return;
  }
  if (board_paused_) toggle_pause_();
  if (!device_->command(OnboardCommand::Stop)) {
    fail_("the board does not take commands");
    return;
  }
  running_ = false;
  sleep_(timing_.settle_ms);
}

/** @brief Poll until load shows play time, bounded by start limit */
void OnboardSessionSink::await_start_(void)
{
  while (running_ && !confirmed_) {
    sleep_(timing_.poll_ms / 5);
    if (device_->lost()) {
      fail_("lost contact with the board", false);
      return;
    }
    poll_();
  }
}

/** @brief Read play time and publish it */
void OnboardSessionSink::poll_(void)
{
  const long reply = device_->play_time();
  const Clock::time_point now = Clock::now();
  poll_at_ = now + std::chrono::milliseconds(confirmed_ ? timing_.poll_ms : timing_.poll_ms / 5);
  if (reply < 0) {
    if (confirmed_) {
      /* Board plays on its own: keep song clock running and keep polling */
      std::lock_guard<std::mutex> lk(lock_);
      clock_missed_ = true;
      state_cv_.notify_all();
    } else if (++failed_polls_ >= kMaxFailedPolls) {
      fail_("lost contact with the board", false);
    }
    return;
  }
  failed_polls_ = 0;
  const uint32_t ms = static_cast<uint32_t>(reply);

  if (!confirmed_) {
    /* Stopped or booting board repeats old play time */
    const uint32_t since = ms_between(load_at_, now);
    confirmed_ = ms > 0 && ms != baseline_ms_ && ms <= since + kStartSlackMs;
    if (!confirmed_) {
      if (since > start_limit_ms_) fail_("the board did not start the tune");
      return;
    }
  }
  last_ms_ = ms;

  std::lock_guard<std::mutex> lk(lock_);
  clock_missed_ = false;
  if (clock_generation_ != load_generation_) {
    clock_generation_ = load_generation_;
    clock_free_ = false;
  }
  if (!clock_free_) {
    clock_ms_ = static_cast<double>(ms);
    clock_at_ = now;
    clock_free_ = max_ms_ != kOnboardNoLimit && ms >= max_ms_;
  }
  state_cv_.notify_all();
}

void OnboardSessionSink::toggle_pause_(void)
{
  if (!device_->command(OnboardCommand::Pause)) {
    board_paused_ = false; /* No retry loop on dead channel */
    fail_("the board does not take commands");
    return;
  }
  board_paused_ = !board_paused_;
}

/** @brief Send mute differences to board */
void OnboardSessionSink::sync_mutes_(const Wanted & want)
{
  for (uint8_t c = 0; c < kOnboardChips; c++) {
    const uint8_t chip = static_cast<uint8_t>(c + 1);
    const uint8_t bit = static_cast<uint8_t>(1u << c);
    if ((want.chip_mute & bit) != (sent_chip_mute_ & bit)) {
      const bool muted = (want.chip_mute & bit) != 0;
      device_->mute(chip, 0, muted);
      sent_chip_mute_ = static_cast<uint8_t>(sent_chip_mute_ ^ bit);
      if (!muted) sent_voice_mute_[c] = 0; /* Send voice mutes again */
    }
    for (uint8_t v = 0; v < 3; v++) {
      const uint8_t vbit = static_cast<uint8_t>(1u << v);
      if ((want.voice_mute[c] & vbit) == (sent_voice_mute_[c] & vbit)) continue;
      device_->mute(chip, static_cast<uint8_t>(v + 1), (want.voice_mute[c] & vbit) != 0);
      sent_voice_mute_[c] = static_cast<uint8_t>(sent_voice_mute_[c] ^ vbit);
    }
  }
}

/**
 * @brief Give up: publish error, try to silence board
 *
 * @param silence  false on lost contact, board may still play
 */
void OnboardSessionSink::fail_(const char * message, bool silence)
{
  {
    std::lock_guard<std::mutex> lk(lock_);
    failed_ = true;
    ready_ = false;
    error_ = message;
    state_cv_.notify_all();
  }
  running_ = false;
  if (silence && open_ && !device_->lost()) {
    if (board_paused_) device_->command(OnboardCommand::Pause);
    device_->command(OnboardCommand::Stop);
  }
  board_paused_ = false;
}

void OnboardSessionSink::sleep_(uint32_t ms) const
{
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

} /* namespace usbsid */

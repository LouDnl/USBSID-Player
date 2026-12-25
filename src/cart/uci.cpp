/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci.cpp
 * State machine follows the gateware of an Ultimate, register by register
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

#include "cart/uci.h"

#if US_UCI

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

#include "cart/uci_targets.h"
#include "core/bus.h"
#include "core/turbo.h"
#include "mos6581_8580.h"
#include "reu.h"

namespace usbsid {

namespace {

using Clock = std::chrono::steady_clock;

enum : data_t { /* Control register */
  kPush       = 0x01,
  kAccept     = 0x02,
  kAbort      = 0x04,
  kClearError = 0x08,
  kIrq        = 0x20,
  kHalt       = 0x80,
};

constexpr data_t kIdentification = 0xc9; /* Bit 7 is low while it pulls IRQ */

} /* namespace */

/** @brief Host side. The thread owns targets, everything else is shared under lock */
struct UciWorker {
  UciTargets targets;
  bool threaded = false;      /* Without a folder no command can block: they run in place */
  uint32_t limit_ms = 0;

  std::mutex lock;
  std::condition_variable wake;
  std::condition_variable finished;
  std::thread thread;
  UciJob job;
  uint32_t job_number = 0;
  bool job_waits = false;
  bool reset = false;
  bool quit = false;
  bool gone = false;
  UciReply reply;

  std::atomic<uint32_t> done{0};      /* Number of the job in reply */
  std::atomic<bool> abort{false};
  std::atomic<bool> drop{false};
  std::atomic<uint32_t> delay_ms{0};

  void run(const UciJob & todo, UciReply & to)
  {
    const UciLimit limit = { Clock::now() + std::chrono::milliseconds(limit_ms), abort, drop };
    if (delay_ms != 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    targets.run(todo, to, limit);
  }

  static void work(std::shared_ptr<UciWorker> w)
  {
    std::unique_lock<std::mutex> lk(w->lock);
    for (;;) {
      w->wake.wait(lk, [&]() { return w->quit || w->reset || w->job_waits; });
      if (w->quit) break;
      const bool reset = std::exchange(w->reset, false);
      const bool go = std::exchange(w->job_waits, false);
      const UciJob todo = std::move(w->job);
      const uint32_t number = w->job_number;
      if (go) w->drop = false;
      lk.unlock();
      if (reset) w->targets.reset();
      UciReply reply;
      if (go) w->run(todo, reply);
      lk.lock();
      if (go) {
        w->reply = std::move(reply);
        w->done.store(number, std::memory_order_release);
        w->finished.notify_all();
      }
    }
    w->targets.reset();
    w->gone = true;
    w->finished.notify_all();
  }
};

Uci::Uci(Bus & bus, const Mos6581_8580 & sid, const Turbo & turbo)
  : bus_(bus), sid_(sid), turbo_(turbo), worker_(new UciWorker), reply_(new UciReply)
{
}

Uci::~Uci(void)
{
  if (!worker_->thread.joinable()) return;
  std::unique_lock<std::mutex> lk(worker_->lock);
  worker_->quit = worker_->abort = true;
  worker_->wake.notify_all();
  /* Time to end a save. A host call that hangs keeps its thread, not the player */
  bool gone = false;
  for (unsigned i = 0; i < 2 && !gone; i++) {
    gone = worker_->finished.wait_for(lk, std::chrono::milliseconds(500), [&]() { return worker_->gone; });
    worker_->drop = true;
  }
  lk.unlock();
  if (gone) worker_->thread.join();
  else worker_->thread.detach();
}

bool Uci::configure(const UciConfig & config)
{
  config_ = config;
  worker_->limit_ms = config.limit_ms;
  worker_->threaded = !config.dir.empty();
  return config.dir.empty() || worker_->targets.folder.open(config.dir, config.write);
}

void Uci::slow_down(uint32_t ms) { worker_->delay_ms = ms; }

/* ---- registers ---------------------------------------------------------- */

data_t Uci::state_byte(void) const
{
  return static_cast<data_t>((has_data() ? 0x80 : 0) | (has_status() ? 0x40 : 0) | (state_ << 4) |
                             (error_ ? 0x08 : 0) | (abort_ ? 0x04 : 0) | (accepted_ ? 0x02 : 0) |
                             (pushed_ ? 0x01 : 0));
}

/** @brief Interrupt line, and whether cycle() is needed */
void Uci::lines(void)
{
  bus_.set_irq(IrqSource::Uci, replied() && irq_on_);
  const bool watch = wait_ == Wait::Reply && (halt_ || irq_on_);
  bus_.attach_uci(watch ? this : nullptr);
}

data_t Uci::io_peek(addr_t addr) const
{
  switch (addr & 3) {
    case 0:  return state_byte();
    case 1:  return static_cast<data_t>((replied() && irq_on_) ? kIdentification & 0x7f : kIdentification);
    case 2:  return has_data() ? data_[data_at_] : 0;
    default: return has_status() ? status_[status_at_] : 0;
  }
}

data_t Uci::io_read(addr_t addr)
{
  settle();
  const data_t value = io_peek(addr);
  switch (addr & 3) {
    case 0:
    case 1:
      return value;
    case 2:
      if (data_at_ < kBufferSize - 1) data_at_++;
      break;
    default:
      if (status_at_ < kStatusSize - 1) status_at_++;
      break;
  }
  if (irq_on_) {
    irq_on_ = false;
    lines();
  }
  return value;
}

void Uci::io_write(addr_t addr, data_t value)
{
  settle();
  /* An abort with nothing to wait for is over by the time of another write */
  if (wait_ == Wait::Abort && !job_out_) idle();
  switch (addr & 3) {
    case 0:
      control(value);
      break;
    case 1:
      command_[command_at_] = value;
      if (command_at_ < kBufferSize - 1) command_at_++;
      break;
    default:
      break;
  }
}

/** @brief Every bit looks at the state it finds */
void Uci::control(data_t value)
{
  const uint8_t before = state_;
  if ((value & kClearError) != 0) error_ = false;
  if ((value & kPush) != 0) {
    irq_on_ = (value & kIrq) != 0;
    if (before == kIdle) {
      state_ = kBusy;
      pushed_ = true;
      halt_ = (value & kHalt) != 0;
      post(false);
    } else {
      error_ = true;
    }
  }
  if ((value & kAccept) != 0 && (before & kLast) != 0) {
    irq_on_ = false;
    state_ = before & kBusy;
    if (before == kMore) {
      accepted_ = true;
      post(true);
    }
  }
  if ((value & kAbort) != 0) {
    abort_ = true;
    wait_ = Wait::Abort;
    since_ = bus_.cycles();
    if (job_out_) worker_->abort = true;
  }
  lines();
}

/** @brief Take over what has happened on the host */
void Uci::settle(void)
{
  if (US_LIKELY(wait_ == Wait::None)) return;
  if (bus_.cycles() - since_ < (wait_ == Wait::Abort ? kAbortCycles : kBusyCycles)) return;
  if (!reply_ready()) return;
  if (wait_ == Wait::Abort) idle();
  else finish();
  lines();
}

/** @brief Back to idle, reply and command buffer are dropped */
void Uci::idle(void)
{
  state_ = kIdle;
  pushed_ = accepted_ = abort_ = false;
  irq_on_ = halt_ = false;
  command_at_ = data_at_ = status_at_ = 0;
  wait_ = Wait::None;
  lines();
}

/** @brief Hand a reply to the C64 */
void Uci::finish(void)
{
  const bool command = pushed_;
  const UciReply & r = *reply_;

#if US_REU
  Reu * reu = bus_.reu();
  if (reu != nullptr && r.reu.size != 0) {
    const uint32_t size = reu->size_kb() << 10;
    if (r.reu_at < size) memcpy(reu->ram() + r.reu_at, r.reu.data.get(), std::min(r.reu.size, size - r.reu_at));
  }
#endif
  reply_->reu = UciBlock();
  if (command && no_reply_) { idle(); return; }

  data_len_ = std::min<size_t>(r.data.size(), kBufferSize);
  std::copy_n(r.data.begin(), data_len_, data_);
  status_len_ = std::min<size_t>(r.status.size(), kStatusSize - 1);
  std::copy_n(r.status.begin(), status_len_, status_);
  data_at_ = status_at_ = 0;
  if (command) command_at_ = 0;
  pushed_ = accepted_ = false;
  halt_ = false;
  state_ = r.last ? kLast : kMore;
  wait_ = Wait::None;
}

void Uci::reset(void)
{
  if (job_out_) worker_->abort = true;
  if (job_out_) {
    /* Files of a running command are its own until it ends */
    abort_ = true;
    wait_ = Wait::Abort;
    since_ = bus_.cycles();
    irq_on_ = halt_ = false;
    lines();
  } else {
    idle();
  }
  error_ = false;
}

void Uci::power_on(void)
{
  if (worker_->thread.joinable()) {
    const std::lock_guard<std::mutex> lk(worker_->lock);
    worker_->abort = true;
    worker_->job_waits = false;
    worker_->reset = true;
    worker_->wake.notify_all();
  } else {
    worker_->targets.reset();
  }
  job_out_ = false;
  error_ = no_reply_ = false;
  data_len_ = status_len_ = 0;
  budget_since_ = 0;
  budget_us_ = kWaitUs;
  idle();
}

bool Uci::cycle(void)
{
  settle();
  return halt_ && wait_ == Wait::Reply;
}

/* ---- host side ---------------------------------------------------------- */

/** @brief Pass a command, or a request for more of its reply, to the targets */
void Uci::post(bool more)
{
  UciJob job;
  job.more = more;
  if (!more) {
    job.bytes.assign(command_, command_ + command_at_);
    no_reply_ = command_at_ != 0 && (command_[0] & UciTargets::kNoReply) != 0;
    const SidConfig & sids = sid_.config();
    for (uint8_t i = 0; i < std::max<uint8_t>(sids.count, 1) && i < kMaxSids; i++) {
      if (sids.base[i] != 0) job.sids.push_back(sids.base[i]);
    }
    job.turbo = turbo_.config().mode != TurboMode::Off;
#if US_REU
    if (Reu * reu = bus_.reu()) {
      job.reu_size = reu->size_kb() << 10;
      uint32_t at = 0, size = 0;
      /* A program may write to it again while the file is saved */
      if (config_.write && uci_reu_range(job.bytes, job.reu_size, at, size) && job.reu.allocate(size)) {
        memcpy(job.reu.data.get(), reu->ram() + at, size);
      }
    }
#endif
  }
  wait_ = Wait::Reply;
  since_ = bus_.cycles();
  ++job_;

  if (!worker_->threaded) {
    *reply_ = UciReply();
    worker_->run(job, *reply_);
    return;
  }
  job_out_ = true;
  posted_ = Clock::now();
  const std::lock_guard<std::mutex> lk(worker_->lock);
  if (!worker_->thread.joinable()) worker_->thread = std::thread(UciWorker::work, worker_);
  worker_->job = std::move(job);
  worker_->job_number = job_;
  worker_->job_waits = true;
  worker_->abort = false;
  worker_->wake.notify_all();
}

/** @brief True with the reply in reply_, waits as long as budget lasts */
bool Uci::reply_ready(void)
{
  if (!job_out_) return true;
  UciWorker & w = *worker_;
  if (w.done.load(std::memory_order_acquire) != job_) {
    if (bus_.cycles() - budget_since_ >= kBudgetCycles) {
      budget_since_ = bus_.cycles();
      budget_us_ = kWaitUs;
      if (Clock::now() - posted_ >= std::chrono::milliseconds(config_.limit_ms + kGraceMs)) {
        /* The host hangs in a call. A command behind this one waits its turn */
        w.drop = true;
        *reply_ = UciReply();
        reply_->status = uci_err_text(UciErr::Timeout);
        job_out_ = false;
        return true;
      }
    }
    if (budget_us_ > 0) {
      const Clock::time_point start = Clock::now();
      std::unique_lock<std::mutex> lk(w.lock);
      w.finished.wait_for(lk, std::chrono::microseconds(budget_us_), [&]() { return w.done == job_; });
      budget_us_ -= std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
    }
    if (w.done.load(std::memory_order_acquire) != job_) return false;
  }
  const std::lock_guard<std::mutex> lk(w.lock);
  *reply_ = std::move(w.reply);
  w.reply = UciReply();
  job_out_ = false;
  return true;
}

} /* namespace usbsid */

#endif /* US_UCI */

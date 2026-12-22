/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_session_onboard.cpp
 * Onboard Session output against fake board with behaviour of firmware
 * player loop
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
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "machine.h"
#include "session.h"
#include "session_onboard.h"
#include "test_common.h"
#include "tests.h"
#if defined(US_TEST_HAVE_SOFTSID) && US_TEST_HAVE_SOFTSID
#include "session_tee.h"
#endif

using namespace usbsid;

namespace {

using Clock = std::chrono::steady_clock;

/* Fake player loop period */
constexpr int kTickMs = 20;

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

/**
 * @brief Firmware side of fake: flags are taken once per tick, PAUSE is
 *        toggle, STOP is ignored while not playing, play time freezes when
 *        stopped and reaching max play time cancels pending load
 */
struct Board {
  std::mutex lock;

  /* Behaviour, set before play */
  bool present = true;
  int has_player = 1;
  int sids = -1;            /* configured SIDs, -1 unreadable */
  bool lost = false;
  bool mute_time = false;   /* play time requests fail */
  bool never_starts = false;
  int boot_ms = 0;          /* load blocks player loop this long */
  double speed = 1.0;       /* board time per wall time */

  /* Player state */
  bool init = false, start = false, stop = false, prev = false;
  bool playing = false, is_sid = true;
  uint32_t playtime = 0, max_ms = 300000;
  double song_ms = 0.0;
  int song = 0, songs = 3, default_song = 1;
  uint8_t load_arg = 0;
  Clock::time_point ticked = Clock::now();
  Clock::time_point booted;
  bool booting = false;

  std::vector<std::string> log;
  std::vector<uint8_t> file;

  /** @brief Run player loop up to current time (lock held) */
  void run(void)
  {
    const Clock::time_point now = Clock::now();
    while (now - ticked >= std::chrono::milliseconds(kTickMs)) {
      ticked += std::chrono::milliseconds(kTickMs);
      tick();
    }
  }

  /** @brief End of frame in progress, then head of following loop */
  void tick(void)
  {
    if (playing) {
      song_ms += kTickMs * speed;
      playtime = static_cast<uint32_t>(song_ms);
      if (prev) playing = false;
      if (playtime >= max_ms) {
        stop = true;
        init = start = false;
        max_ms = 300000;
      }
    }
    if (booting) {
      if (ticked < booted) return;
      booting = false;
      start = !never_starts;
    } else if (init) {
      init = start = playing = false;
      song = (load_arg == 0) ? default_song : load_arg + 1;
      song_ms = 0.0;
      booting = true;
      booted = ticked + std::chrono::milliseconds(boot_ms);
      return;
    }
    if (start) { start = false; playing = true; }
    if (stop) { stop = false; playing = false; }
    if (!playing && prev) {
      prev = false;
      song = (song <= 1) ? songs : song - 1;
      song_ms = 0.0;
      playing = true;
    }
  }

  void note(const std::string & what) { log.push_back(what); }

  /* Test side helpers */
  bool is_playing(void) { std::lock_guard<std::mutex> lk(lock); run(); return playing; }
  bool is_booting(void) { std::lock_guard<std::mutex> lk(lock); run(); return booting; }
  int current_song(void) { std::lock_guard<std::mutex> lk(lock); run(); return song; }
  uint32_t time(void) { std::lock_guard<std::mutex> lk(lock); run(); return playtime; }
  int count(const std::string & what)
  {
    std::lock_guard<std::mutex> lk(lock);
    int n = 0;
    for (const std::string & e : log) if (e.compare(0, what.size(), what) == 0) n++;
    return n;
  }
  /** @brief Entries joined by spaces */
  std::string text(void)
  {
    std::lock_guard<std::mutex> lk(lock);
    std::string s;
    for (const std::string & e : log) { s += e; s += ' '; }
    return s;
  }
  void clear(void) { std::lock_guard<std::mutex> lk(lock); log.clear(); }
  template <typename F> void set(F && f) { std::lock_guard<std::mutex> lk(lock); run(); f(*this); }
};

class FakeDevice final : public OnboardDevice
{
  public:
    explicit FakeDevice(std::shared_ptr<Board> board) : b_(std::move(board)) {}

    bool open(void) override
    {
      std::lock_guard<std::mutex> lk(b_->lock);
      b_->note("open");
      return b_->present;
    }
    void close(void) override { std::lock_guard<std::mutex> lk(b_->lock); b_->note("close"); }
    bool lost(void) override { std::lock_guard<std::mutex> lk(b_->lock); return b_->lost; }
    int has_player(void) override { std::lock_guard<std::mutex> lk(b_->lock); return b_->has_player; }
    int sid_count(void) override { std::lock_guard<std::mutex> lk(b_->lock); return b_->sids; }

    bool upload(const data_t * bytes, size_t len, bool is_sid) override
    {
      std::lock_guard<std::mutex> lk(b_->lock);
      b_->run();
      b_->note(is_sid ? "upload:sid" : "upload:prg");
      b_->file.assign(bytes, bytes + len);
      b_->is_sid = is_sid;
      b_->playtime = 0;
      b_->max_ms = 300000;
      return !b_->lost;
    }
    bool set_playtime(uint32_t ms) override
    {
      return send("playtime:" + std::to_string(ms), [ms](Board & b) { b.max_ms = ms; });
    }
    bool load(uint8_t arg) override
    {
      return send("load:" + std::to_string(arg), [arg](Board & b) {
        b.init = true;
        b.load_arg = arg;
      });
    }
    bool command(OnboardCommand cmd) override
    {
      switch (cmd) {
        case OnboardCommand::Start:
          return send("start", [](Board & b) { if (b.init) b.start = true; });
        case OnboardCommand::Stop:
          return send("stop", [](Board & b) {
            if (b.playing) { b.max_ms = 300000; b.stop = true; }
            b.init = b.start = false;
          });
        case OnboardCommand::Pause:
          return send("pause", [](Board & b) { b.playing = !b.playing; });
        case OnboardCommand::Prev:
          return send("prev", [](Board & b) { b.prev = true; });
      }
      return false;
    }
    bool mute(uint8_t chip, uint8_t voice, bool muted) override
    {
      return send("mute:" + std::to_string(chip) + ":" + std::to_string(voice) + ":" +
                  (muted ? "1" : "0"), [](Board &) {});
    }
    bool ffwd(bool on) override { return send(on ? "ffwd:1" : "ffwd:0", [](Board &) {}); }

    long play_time(void) override
    {
      std::lock_guard<std::mutex> lk(b_->lock);
      b_->run();
      if (b_->mute_time || b_->lost) return -1;
      return static_cast<long>(b_->playtime);
    }

  private:
    bool send(const std::string & what, const std::function<void(Board &)> & apply)
    {
      std::lock_guard<std::mutex> lk(b_->lock);
      b_->run();
      if (b_->lost) return false;
      b_->note(what);
      apply(*b_);
      return true;
    }

    std::shared_ptr<Board> b_;
};

/** @brief Short intervals for the tests */
OnboardTiming test_timing(void)
{
  OnboardTiming t;
  t.poll_ms = 40;
  t.settle_ms = 60;
  t.start_ms = 700;
  t.start_boot_ms = 2000;
  return t;
}

/** @brief Session on fake board */
struct Rig {
  std::shared_ptr<Board> board = std::make_shared<Board>();
  Session session;
  OnboardSessionSink * sink = nullptr;

  explicit Rig(uint32_t song_ms = 0)
  {
    sink = new OnboardSessionSink(std::make_unique<FakeDevice>(board), test_timing());
    session.set_sink(std::unique_ptr<SessionSink>(sink));
    length(song_ms);
  }
  void length(uint32_t song_ms)
  {
    SessionOptions o;
    o.default_song_ms = song_ms;
    session.set_options(o);
  }
  bool wait(const std::function<bool(const SessionStatus &)> & done, int timeout_ms = 4000)
  {
    for (int t = 0; t < timeout_ms; t += 5) {
      if (done(session.status())) return true;
      sleep_ms(5);
    }
    return done(session.status());
  }
  /** @brief Wait until song time passes ms */
  bool wait_elapsed(uint32_t ms)
  {
    return wait([ms](const SessionStatus & s) { return s.elapsed_ms >= ms; });
  }
};

bool until(const std::function<bool(void)> & done, int timeout_ms = 3000)
{
  for (int t = 0; t < timeout_ms; t += 5) {
    if (done()) return true;
    sleep_ms(5);
  }
  return done();
}

/** @brief Three song PSID, start_song 1 to 3 */
std::vector<data_t> tune_with_start(uint8_t start_song)
{
  std::vector<data_t> f(0x7c, 0);
  memcpy(f.data(), "PSID", 4);
  f[0x05] = 2;
  f[0x07] = 0x7c;
  f[0x08] = 0x10;                   /* load $1000 */
  f[0x0a] = 0x10;                   /* init $1000 */
  f[0x0c] = 0x10; f[0x0d] = 0x06;   /* play $1006 */
  f[0x0f] = 3;
  f[0x11] = start_song;
  const data_t code[] = {
    0xa9, 0x0f, 0x8d, 0x18, 0xd4, 0x60,  /* lda #15, sta $d418, rts */
    0xee, 0x01, 0xd4, 0x60,              /* inc $d401, rts */
  };
  f.insert(f.end(), code, code + sizeof(code));
  return f;
}

/** @brief PRG at $c000 looping on itself */
std::vector<data_t> loop_prg(void)
{
  return { 0x00, 0xc0, 0x4c, 0x00, 0xc0 };
}

bool start(Rig & r, const std::vector<data_t> & file, uint16_t song = 0)
{
  return r.session.load(file.data(), file.size(), song) && r.session.play();
}

int test_probe(void)
{
  auto probe = [](bool present, int has, bool mute_time, std::string * error) {
    auto board = std::make_shared<Board>();
    board->present = present;
    board->has_player = has;
    board->mute_time = mute_time;
    OnboardSessionSink sink(std::make_unique<FakeDevice>(board), test_timing());
    const OnboardSupport s = sink.probe();
    *error = sink.error();
    return s;
  };
  std::string e;
  US_CHECK(probe(true, 1, false, &e) == OnboardSupport::Ready && e.empty(), "player found");
  US_CHECK(probe(true, 0, false, &e) == OnboardSupport::NoPlayer && !e.empty(), "no player");
  US_CHECK(probe(true, -1, false, &e) == OnboardSupport::Ready, "play time answers");
  US_CHECK(probe(true, -1, true, &e) == OnboardSupport::NoPlayer, "play time silent");
  US_CHECK(probe(false, 1, false, &e) == OnboardSupport::NoBoard && !e.empty(), "no board");

  Rig r;
  r.board->has_player = 0;
  const std::vector<data_t> tune = tune_with_start(1);
  US_CHECK(!start(r, tune), "does not play without a player");
  US_CHECK(r.session.status().failed, "and reports it");
  US_CHECK_EQ_U(r.board->count("stop"), 0, "board untouched");
  return 0;
}

int test_start_and_follow(void)
{
  Rig r;
  r.board->speed = 0.5;
  US_CHECK(start(r, tune_with_start(1)), "plays");
  US_CHECK(r.wait_elapsed(200), "time advances");
  sleep_ms(300);
  const uint32_t elapsed = r.session.status().elapsed_ms;
  const uint32_t board = r.board->time();
  US_CHECK(elapsed <= board + 120 && board <= elapsed + 120,
           "session follows a slow board: %u vs %u", elapsed, board);
  const std::string log = r.board->text();
  const std::string order = "stop upload:sid playtime:4294967295 load:0 start mute:0:0:0 ";
  US_CHECK(log.find(order) != std::string::npos, "command order: %s", log.c_str());

  r.session.seek(100000);
  sleep_ms(80);
  US_CHECK(!r.session.status().seeking, "no seek");
  US_CHECK(r.session.status().elapsed_ms < 5000, "no jump");

  r.session.stop();
  US_CHECK(until([&r] { return !r.board->is_playing() && r.board->count("stop") >= 2; }),
           "stop silences the board");

  US_CHECK(r.session.play(), "plays again");
  US_CHECK(r.wait_elapsed(100), "and advances");
  US_CHECK_EQ_U(r.board->count("upload"), 2, "with a fresh upload");
  return 0;
}

int test_pause_then_stop(void)
{
  Rig r;
  US_CHECK(start(r, tune_with_start(1)), "plays");
  US_CHECK(r.wait_elapsed(100), "running");

  r.session.pause(true);
  US_CHECK(until([&r] { return !r.board->is_playing(); }), "board paused");
  const uint32_t held = r.board->time();
  const uint32_t shown = r.session.status().elapsed_ms;
  sleep_ms(200);
  US_CHECK_EQ_U(r.board->time(), held, "board time frozen");
  US_CHECK_EQ_U(r.session.status().elapsed_ms, shown, "session time frozen");

  r.session.pause(false);
  US_CHECK(until([&r] { return r.board->is_playing(); }), "board resumes");
  US_CHECK(r.wait_elapsed(shown + 100), "session resumes");

  r.session.pause(true);
  US_CHECK(until([&r] { return !r.board->is_playing(); }), "paused again");
  r.board->clear();
  r.session.stop();
  US_CHECK(until([&r] { return r.board->count("stop") > 0; }), "stop sent");
  sleep_ms(100);
  const std::string log = r.board->text();
  US_CHECK(log.find("pause stop") == 0, "unpause before STOP: %s", log.c_str());
  US_CHECK(!r.board->is_playing(), "board stopped");
  return 0;
}

int test_song_one_of_later_default(void)
{
  Rig r;
  r.board->default_song = 3;
  US_CHECK(start(r, tune_with_start(3), 1), "plays song 1");
  US_CHECK(until([&r] { return r.board->current_song() == 1 && r.board->is_playing(); }),
           "board on song 1: %d", r.board->current_song());
  const std::string log = r.board->text();
  US_CHECK(log.find("load:1 start prev ") != std::string::npos, "via PREV: %s", log.c_str());
  US_CHECK(r.wait_elapsed(100), "time advances");
  return 0;
}

int test_long_to_short_song(void)
{
  Rig r(60000);
  US_CHECK(start(r, tune_with_start(1)), "plays");
  US_CHECK(r.wait_elapsed(600), "well into song 1");
  r.board->set([](Board & b) { b.boot_ms = 300; }); /* old time stays visible */
  r.length(400);
  const uint32_t old = r.board->time();
  r.session.next_subtune();
  US_CHECK(r.wait([](const SessionStatus & s) { return s.song == 2; }), "song 2");
  uint32_t most = 0;
  /* Read session before board: sample counts only while old time is visible */
  US_CHECK(until([&r, &most, old] {
    const uint32_t shown = r.session.status().elapsed_ms;
    if (r.board->time() < old) return true;
    most = std::max(most, shown);
    return false;
  }), "board drops the old play time");
  US_CHECK(most < 100, "old play time does not run the new song: %u", most);
  US_CHECK(until([&r] { return r.board->current_song() == 2 && r.board->is_playing(); }),
           "board plays the short song");
  US_CHECK_EQ_U(r.board->count("upload"), 1, "no new upload");
  return 0;
}

int test_auto_advance(void)
{
  Rig r(300);
  const Clock::time_point t0 = Clock::now();
  US_CHECK(start(r, tune_with_start(1)), "plays");
  US_CHECK(r.wait([](const SessionStatus & s) { return s.ended; }, 6000), "all songs end");
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0);
  US_CHECK(took.count() >= 850, "paced by the board: %lld ms",
           static_cast<long long>(took.count()));
  US_CHECK_EQ_U(r.session.status().song, 3, "on the last song");
  US_CHECK_EQ_U(r.board->count("load:"), 3, "one load a song");
  US_CHECK_EQ_U(r.board->count("upload"), 1, "one upload");
  US_CHECK_EQ_U(r.board->count("playtime:3300"), 2, "slack while songs follow");
  US_CHECK_EQ_U(r.board->count("playtime:300"), 1, "exact on the last");
  US_CHECK(until([&r] { return !r.board->is_playing(); }), "board stopped");

  r.session.select_song(1);
  US_CHECK(r.wait([](const SessionStatus & s) { return s.song == 1 && s.elapsed_ms >= 100; }),
           "a song plays after the end");
  return 0;
}

int test_mutes(void)
{
  Rig r;
  r.session.set_mute(1, 2, true);
  US_CHECK(start(r, tune_with_start(1)), "plays");
  US_CHECK(until([&r] { return r.board->count("mute:1:2:1") == 1; }), "kept mute sent");
  r.session.set_mute(2, 0, true);
  r.session.set_mute(5, 1, true);
  US_CHECK(until([&r] { return r.board->count("mute:2:0:1") == 1; }), "chip mute");
  US_CHECK(r.wait_elapsed(100), "running");
  US_CHECK_EQ_U(r.board->count("mute:5"), 0, "board has four chips");
  r.board->clear();
  r.session.next_subtune();
  US_CHECK(until([&r] { return r.board->count("mute:2:0:1") == 1; }), "sent again");
  const std::string log = r.board->text();
  US_CHECK(log.find("mute:0:0:0 mute:1:2:1 mute:2:0:1 ") != std::string::npos,
           "after the load: %s", log.c_str());
  r.session.set_mute(1, 2, false);
  US_CHECK(until([&r] { return r.board->count("mute:1:2:0") == 1; }), "unmute");
  return 0;
}

int test_failures(void)
{
  auto run = [](const std::function<void(Board &)> & before,
                const std::function<void(Board &)> & during, const char * expect) {
    Rig r;
    r.board->set(before);
    US_CHECK(start(r, tune_with_start(1)), "plays");
    if (during) {
      US_CHECK(r.wait_elapsed(100), "running");
      r.board->set(during);
    }
    US_CHECK(r.wait([](const SessionStatus & s) { return s.failed; }), "fails: %s", expect);
    US_CHECK(r.sink->error().find(expect) != std::string::npos, "error \"%s\" for %s",
             r.sink->error().c_str(), expect);
    r.board->set([](Board & b) { b.lost = b.mute_time = b.never_starts = false; });
    US_CHECK(r.session.play(), "opens again");
    US_CHECK(r.wait_elapsed(100), "and plays");
  };
  run([](Board &) {}, [](Board & b) { b.lost = true; }, "lost contact");
  run([](Board & b) { b.mute_time = true; }, nullptr, "lost contact");
  run([](Board & b) { b.never_starts = true; }, nullptr, "did not start");
  return 0;
}

/** @brief Board silent from load on: fails, no STOP after load */
int test_silent_start(void)
{
  Rig r;
  r.board->mute_time = true;
  US_CHECK(start(r, tune_with_start(1)), "plays");
  US_CHECK(r.wait([](const SessionStatus & s) { return s.failed; }), "fails");
  sleep_ms(100); /* failure is published before any command of it */
  US_CHECK_EQ_U(r.board->count("stop"), 1, "no STOP on lost contact");
  return 0;
}

/** @brief Play time requests fail for 10 s of board time, scaled to test poll */
int test_missed_polls(void)
{
  const int outage_ms =
    static_cast<int>(10000 * test_timing().poll_ms / OnboardTiming().poll_ms);
  Rig r;
  US_CHECK(start(r, tune_with_start(1)), "plays");
  US_CHECK(r.wait_elapsed(100), "running");
  r.board->clear();
  const uint32_t before = r.session.status().elapsed_ms;
  r.board->set([](Board & b) { b.mute_time = true; b.speed = 1.5; }); /* outruns free clock */
  sleep_ms(outage_ms);
  const uint32_t during = r.session.status().elapsed_ms;
  US_CHECK(during >= before + outage_ms / 2, "clock runs on: %u after %u", during, before);
  US_CHECK(!r.session.status().failed, "not failed during outage");

  auto follows = [&r] {
    const uint32_t elapsed = r.session.status().elapsed_ms;
    const uint32_t board = r.board->time();
    return elapsed <= board + 120 && board <= elapsed + 120;
  };
  r.board->set([](Board & b) { b.mute_time = false; b.speed = 1.0; });
  US_CHECK(until(follows), "catches up: %u vs %u",
           r.session.status().elapsed_ms, r.board->time());
  r.board->set([](Board & b) { b.speed = 0.5; });
  sleep_ms(600);
  US_CHECK(follows(), "follows board again: %u vs %u",
           r.session.status().elapsed_ms, r.board->time());
  US_CHECK_EQ_U(r.board->count("stop"), 0, "no STOP sent");
  US_CHECK(!r.session.status().failed && r.sink->error().empty(), "session not failed");
  US_CHECK(r.board->is_playing(), "board still plays");
  return 0;
}

int test_prg(void)
{
  US_NEEDS_STOCK_ROMS("session_onboard prg");
  Rig r;
  r.board->boot_ms = 900; /* beyond start_ms, inside start_boot_ms */
  US_CHECK(start(r, loop_prg()), "plays a program");
  sleep_ms(400);
  US_CHECK(r.session.status().elapsed_ms < 100, "waits for the boot");
  US_CHECK(r.wait_elapsed(200), "then advances");
  US_CHECK_EQ_U(r.board->count("upload:prg"), 1, "as program");
  US_CHECK_EQ_U(r.board->count("load:0"), 1, "from its start");
  r.session.pause(true);
  US_CHECK(until([&r] { return !r.board->is_playing(); }), "pauses");
  r.session.pause(false);
  US_CHECK(until([&r] { return r.board->is_playing(); }), "resumes");

  r.session.stop();
  US_CHECK(until([&r] { return !r.board->is_playing(); }), "stops");
  r.board->clear();
  US_CHECK(r.session.play(), "plays again");
  US_CHECK(until([&r] { return r.board->is_booting(); }), "boots");
  r.session.stop();
  US_CHECK(until([&r] { return r.board->count("stop") == 2; }), "stop during boot");
  sleep_ms(1200);
  US_CHECK(!r.board->is_playing(), "stays stopped after the boot");
  return 0;
}

/** @brief Program takes SID count and bases of board, unreadable count keeps settings */
int test_prg_board_sids(void)
{
  const std::vector<data_t> prg = loop_prg();
  for (const int sids : { 1, 3, 4, -1, 0, 5 }) {
    auto board = std::make_shared<Board>();
    board->sids = sids;
    OnboardSessionSink sink(std::make_unique<FakeDevice>(board), test_timing());
    Machine machine;
    US_CHECK(sink.attach(machine), "attaches");
    SidConfig & config = machine.sid().config();
    config.count = 2;
    config.base[0] = 0xd400;
    config.base[1] = 0xde00;
    sink.set_file(prg.data(), prg.size(), false);
    US_CHECK(sink.prepare(machine, nullptr), "prepares");
    if (sids >= 1 && sids <= 4) {
      US_CHECK_EQ_U(config.count, sids, "board count");
      for (int i = 0; i < kMaxSids; i++) {
        US_CHECK_EQ_U(config.base[i], (i < sids) ? 0xd400 + i * 0x20 : 0, "board base");
      }
    } else {
      US_CHECK(config.count == 2, "count kept with %d", sids);
      US_CHECK(config.base[1] == 0xde00, "base kept with %d", sids);
    }
    sink.detach(machine);
  }

  Rig r;
  r.board->sids = 4;
  US_CHECK(start(r, tune_with_start(1)), "plays a tune");
  US_CHECK_EQ_U(r.session.status().sid_count, 1, "tune keeps own count");
  return 0;
}

/** @brief Board count replaces app setting of a played program */
int test_prg_session_sids(void)
{
  US_NEEDS_STOCK_ROMS("session_onboard prg sids");
  Rig r;
  r.board->sids = 3;
  SessionOptions o;
  o.prg_sids = 1;
  r.session.set_options(o);
  US_CHECK(start(r, loop_prg()), "plays a program");
  US_CHECK_EQ_U(r.session.status().sid_count, 3, "board count");
  return 0;
}

int test_detach(void)
{
  auto board = std::make_shared<Board>();
  {
    Session s;
    s.set_sink(std::make_unique<OnboardSessionSink>(std::make_unique<FakeDevice>(board),
                                                    test_timing()));
    const std::vector<data_t> tune = tune_with_start(1);
    s.load(tune.data(), tune.size());
    US_CHECK(s.play(), "plays");
    US_CHECK(until([&board] { return board->is_playing(); }), "board plays");
    sleep_ms(100);
    s.pause(true);
    US_CHECK(until([&board] { return !board->is_playing(); }), "paused");
  }
  const std::string log = board->text();
  const size_t at = log.find("ffwd:0 ");
  US_CHECK(at != std::string::npos && log.find("stop close ", at) != std::string::npos,
           "ffwd off, STOP, close: %s", log.c_str());
  US_CHECK(!board->is_playing(), "board stopped");

  auto idle = std::make_shared<Board>();
  { OnboardSessionSink sink(std::make_unique<FakeDevice>(idle), test_timing()); sink.probe(); }
  US_CHECK_EQ_STR(idle->text().c_str(), "open close ", "a probe leaves the board alone");
  return 0;
}

int test_too_large(void)
{
  auto board = std::make_shared<Board>();
  OnboardSessionSink sink(std::make_unique<FakeDevice>(board), test_timing());
  const std::vector<data_t> big(kOnboardMaxFileBytes + 1, 0);
  Machine machine;
  sink.set_file(big.data(), big.size(), false);
  US_CHECK(!sink.prepare(machine, nullptr), "refused");
  US_CHECK(sink.error().find("too large") != std::string::npos, "with a reason");
  return 0;
}

#if defined(US_TEST_HAVE_SOFTSID) && US_TEST_HAVE_SOFTSID
int test_through_tee(void)
{
  auto board = std::make_shared<Board>();
  Session s;
  auto real = std::make_unique<OnboardSessionSink>(std::make_unique<FakeDevice>(board),
                                                   test_timing());
  auto tee = std::make_unique<ScopeTeeSink>(std::move(real));
  ScopeTeeSink * scope = tee.get();
  US_CHECK(!tee->can_seek(), "no seek through the tee");
  s.set_sink(std::move(tee));
  scope->set_scope(true);
  const std::vector<data_t> tune = tune_with_start(1);
  s.load(tune.data(), tune.size());
  US_CHECK(s.play(), "plays");
  US_CHECK(until([&s] { return s.status().elapsed_ms >= 200; }), "advances");
  US_CHECK(until([scope] { return scope->fan_out().shadow_writes() > 0; }), "scope is fed");
  s.set_mute(1, 1, true);
  US_CHECK(until([&board] { return board->count("mute:1:1:1") == 1; }), "mute forwarded");
  s.pause(true);
  US_CHECK(until([&board] { return !board->is_playing(); }), "pause forwarded");
  s.stop();
  US_CHECK(until([&board] { return board->count("stop") == 2; }), "stop forwarded");
  return 0;
}
#endif

} /* namespace */

int us_test_session_onboard(void)
{
  US_TEST_BEGIN("session_onboard");
  test_probe();
  test_start_and_follow();
  test_pause_then_stop();
  test_song_one_of_later_default();
  test_long_to_short_song();
  test_auto_advance();
  test_mutes();
  test_failures();
  test_silent_start();
  test_missed_polls();
  test_prg();
  test_prg_board_sids();
  test_prg_session_sids();
  test_detach();
  test_too_large();
#if defined(US_TEST_HAVE_SOFTSID) && US_TEST_HAVE_SOFTSID
  test_through_tee();
#endif
  US_TEST_END("session_onboard");
}

US_TEST_MAIN(us_test_session_onboard)

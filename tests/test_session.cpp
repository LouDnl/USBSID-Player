/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_session.cpp
 * The playback session: engine thread, commands, song lengths, pacing.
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
#include <initializer_list>
#include <thread>
#include <vector>

#include "load_meter.h"
#include "session.h"
#include "session_audio.h"  /* inline model choice only, no audio device */
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

/**
 * @brief Build a three song PSID, init sets the volume, play bumps a register, return the file bytes
 */
std::vector<data_t> three_song_tune(void)
{
  std::vector<data_t> f(0x7c, 0);
  memcpy(f.data(), "PSID", 4);
  f[0x05] = 2;                      /* version 2 */
  f[0x07] = 0x7c;                   /* data offset */
  f[0x08] = 0x10; f[0x09] = 0x00;   /* load $1000 */
  f[0x0a] = 0x10; f[0x0b] = 0x00;   /* init $1000 */
  f[0x0c] = 0x10; f[0x0d] = 0x06;   /* play $1006 */
  f[0x0f] = 3;                      /* three songs */
  f[0x11] = 1;                      /* start with the first */
  memcpy(&f[0x16], "Session test", 12);
  const data_t code[] = {
    0xa9, 0x0f, 0x8d, 0x18, 0xd4, 0x60,  /* $1000 lda #15, sta $d418, rts */
    0xee, 0x01, 0xd4, 0x60,              /* $1006 inc $d401, rts */
  };
  f.insert(f.end(), code, code + sizeof(code));
  return f;
}

/**
 * @brief Poll the status until a condition holds or time runs out, return true when it held in time
 */
bool wait_for(Session & s, std::function<bool(const SessionStatus &)> done,
              int timeout_ms = 5000)
{
  for (int t = 0; t < timeout_ms; t += 5) {
    if (done(s.status())) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return done(s.status());
}

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

int test_refusals(void)
{
  Session s;
  US_CHECK(!s.play(), "nothing loaded, nothing plays");
  const data_t junk[] = { 'P', 'S', 'I', 'D', 0, 0 };
  US_CHECK(!s.load(junk, sizeof(junk)), "a truncated header is refused");
  US_CHECK(s.status().failed && s.status().error[0] != 0, "with an error to show");

  const std::vector<data_t> tune = three_song_tune();
  US_CHECK(s.load(tune.data(), tune.size()), "the test tune loads");
  US_CHECK(!s.status().failed, "and clears the error");
  US_CHECK(!s.play(), "but without an output it does not play");
  US_CHECK_EQ_STR(s.tune().name, "Session test", "the tune is readable before play");
  return 0;
}

int test_song_end_and_advance(void)
{
  Session s;
  NullSessionSink * sink = new NullSessionSink(false);
  s.set_sink(std::unique_ptr<SessionSink>(sink));
  SessionOptions o;
  o.default_song_ms = 200;
  s.set_options(o);

  const std::vector<data_t> tune = three_song_tune();
  US_CHECK(s.load(tune.data(), tune.size()), "loads");
  US_CHECK(s.play(), "plays");
  US_CHECK(wait_for(s, [](const SessionStatus & st) { return st.ended; }),
           "unpaced, all three 200 ms songs play out");
  const SessionStatus st = s.status();
  US_CHECK_EQ_U(st.song, 3u, "ending on the last song");
  US_CHECK(!st.playing, "and no longer playing");
  US_CHECK(sink->writes() > 20, "the play routine wrote: %u", sink->writes());

  s.stop();
  US_CHECK(!s.status().playing, "stopped");
  return 0;
}

int test_paced_controls(void)
{
  Session s;
  s.set_sink(std::unique_ptr<SessionSink>(new NullSessionSink(true)));
  SessionOptions o;
  o.default_song_ms = 0;  /* forever */
  s.set_options(o);

  const std::vector<data_t> tune = three_song_tune();
  s.load(tune.data(), tune.size());
  US_CHECK(s.play(), "plays paced");
  sleep_ms(400);
  SessionStatus st = s.status();
  /* 50.125 frames a second: 400 ms is 20 frames, wide margin for CI */
  US_CHECK(st.frames >= 12 && st.frames <= 30, "paced at about 50 Hz: %llu frames",
           static_cast<unsigned long long>(st.frames));
  US_CHECK(st.length_ms == 0, "no length, plays until stopped");

  s.pause(true);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.paused; }, 1000), "pauses");
  const uint64_t held = s.status().frames;
  sleep_ms(150);
  US_CHECK_EQ_U(s.status().frames, held, "no frames while paused");
  s.pause(false);
  US_CHECK(wait_for(s, [held](const SessionStatus & x) { return x.frames > held + 2; }, 2000),
           "resumes");

  s.next_subtune();
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.song == 2; }, 1000),
           "next subtune");
  US_CHECK(s.status().elapsed_ms < 300, "with its clock from zero");
  s.previous_subtune();
  s.previous_subtune();
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.song == 3; }, 1000),
           "previous wraps to the last");
  s.select_song(1);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.song == 1; }, 1000),
           "select a song by number");

  s.seek(10000);
  US_CHECK(wait_for(s, [](const SessionStatus & x) {
             return !x.seeking && x.elapsed_ms >= 10000; }, 2000),
           "a ten second seek takes well under real time");

  s.set_mute(1, 2, true);
  s.set_mute(2, 0, true);
  US_CHECK(wait_for(s, [](const SessionStatus & x) {
             return x.voice_mute[0] == 0x02 && x.chip_mute == 0x02; }, 1000),
           "mutes are recorded");
  s.next_subtune();
  wait_for(s, [](const SessionStatus & x) { return x.song == 2; }, 1000);
  US_CHECK(s.status().voice_mute[0] == 0x02, "and kept across subtunes");

  s.stop();
  US_CHECK(!s.status().playing, "stops");
  return 0;
}

/** @brief Burn CPU per write, run emulation slower than real time */
class SlowSidBackend final : public SidBackend
{
  public:
    void write(addr_t reg, data_t value, uint16_t cycles) override
    {
      (void)reg; (void)value; (void)cycles;
      const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
      while (std::chrono::steady_clock::now() < until) {}
    }
};

/** @brief Unpaced sink over SlowSidBackend, frame_done() never blocks */
class SlowSessionSink final : public SessionSink
{
  public:
    const char * name(void) const override { return "slow"; }
    SidBackend & backend(void) override { return backend_; }
    bool attach(Machine & machine) override
    {
      machine.set_sid_backend(backend_);
      return true;
    }
    bool prepare(Machine & machine, const SidFile * tune) override
    {
      (void)machine; (void)tune;
      return true;
    }
    bool frame_done(const std::atomic<bool> & stopping) override
    {
      (void)stopping;
      return true;
    }
    bool wall_clock(void) const override { return false; }

  private:
    SlowSidBackend backend_;
};

/** @brief Return milliseconds a call takes */
long long time_ms(const std::function<void(void)> & call)
{
  const auto t0 = std::chrono::steady_clock::now();
  call();
  return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() - t0).count();
}

int test_slow_emulation_controls(void)
{
  Session s;
  s.set_sink(std::unique_ptr<SessionSink>(new SlowSessionSink()));
  SessionOptions o;
  o.default_song_ms = 0;
  s.set_options(o);

  const std::vector<data_t> tune = three_song_tune();
  s.load(tune.data(), tune.size());
  US_CHECK(s.play(), "plays slower than real time");
  sleep_ms(100);

  long long worst = 0;
  for (int i = 0; i < 20; i++) {
    const long long ms = time_ms([&s](void) { (void)s.status(); });
    if (ms > worst) worst = ms;
    sleep_ms(5);
  }
  US_CHECK(worst < 250, "status stays responsive: worst %lld ms", worst);

  s.select_song(2);
  long long took = time_ms([&s](void) {
    wait_for(s, [](const SessionStatus & x) { return x.song == 2; }, 3000);
  });
  US_CHECK(s.status().song == 2 && took < 500, "song change taken: %lld ms", took);

  s.set_mute(1, 1, true);
  took = time_ms([&s](void) {
    wait_for(s, [](const SessionStatus & x) { return x.voice_mute[0] == 0x01; }, 3000);
  });
  US_CHECK(s.status().voice_mute[0] == 0x01 && took < 500, "mute taken: %lld ms", took);

  took = time_ms([&s](void) { s.stop(); });
  US_CHECK(!s.status().playing && took < 500, "stop taken: %lld ms", took);
  return 0;
}

int test_program_without_roms(void)
{
  Session s;
  s.set_sink(std::unique_ptr<SessionSink>(new NullSessionSink(false)));
  s.set_roms(nullptr, nullptr, nullptr);
  /* 10 SYS2061, then a loop writing the SID volume */
  const data_t prg[] = {
    0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x9e, 0x32, 0x30, 0x36, 0x31, 0x00, 0x00, 0x00,
    0xa9, 0x0f, 0x8d, 0x18, 0xd4, 0x4c, 0x0d, 0x08,
  };
  US_CHECK(s.load(prg, sizeof(prg)), "a program loads");
  US_CHECK(s.play(), "and starts on the stub KERNAL");
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.frames > 10; }, 2000), "runs");
  const SessionStatus st = s.status();
  US_CHECK(st.is_prg && st.length_ms == 0, "a program has no song length");
  s.stop();

  /* BASIC without a SYS line cannot start without ROMs, and says why */
  const data_t basic[] = {
    0x01, 0x08, 0x09, 0x08, 0x0a, 0x00, 0x99, 0x22, 0x41, 0x22, 0x00, 0x00, 0x00,
  };
  US_CHECK(s.load(basic, sizeof(basic)), "a BASIC program loads");
  US_CHECK(s.status().needs_roms, "flagged as needing ROMs");
  US_CHECK(!s.play(), "and does not start");
  US_CHECK(strstr(s.status().error, "ROM") != nullptr, "the error names the ROMs");
  return 0;
}

int test_soft_sid_model(void)
{
  const SidModel headers[] = {
    SidModel::Unknown, SidModel::Mos6581, SidModel::Mos8580, SidModel::Any,
  };
  for (const SidModel header : headers) {
    const SoftSidModel follow = (header == SidModel::Mos8580)
                              ? SoftSidModel::Csg8580 : SoftSidModel::Mos6581;
    US_CHECK(pick_soft_sid_model(SoftSidModelChoice::Auto, header) == follow,
             "auto picks 8580 for 8580 header only");
    US_CHECK(pick_soft_sid_model(SoftSidModelChoice::Mos6581, header) == SoftSidModel::Mos6581,
             "forced 6581 ignores header");
    US_CHECK(pick_soft_sid_model(SoftSidModelChoice::Csg8580, header) == SoftSidModel::Csg8580,
             "forced 8580 ignores header");
  }
  US_CHECK(AudioSinkOptions{}.model == SoftSidModelChoice::Auto, "auto is default");
  return 0;
}

} /* namespace */

/** @brief Scope ring window ends behind newest frame, gaps read 0 */
int test_scope_ring(void)
{
  ScopeRing ring;
  int16_t in[64];
  int16_t out[64];
  /* Two voices, frame n holds n and -n */
  const auto fill = [&in](int from, int frames) {
    for (int i = 0; i < frames; i++) {
      in[i * 2] = static_cast<int16_t>(from + i);
      in[i * 2 + 1] = static_cast<int16_t>(-(from + i));
    }
  };
  /* Compare first voice of each frame, check second mirrors it */
  const auto same = [&out](std::initializer_list<int> want) {
    size_t i = 0;
    for (const int w : want) {
      if (out[i * 2] != w || out[i * 2 + 1] != -w) return false;
      i++;
    }
    return true;
  };

  ring.configure(2, 8);
  fill(1, 6);
  ring.push(in, 6);
  ring.read(out, 4, 0);
  US_CHECK(same({ 3, 4, 5, 6 }), "newest frames");
  ring.read(out, 4, 2);
  US_CHECK(same({ 1, 2, 3, 4 }), "queued frames are not heard yet");
  ring.read(out, 4, 4);
  US_CHECK(same({ 0, 0, 1, 2 }), "before first frame reads 0");
  ring.read(out, 4, 20);
  US_CHECK(same({ 0, 0, 0, 0 }), "nothing heard yet");

  fill(7, 6);
  ring.push(in, 6);
  ring.read(out, 4, 0);
  US_CHECK(same({ 9, 10, 11, 12 }), "across wrap");
  ring.read(out, 6, 4);
  US_CHECK(same({ 0, 0, 5, 6, 7, 8 }), "overwritten frames read 0");
  ring.read(out, 4, 9);
  US_CHECK(same({ 0, 0, 0, 0 }), "window fully overwritten");

  ring.push(nullptr, 2);
  fill(20, 2);
  ring.push(in, 2);
  ring.read(out, 4, 0);
  US_CHECK(same({ 0, 0, 20, 21 }), "unrecorded frames drop history");
  ring.read(out, 2, 2);
  US_CHECK(same({ 0, 0 }), "count carries on");

  fill(30, 20);
  ring.push(in, 20);
  ring.read(out, 8, 0);
  US_CHECK(same({ 42, 43, 44, 45, 46, 47, 48, 49 }), "push longer than ring");

  ring.configure(2, 8);
  ring.read(out, 2, 0);
  US_CHECK(same({ 48, 49 }), "same size keeps history");
  ring.configure(2, 16);
  ring.read(out, 2, 0);
  US_CHECK(same({ 0, 0 }), "new size drops it");

  ring.release();
  US_CHECK_EQ_U(ring.voices(), 0u, "released");
  ring.push(in, 4);
  return 0;
}

/** @brief Load is work over audio, decays over audio time */
int test_load_meter(void)
{
  LoadMeter m;
  US_CHECK(m.percent() == 0.0f, "starts at 0");
  m.add(0.010, 0.0);
  US_CHECK(m.percent() == 0.0f, "work without audio gives no figure");
  m.add(0.0, 0.020);
  US_CHECK(m.percent() > 49.0f && m.percent() < 51.0f, "carried work counts: %f", m.percent());

  m.reset();
  for (int i = 0; i < 50; i++) m.add(0.005, 0.020);
  US_CHECK(m.percent() > 24.9f && m.percent() < 25.1f, "steady quarter: %f", m.percent());

  for (int i = 0; i < 50; i++) m.add(0.030, 0.020);
  US_CHECK(m.percent() > 100.0f && m.percent() < 150.0f, "one window later: %f", m.percent());
  for (int i = 0; i < 500; i++) m.add(0.030, 0.020);
  US_CHECK(m.percent() > 149.0f && m.percent() < 151.0f, "settles: %f", m.percent());

  m.reset();
  US_CHECK(m.percent() == 0.0f, "reset");
  return 0;
}

/** @brief Counts frame_begin() and frame_done(), both only from engine */
class FrameOrderSink final : public SessionSink
{
  public:
    const char * name(void) const override { return "order"; }
    SidBackend & backend(void) override { return null_.backend(); }
    bool attach(Machine & machine) override { return null_.attach(machine); }
    bool prepare(Machine & machine, const SidFile * tune) override
    {
      return null_.prepare(machine, tune);
    }
    void frame_begin(void) override { begun.fetch_add(1); open_ = true; }
    bool frame_done(const std::atomic<bool> & stopping) override
    {
      if (!open_) unpaired.fetch_add(1);
      open_ = false;
      done.fetch_add(1);
      return null_.frame_done(stopping);
    }
    bool wall_clock(void) const override { return false; }

    std::atomic<uint32_t> begun{ 0 }, done{ 0 }, unpaired{ 0 };

  private:
    NullSessionSink null_{ false };
    bool open_ = false;
};

/** @brief Every frame_done() follows frame_begin() */
int test_frame_begin(void)
{
  Session s;
  FrameOrderSink * sink = new FrameOrderSink();
  s.set_sink(std::unique_ptr<SessionSink>(sink));
  SessionOptions o;
  o.default_song_ms = 200;
  s.set_options(o);

  const std::vector<data_t> tune = three_song_tune();
  US_CHECK(s.load(tune.data(), tune.size()), "loads");
  US_CHECK(s.play(), "plays");
  US_CHECK(wait_for(s, [](const SessionStatus & st) { return st.ended; }), "plays out");
  s.stop();
  US_CHECK(sink->done.load() > 20, "frames ran");
  US_CHECK_EQ_U(sink->unpaired.load(), 0u, "no frame without begin");
  US_CHECK_EQ_U(sink->begun.load(), sink->done.load(), "one begin per frame");
  return 0;
}

int us_test_session(void)
{
  US_TEST_BEGIN("session");

  test_refusals();
  test_song_end_and_advance();
  test_paced_controls();
  test_slow_emulation_controls();
  test_program_without_roms();
  test_soft_sid_model();
  test_scope_ring();
  test_load_meter();
  test_frame_begin();

  US_TEST_END("session");
}

US_TEST_MAIN(us_test_session)

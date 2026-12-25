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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "input_state.h"
#include "load_meter.h"
#include "session.h"
#include "session_audio.h"  /* inline model choice only, no audio device */
#include "test_common.h"
#include "tests.h"
#include "vic_option.h"
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#include "vic_xrgb.h"
#endif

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

/* 10 SYS2061, reads the matrix row by row to $c000-$c007, with all rows high $dc00 to $c008
 * and $dc01 to $c009, counts NMIs in $c010. Interrupts off, KERNAL switched out */
const data_t kMatrixPrg[] = {
  0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x9e, 0x32, 0x30, 0x36, 0x31, 0x00,
  0x00, 0x00, 0x78, 0xa9, 0x35, 0x85, 0x01, 0xa9, 0x4b, 0x8d, 0xfa, 0xff,
  0xa9, 0x08, 0x8d, 0xfb, 0xff, 0xa9, 0xff, 0x8d, 0x02, 0xdc, 0xa9, 0x00,
  0x8d, 0x03, 0xdc, 0xa2, 0x07, 0xbd, 0x4f, 0x08, 0x8d, 0x00, 0xdc, 0xad,
  0x01, 0xdc, 0x9d, 0x00, 0xc0, 0xca, 0x10, 0xf1, 0xa9, 0xff, 0x8d, 0x00,
  0xdc, 0xad, 0x00, 0xdc, 0x8d, 0x08, 0xc0, 0xad, 0x01, 0xdc, 0x8d, 0x09,
  0xc0, 0x4c, 0x26, 0x08, 0xee, 0x10, 0xc0, 0x40, 0xfe, 0xfd, 0xfb, 0xf7,
  0xef, 0xdf, 0xbf, 0x7f,
};

/**
 * @brief Output that holds the engine after each frame, as a full audio ring does
 *
 * Copies $c000-$c01f and screen row 1, column 4 after each frame
 */
class GateSink final : public SessionSink
{
  public:
    const char * name(void) const override { return "gate"; }
    SidBackend & backend(void) override { return null_.backend(); }
    bool attach(Machine & machine) override { machine_ = &machine; return null_.attach(machine); }
    bool prepare(Machine & machine, const SidFile * tune) override
    {
      const std::lock_guard<std::mutex> lk(lock_);
      frames_ = allowed_ = 0;
      return null_.prepare(machine, tune);
    }
    bool frame_done(const std::atomic<bool> & stopping) override
    {
      std::unique_lock<std::mutex> lk(lock_);
      ++frames_;
      for (int i = 0; i < 32; i++) {
        mem_[i] = machine_->ram().dma_read(static_cast<addr_t>(0xc000 + i));
      }
      banner_ = machine_->ram().dma_read(0x042c);
      wake_.notify_all();
      while (!stopping && allowed_ < frames_) wake_.wait_for(lk, std::chrono::milliseconds(1));
      return true;
    }
    bool wall_clock(void) const override { return false; }

    /** @brief Let n frames run and wait until the engine is held again, false after 10 seconds */
    bool step(uint64_t n)
    {
      std::unique_lock<std::mutex> lk(lock_);
      allowed_ += n;
      wake_.notify_all();
      return wake_.wait_for(lk, std::chrono::seconds(10), [this] { return frames_ > allowed_; });
    }

    /** @brief Let n frames run without waiting, for a command that holds the engine */
    void release(uint64_t n)
    {
      const std::lock_guard<std::mutex> lk(lock_);
      allowed_ += n;
      wake_.notify_all();
    }

    data_t mem(int i)
    {
      const std::lock_guard<std::mutex> lk(lock_);
      return mem_[i];
    }

    /** @brief Screen code: first star of the BASIC banner, Y of READY. on a cleared screen */
    data_t banner(void)
    {
      const std::lock_guard<std::mutex> lk(lock_);
      return banner_;
    }

  private:
    NullSessionSink null_{ false };
    Machine * machine_ = nullptr;
    std::mutex lock_;
    std::condition_variable wake_;
    uint64_t frames_ = 0;
    uint64_t allowed_ = 0;
    data_t mem_[32] = { 0 };
    data_t banner_ = 0;
};

/** @brief Give a session a GateSink, returned pointer stays owned by it */
GateSink * gate(Session & s)
{
  GateSink * sink = new GateSink();
  s.set_sink(std::unique_ptr<SessionSink>(sink));
  return sink;
}

/** @brief Key of a character */
KeyPos key_of(char c)
{
  KeyPos key = { 0, 0, false };
  US_CHECK(key_for_char(c, key), "key for %c", c);
  return key;
}

/** @brief True when the matrix program saw key down */
bool sees(GateSink * g, KeyPos key) { return (g->mem(key.row) & (1 << key.col)) == 0; }

/** @brief Keys the matrix program saw down */
int keys_down(GateSink * g)
{
  int n = 0;
  for (int r = 0; r < 8; r++) {
    for (int c = 0; c < 8; c++) n += (g->mem(r) & (1 << c)) == 0;
  }
  return n;
}

int test_keys(void)
{
  Session s;
  GateSink * g = gate(s);
  s.set_roms(nullptr, nullptr, nullptr);
  US_CHECK(s.load(kMatrixPrg, sizeof(kMatrixPrg)), "matrix program loads");
  s.set_key(key_of('a'), true);
  US_CHECK(s.play() && g->step(2), "and runs");
  US_CHECK_EQ_U(keys_down(g), 0, "a key from before play() is not held");

  s.set_key(key_of('a'), true);
  US_CHECK(g->step(1), "one frame");
  US_CHECK(sees(g, key_of('a')) && keys_down(g) == 1, "held key arrives within a frame");
  g->step(5);
  US_CHECK(sees(g, key_of('a')), "and stays");
  s.set_key(key_of('a'), true);
  s.set_key(key_of('a'), false);
  g->step(1);
  US_CHECK_EQ_U(keys_down(g), 0, "released once after repeated presses");

  /* Two shifted keys, Shift stays until the last one is up */
  const KeyPos quote = key_of('"');
  const KeyPos hash = key_of('#');
  s.set_key(quote, true);
  s.set_key(hash, true);
  g->step(1);
  US_CHECK(sees(g, quote) && sees(g, hash) && sees(g, kKeyLShift), "two shifted keys and Shift");
  s.set_key(quote, false);
  g->step(1);
  US_CHECK(!sees(g, quote) && sees(g, hash) && sees(g, kKeyLShift), "Shift stays for the second");
  s.set_key(hash, false);
  g->step(1);
  US_CHECK_EQ_U(keys_down(g), 0, "all up with the second");

  /* Shift itself held along */
  s.set_key(kKeyLShift, true);
  s.set_key(quote, true);
  g->step(1);
  s.set_key(quote, false);
  g->step(1);
  US_CHECK(sees(g, kKeyLShift) && keys_down(g) == 1, "Shift held by itself stays");
  s.set_key(quote, true);
  s.set_key(kKeyLShift, false);
  g->step(1);
  US_CHECK(sees(g, kKeyLShift) && sees(g, quote), "Shift let go stays for a shifted key");
  s.set_key(quote, false);

  /* Cursor left and right are one matrix place */
  KeyPos left = kKeyCrsrRight;
  left.shift = true;
  s.set_key(kKeyCrsrRight, true);
  s.set_key(left, true);
  g->step(1);
  US_CHECK(sees(g, kKeyCrsrRight) && sees(g, kKeyLShift), "both cursor keys");
  s.set_key(left, false);
  g->step(1);
  US_CHECK(sees(g, kKeyCrsrRight) && !sees(g, kKeyLShift), "plain one stays, Shift goes");
  s.set_key(kKeyCrsrRight, false);

  /* Press and release between two frames */
  s.set_key(kKeySpace, true);
  s.set_key(kKeySpace, false);
  g->step(1);
  US_CHECK(sees(g, kKeySpace), "short press is seen");
  g->step(1);
  US_CHECK_EQ_U(keys_down(g), 0, "for one frame");

  s.set_key(key_of('a'), true);
  s.set_key(hash, true);
  s.set_joystick(1, kJoyUp);
  s.set_joystick(2, kJoyFire);
  g->step(1);
  US_CHECK(keys_down(g) > 3, "keys and joysticks");
  s.release_input();
  g->step(1);
  US_CHECK_EQ_U(keys_down(g), 0, "release all lets keys up");
  US_CHECK(g->mem(8) == 0xff && g->mem(9) == 0xff, "and joysticks");

  /* Engine held by its output, as with a full ring: callers return at once */
  const long long ms = time_ms([&s](void) {
    for (int i = 0; i < 100; i++) {
      s.set_key(kKeySpace, (i & 1) == 0);
      s.set_joystick(2, (i & 1) ? 0 : kJoyFire);
    }
  });
  US_CHECK(ms < 500, "200 calls with a blocked output: %lld ms", ms);

  /* Typed text and a held key share the matrix */
  g->step(2);
  s.set_key(key_of('a'), true);
  s.type_text("a");
  g->step(8);
  US_CHECK(sees(g, key_of('a')), "typing the held key does not let it go");

  /* Longer than the keyboard queue, dropped as a whole */
  s.type_text(std::string(50, 'b'));
  g->step(9);
  s.release_input();
  bool quiet = true;
  for (int i = 0; i < 12; i++) quiet = g->step(1) && keys_down(g) == 0 && quiet;
  US_CHECK(quiet, "release all drops text still to type");

  s.set_key(key_of('a'), true);
  g->step(1);
  s.stop();
  US_CHECK(s.play() && g->step(2), "plays again");
  US_CHECK_EQ_U(keys_down(g), 0, "stop() lets keys up");
  return 0;
}

int test_joystick_and_restore(void)
{
  Session s;
  GateSink * g = gate(s);
  s.set_roms(nullptr, nullptr, nullptr);
  s.load(kMatrixPrg, sizeof(kMatrixPrg));
  US_CHECK(s.play() && g->step(2), "matrix program runs");
  US_CHECK(g->mem(8) == 0xff && g->mem(9) == 0xff, "no joystick");

  const uint8_t bits[] = { kJoyUp, kJoyDown, kJoyLeft, kJoyRight, kJoyFire, kJoyFire | kJoyLeft };
  for (const uint8_t b : bits) {
    s.set_joystick(2, b);
    g->step(1);
    US_CHECK(g->mem(8) == static_cast<data_t>(~b) && g->mem(9) == 0xff, "port 2 at $dc00: %02x", b);
    s.set_joystick(2, 0);
    s.set_joystick(1, b);
    g->step(1);
    US_CHECK(g->mem(8) == 0xff && g->mem(9) == static_cast<data_t>(~b), "port 1 at $dc01: %02x", b);
    US_CHECK(g->mem(0) == static_cast<data_t>(~b) && g->mem(7) == static_cast<data_t>(~b),
             "port 1 shows in each matrix row");
    s.set_joystick(1, 0);
    g->step(1);
    US_CHECK(g->mem(8) == 0xff && g->mem(9) == 0xff, "centered");
  }

  s.set_joystick(2, kJoyLeft);
  s.set_joystick(2, kJoyRight);
  g->step(1);
  US_CHECK_EQ_U(g->mem(8), 0xff & ~kJoyRight, "short left before right is dropped");
  s.set_joystick(2, 0);
  s.set_joystick(2, kJoyFire);
  s.set_joystick(2, 0);
  g->step(1);
  US_CHECK_EQ_U(g->mem(8), 0xff & ~kJoyFire, "short fire is seen");
  g->step(1);
  US_CHECK_EQ_U(g->mem(8), 0xff, "for one frame");

  /* Joystick 2 pulls row 0 low: its keys appear with no row selected */
  s.set_joystick(2, kJoyUp);
  s.set_key(kKeyReturn, true);
  g->step(1);
  US_CHECK_EQ_U(g->mem(9), 0xff & ~0x02, "a key on a row held by joystick 2");
  s.release_input();
  g->step(1);

  US_CHECK_EQ_U(g->mem(0x10), 0, "no NMI up to this point");
  s.press_restore();
  g->step(1);
  US_CHECK_EQ_U(g->mem(0x10), 1, "RESTORE gives one NMI");
  g->step(3);
  US_CHECK_EQ_U(g->mem(0x10), 1, "and no more");
  s.press_restore();
  g->step(1);
  US_CHECK_EQ_U(g->mem(0x10), 2, "a second press works");
  s.stop();
  return 0;
}

/** @brief Three song tune naming a video standard, 0 none, 1 PAL, 2 NTSC */
std::vector<data_t> clocked_tune(int clock)
{
  std::vector<data_t> f = three_song_tune();
  f[0x77] = static_cast<data_t>(clock << 2);
  return f;
}

/** @brief Load and play bytes, return chip in use */
VideoModel chip_for(Session & s, const data_t * bytes, size_t len)
{
  US_CHECK(s.load(bytes, len) && s.play(), "plays");
  const SessionStatus st = s.status();
  US_CHECK_EQ_U(st.clock_hz, vic_timing(st.video_model).clock_hz, "clock of the chip");
  return st.video_model;
}

int test_vic_chip(void)
{
  Session s;
  s.set_sink(std::unique_ptr<SessionSink>(new NullSessionSink(true)));
  s.set_roms(nullptr, nullptr, nullptr);
  const std::vector<data_t> none = clocked_tune(0);
  const std::vector<data_t> pal = clocked_tune(1);
  const std::vector<data_t> ntsc = clocked_tune(2);
  const auto tune = [&s](const std::vector<data_t> & f) { return chip_for(s, f.data(), f.size()); };
  const auto program = [&s](void) { return chip_for(s, kMatrixPrg, sizeof(kMatrixPrg)); };

  US_CHECK(tune(none) == VideoModel::Pal6569, "default PAL chip");
  US_CHECK(tune(ntsc) == VideoModel::Ntsc6567R8, "default NTSC chip");
  US_CHECK(program() == VideoModel::Pal6569, "program on PAL");

  VideoModel chip = VideoModel::Count;
  US_CHECK(vic_chip_parse("8565", chip), "chip by name");
  s.set_vic_chip(chip);
  US_CHECK(s.status().video_model == VideoModel::Pal6569, "a playing file keeps its chip");
  US_CHECK(tune(none) == VideoModel::Pal8565, "chosen chip for a tune without standard");
  US_CHECK(tune(pal) == VideoModel::Pal8565, "and for a PAL tune");
  US_CHECK(tune(ntsc) == VideoModel::Ntsc6567R8, "an NTSC tune gets its default chip");
  US_CHECK(tune(pal) == VideoModel::Pal8565, "choice is back for a PAL tune");
  US_CHECK(program() == VideoModel::Pal8565, "and for a program");

  SessionOptions o;
  o.prg_video = 2;
  s.stop();
  s.set_options(o);
  US_CHECK(program() == VideoModel::Pal8565, "chip wins over the program clock option");
  s.set_vic_chip(VideoModel::Ntsc8562);
  US_CHECK(program() == VideoModel::Ntsc8562, "NTSC chip for a program");
  US_CHECK(tune(pal) == VideoModel::Pal6569, "a PAL tune gets its default chip");
  US_CHECK(tune(none) == VideoModel::Ntsc8562, "no standard, chosen chip");
  s.next_subtune();
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.song == 2; }, 1000), "song 2");
  US_CHECK(s.status().video_model == VideoModel::Ntsc8562, "kept across songs");

  s.set_vic_chip(VideoModel::Count);
  US_CHECK(program() == VideoModel::Ntsc6567R8, "program clock option counts again");
  US_CHECK(tune(none) == VideoModel::Pal6569, "default chip again");
  s.stop();
  return 0;
}

int test_basic_keys(void)
{
  US_NEEDS_STOCK_ROMS("session BASIC keys");
  /* 10 GETA$:IFA$=""THEN10
   * 20 POKE49152,ASC(A$):GOTO10 */
  const data_t prg[] = {
    0x01, 0x08, 0x13, 0x08, 0x0a, 0x00, 0xa1, 0x41, 0x24, 0x3a, 0x8b, 0x41,
    0x24, 0xb2, 0x22, 0x22, 0xa7, 0x31, 0x30, 0x00, 0x28, 0x08, 0x14, 0x00,
    0x97, 0x34, 0x39, 0x31, 0x35, 0x32, 0x2c, 0xc6, 0x28, 0x41, 0x24, 0x29,
    0x3a, 0x89, 0x31, 0x30, 0x00, 0x00, 0x00,
  };
  Session s;
  GateSink * g = gate(s);
  /* After a tune, with a key and joystick held to its end */
  const std::vector<data_t> tune = clocked_tune(2);
  s.load(tune.data(), tune.size());
  US_CHECK(s.play() && g->step(5), "tune plays");
  s.set_key(key_of('x'), true);
  s.set_joystick(1, kJoyFire);
  g->step(2);

  US_CHECK(s.load(prg, sizeof(prg)) && s.play() && g->step(10), "BASIC program runs after a tune");
  const SessionStatus st = s.status();
  US_CHECK(st.is_prg && st.song == 0 && st.songs == 0 && st.length_ms == 0, "nothing of the tune left");
  US_CHECK(st.sid_count == 2 && st.video_model == VideoModel::Pal6569, "own SIDs and chip");
  const data_t before = g->mem(0);

  s.set_key(key_of('a'), true);
  g->step(6);
  US_CHECK(before != 'A', "no key of the tune arrives: %02x", before);
  US_CHECK_EQ_U(g->mem(0), 'A', "KERNAL reads a held key");
  s.set_key(key_of('a'), false);
  g->step(6);
  s.set_key(key_of('"'), true);
  g->step(6);
  US_CHECK_EQ_U(g->mem(0), '"', "and a shifted one");
  s.set_key(key_of('"'), false);
  g->step(6);

  /* Stop program, type a line longer than the keyboard queue */
  s.set_key(kKeyRunStop, true);
  g->step(10);
  s.set_key(kKeyRunStop, false);
  g->step(6);
  s.type_text("poke49152,1+1+1+1+1+1+1+1+1+1+1+1");
  s.type_text("+1+1+1+1+1\n");
  g->step(60 * 4);
  US_CHECK_EQ_U(g->mem(0), 17, "a long line is typed in full");

  /* RUN/STOP with RESTORE clears the screen through KERNAL NMI code. Pressed twice: one that
   * lands inside a keyboard scan misses RUN/STOP, as on a C64 */
  US_CHECK_EQ_U(g->banner(), 0x2a, "BASIC banner on screen");
  s.set_key(kKeyRunStop, true);
  g->step(4);
  s.press_restore();
  g->step(1);
  s.press_restore();
  g->step(20);
  US_CHECK_EQ_U(g->banner(), 0x19, "READY. takes its place on a cleared screen");
  s.release_input();
  g->step(4);
  s.type_text("poke49152,2\n");
  g->step(80);
  US_CHECK_EQ_U(g->mem(0), 2, "BASIC answers after RUN/STOP and RESTORE");
  s.stop();
  return 0;
}

/** @brief A paused BASIC program keeps running after resume, RUN/STOP is not typed */
int test_program_pause(void)
{
  US_NEEDS_STOCK_ROMS("session program pause");
  /* 10 POKE49152,(PEEK(49152)+1)AND255:GOTO10 */
  const data_t prg[] = {
    0x01, 0x08, 0x21, 0x08, 0x0a, 0x00, 0x97, 0x34, 0x39, 0x31, 0x35, 0x32,
    0x2c, 0x28, 0xc2, 0x28, 0x34, 0x39, 0x31, 0x35, 0x32, 0x29, 0xaa, 0x31,
    0x29, 0xaf, 0x32, 0x35, 0x35, 0x3a, 0x89, 0x31, 0x30, 0x00, 0x00, 0x00,
  };
  Session s;
  GateSink * g = gate(s);
  US_CHECK(s.load(prg, sizeof(prg)) && s.play() && g->step(20), "BASIC loop runs");

  s.pause(true);
  g->release(1);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.paused; }, 1000), "pauses");
  s.pause(false);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return !x.paused; }, 1000), "resumes");
  g->step(10);
  const data_t before = g->mem(0);
  g->step(3);
  US_CHECK(g->mem(0) != before, "loop still counts: %02x", before);
  s.stop();
  return 0;
}

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
/* 10 SYS2061, INC $D020 without end: each frame looks different */
const data_t kBarsPrg[] = {
  0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x9e, 0x32, 0x30, 0x36, 0x31, 0x00, 0x00, 0x00,
  0x78, 0xee, 0x20, 0xd0, 0x4c, 0x0e, 0x08,
};
constexpr size_t kPixels = static_cast<size_t>(kVicFrameW) * kVicFrameH;

/** @brief Tune with a border color that counts play calls */
std::vector<data_t> border_tune(void)
{
  std::vector<data_t> f = three_song_tune();
  f[f.size() - 1] = 0xee; /* inc $d020, rts for the last rts */
  for (const data_t b : { 0x20, 0xd0, 0x60 }) f.push_back(b);
  return f;
}

/** @brief Machine on its own, playing a file as Session does */
struct Reference {
  Machine machine;
  Player player{ machine };
  RomStore roms;
  Reference(const data_t * bytes, size_t len, VideoModel model)
  {
    roms.set(nullptr, nullptr, nullptr);
    machine.mmu().roms = roms.roms();
    machine.set_video_model(model);
    vic_line_capture(machine, true);
    const bool ok = (bytes[0] == 'P') ? player.load_sid(bytes, len) && player.init_tune(0)
                                      : player.load_prg(bytes, len) && player.init_prg();
    US_CHECK(ok, "reference runs");
  }
};

/** @brief True when every pixel is black */
bool all_black(const std::vector<uint8_t> & f)
{
  return std::all_of(f.begin(), f.end(), [](uint8_t c) { return c == 0; });
}

int test_picture(void)
{
  Session s;
  GateSink * g = gate(s);
  s.set_roms(nullptr, nullptr, nullptr);
  s.set_picture(true);
  std::vector<uint8_t> f(kPixels, 0xee);
  uint64_t count = 0;
  US_CHECK(!s.picture(f.data(), count) && count == 0 && f[0] == 0xee, "no picture before play");

  for (const VideoModel model : { VideoModel::Pal6569, VideoModel::Pal8565, VideoModel::Ntsc8562 }) {
    s.set_vic_chip(model);
    US_CHECK(s.load(kBarsPrg, sizeof(kBarsPrg)) && s.play(), "bars play");
    Reference ref(kBarsPrg, sizeof(kBarsPrg), model);
    US_CHECK(g->step(3), "runs");
    ref.player.run_frames(4);
    US_CHECK(s.picture(f.data(), count), "picture arrives");
    US_CHECK(f == vic_render(ref.machine), "equal to a machine of its own after 4 frames");
    const std::vector<uint8_t> first = f;
    US_CHECK(!s.picture(f.data(), count), "only once");
    const uint64_t at = count;
    g->step(1);
    ref.player.run_frames(1);
    US_CHECK(s.picture(f.data(), count) && count == at + 1, "one per frame");
    US_CHECK(f == vic_render(ref.machine) && f != first, "frame 5");
    g->step(10);
    ref.player.run_frames(10);
    US_CHECK(s.picture(f.data(), count) && count == at + 11, "latest one wins");
    US_CHECK(f == vic_render(ref.machine), "frame 15");
  }

  /* Last picture stays over pause and stop, load blanks it */
  const std::vector<uint8_t> last = f;
  s.pause(true);
  g->step(1);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.paused; }, 1000), "pauses");
  uint64_t fresh = 0;
  f.assign(kPixels, 0xee);
  US_CHECK(s.picture(f.data(), fresh) && fresh == count && f == last, "paused, last picture stays");
  s.stop();
  US_CHECK(!s.picture(f.data(), count), "no other one after stop");
  const std::vector<data_t> tune = border_tune();
  s.set_vic_chip(VideoModel::Count);
  s.load(tune.data(), tune.size());
  US_CHECK(s.picture(f.data(), count) && all_black(f), "black after load");
  US_CHECK(!s.picture(f.data(), count), "once");

  /* A seek hands over its last frame, the engine runs one more after it */
  US_CHECK(s.play() && g->step(5), "tune plays");
  US_CHECK(s.picture(f.data(), count) && !all_black(f), "with a picture");
  const uint64_t at = count;
  s.seek(4000);
  g->step(1);
  US_CHECK(s.status().elapsed_ms >= 4000, "seek done");
  US_CHECK(s.picture(f.data(), count) && count == at + 2, "one picture for the seek: %llu",
           static_cast<unsigned long long>(count - at));
  Reference ref(tune.data(), tune.size(), VideoModel::Pal6569);
  ref.player.run_frames(static_cast<uint32_t>(s.status().frames));
  US_CHECK(f == vic_render(ref.machine), "same as without a seek");
  s.stop();
  return 0;
}

int test_picture_off(void)
{
  Session s;
  GateSink * g = gate(s);
  s.set_roms(nullptr, nullptr, nullptr);
  std::vector<uint8_t> f(kPixels, 0xee);
  uint64_t count = 0;
  s.load(kBarsPrg, sizeof(kBarsPrg));
  US_CHECK(s.play() && g->step(5), "plays without picture");
  US_CHECK(!s.picture(f.data(), count) && count == 0 && f[0] == 0xee, "none by default");
  s.set_picture(true);
  g->step(3);
  US_CHECK(s.picture(f.data(), count) && !all_black(f), "comes while playing");
  s.set_picture(false);
  US_CHECK(s.picture(f.data(), count) && all_black(f), "black when switched off");
  g->step(3);
  US_CHECK(!s.picture(f.data(), count), "and none after that");
  s.stop();
  return 0;
}

int test_xrgb(void)
{
  uint32_t table[16];
  vic_xrgb_table(table);
  for (uint8_t c = 0; c < 16; c++) {
    const uint8_t * rgb = c64_color_rgb(c);
    US_CHECK(((table[c] >> 16) & 0xff) == rgb[0] && ((table[c] >> 8) & 0xff) == rgb[1] &&
             (table[c] & 0xff) == rgb[2], "color %u", c);
  }
  std::vector<uint8_t> f(kPixels);
  for (size_t i = 0; i < f.size(); i++) f[i] = static_cast<uint8_t>((i * 7 + i / 384) & 0x0f);
  const size_t stride = kVicFrameW + 5;
  std::vector<uint32_t> out(stride * kVicFrameH, 0x12345678u);
  vic_frame_xrgb(f.data(), table, out.data(), stride * 4);
  bool same = true;
  bool gap = true;
  for (size_t y = 0; y < static_cast<size_t>(kVicFrameH); y++) {
    for (size_t x = 0; x < stride; x++) {
      const uint32_t p = out[y * stride + x];
      if (x < static_cast<size_t>(kVicFrameW)) same = same && p == table[f[y * kVicFrameW + x]];
      else gap = gap && p == 0x12345678u;
    }
  }
  US_CHECK(same, "each pixel from the table");
  US_CHECK(gap, "bytes between rows untouched");
  return 0;
}
#endif

/** @brief Load, play, pause, seek and stop while another thread reads and sends input */
int test_frontend_thread(void)
{
  Session s;
  s.set_sink(std::unique_ptr<SessionSink>(new NullSessionSink(false)));
  s.set_roms(nullptr, nullptr, nullptr);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  s.set_picture(true);
#endif
  std::atomic<bool> done{ false };
  std::atomic<uint32_t> pictures{ 0 };
  std::atomic<uint32_t> bad{ 0 };
  std::thread front([&](void) {
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    std::vector<uint8_t> f(kPixels);
    std::vector<uint32_t> out(kPixels);
    uint32_t table[16];
    uint64_t count = 0;
#endif
    for (int i = 0; !done; i++) {
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      const uint64_t old = count;
      if (s.picture(f.data(), count)) {
        if (count <= old) bad.fetch_add(1);
        for (const uint8_t c : f) if (c > 15) { bad.fetch_add(1); break; }
        c64_palette_chip((i & 1) ? VideoModel::Pal8565 : VideoModel::Count);
        vic_xrgb_table(table);
        vic_frame_xrgb(f.data(), table, out.data(), static_cast<size_t>(kVicFrameW) * 4);
        pictures.fetch_add(1);
      }
#endif
      s.set_key(kKeySpace, (i & 1) == 0);
      s.set_joystick(static_cast<uint8_t>(1 + (i & 1)), static_cast<uint8_t>(i & 0x1f));
      if (i % 16 == 0) s.press_restore();
      if (i % 32 == 0) s.type_text("a\"b");
      if (i % 64 == 0) s.release_input();
      if (s.status().failed) bad.fetch_add(1);
      std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    c64_palette_chip(VideoModel::Count);
#endif
  });

  const std::vector<data_t> tune = three_song_tune();
  for (int i = 0; i < 24; i++) {
    const bool program = (i & 1) != 0;
    s.set_vic_chip((i % 3 == 0) ? VideoModel::Ntsc8562 : VideoModel::Count);
    US_CHECK(program ? s.load(kMatrixPrg, sizeof(kMatrixPrg)) : s.load(tune.data(), tune.size()), "loads");
    US_CHECK(s.play(), "plays");
    sleep_ms(8);
    if (i % 4 == 0) s.seek(3000);
    s.pause(true);
    s.pause(false);
    sleep_ms(8);
    if (i % 5 != 0) s.stop();
  }
  s.stop();
  done = true;
  front.join();
  US_CHECK_EQ_U(bad.load(), 0, "every picture whole and in order, no failure");
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  US_CHECK(pictures.load() > 10, "pictures seen: %u", pictures.load());
#endif
  return 0;
}

/** @brief Options and mutes still queued when stop() ends the engine are kept */
int test_stop_keeps_settings(void)
{
  const std::vector<data_t> tune = three_song_tune();
  Session s;
  GateSink * g = gate(s);
  SessionOptions o;
  o.default_song_ms = 0;
  s.set_options(o);
  US_CHECK(s.load(tune.data(), tune.size()) && s.play() && g->step(5), "tune plays");

  /* Engine is held in frame_done(): calls stay queued until stop() */
  o.default_song_ms = 1234;
  s.set_options(o);
  s.set_mute(1, 1, true);
  s.set_mute(2, 0, true);
  s.set_mute(1, 3, true);
  s.set_mute(1, 3, false);
  s.stop();

  const SessionStatus st = s.status();
  US_CHECK(!st.playing, "stopped");
  US_CHECK_EQ_U(st.length_ms, 1234u, "queued option is applied");
  US_CHECK_EQ_U(st.voice_mute[0], 0x01u, "queued voice mutes are applied in order");
  US_CHECK_EQ_U(st.chip_mute, 0x02u, "queued chip mute is applied");

  /* load() stops first: a mute queued right before it counts */
  US_CHECK(s.play() && g->step(5), "plays again");
  s.set_mute(1, 2, true);
  US_CHECK(s.load(tune.data(), tune.size()), "loads while playing");
  US_CHECK_EQ_U(s.status().voice_mute[0], 0x03u, "mute before load() is applied");
  return 0;
}

/** @brief Counts restores and takes the writes of a seek */
class SeekSink final : public SessionSink
{
  public:
    const char * name(void) const override { return "seek"; }
    SidBackend & backend(void) override { return null_.backend(); }
    SidBackend * seek_backend(void) override { return &quiet_; }
    bool attach(Machine & machine) override { return null_.attach(machine); }
    bool prepare(Machine & machine, const SidFile * tune) override { return null_.prepare(machine, tune); }
    bool frame_done(const std::atomic<bool> & stopping) override
    {
      (void)stopping;
      sleep_ms(2);
      return true;
    }
    bool wall_clock(void) const override { return false; }
    void restore(Machine & machine) override { (void)machine; restores.fetch_add(1); }

    std::atomic<int> restores{ 0 };
    /** @brief Writes of a seek, read after stop() */
    uint32_t seek_writes(void) const { return quiet_.writes; }

  private:
    NullSessionSink null_{ false };
    NullSidBackend quiet_;
};

int test_pause_during_seek(void)
{
  const std::vector<data_t> tune = three_song_tune();
  Session s;
  SeekSink * sink = new SeekSink();
  s.set_sink(std::unique_ptr<SessionSink>(sink));
  SessionOptions o;
  o.default_song_ms = 0;
  s.set_options(o);
  US_CHECK(s.load(tune.data(), tune.size()) && s.play(), "plays");

  s.seek(3600000);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.seeking; }), "seeks");
  s.pause(true);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return x.paused; }), "paused in a seek");
  s.pause(false);
  US_CHECK(wait_for(s, [](const SessionStatus & x) { return !x.paused; }), "resumed in a seek");
  US_CHECK(s.status().seeking && sink->restores.load() == 0, "a seek restores at its end only");
  s.stop();
  US_CHECK(sink->seek_writes() > 0, "seek writes go to backend of sink");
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
  test_keys();
  test_joystick_and_restore();
  test_vic_chip();
  test_basic_keys();
  test_program_pause();
  test_stop_keeps_settings();
  test_pause_during_seek();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  test_picture();
  test_picture_off();
  test_xrgb();
#endif
  test_frontend_thread();

  US_TEST_END("session");
}

US_TEST_MAIN(us_test_session)

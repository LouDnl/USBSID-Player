/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_scope_tee.cpp
 * Scope tee: null audio device, muted audio sink, shadow beside a real output.
 * No hardware, the real output is a recording mock.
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
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "audio_out.h"
#include "machine.h"
#include "session.h"
#include "session_audio.h"
#include "session_tee.h"
#include "sid_residfp.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

/** @brief Records what reaches a backend, answers every read with 0x42 */
class RecBackend final : public SidBackend
{
  public:
    struct Write { addr_t reg; data_t value; uint16_t cycles; };

    RecBackend(void) { set_backend_type(SidBackendType::USB); }

    void write(addr_t reg, data_t value, uint16_t cycles) override
    {
      log.push_back({ reg, value, cycles });
    }
    data_t read(addr_t reg, uint16_t cycles) override
    {
      (void)reg; (void)cycles;
      ++reads;
      return 0x42;
    }
    void note_read(addr_t reg, data_t value, uint16_t cycles) override
    {
      (void)reg; (void)value; (void)cycles;
      ++note_reads;
    }
    void wait(uint16_t cycles) override { waited += cycles; }
    void flush(void) override { ++flushes; }
    void reset(void) override { ++resets; }

    std::vector<Write> log;
    unsigned reads = 0;
    unsigned note_reads = 0;
    unsigned flushes = 0;
    unsigned resets = 0;
    uint64_t waited = 0;
};

/** @brief Output that behaves like a board: access cost 1, no idle time, wall clock */
class MockSink final : public SessionSink
{
  public:
    const char * name(void) const override { return "mock"; }
    SidBackend & backend(void) override { return be; }
    bool attach(Machine & machine) override
    {
      ++attaches;
      machine.sid().config().access_overhead = 1;
      machine.sid().config().render_idle = false;
      machine.set_sid_backend(be);
      return attach_ok;
    }
    bool prepare(Machine & machine, const SidFile * tune) override
    {
      (void)machine; (void)tune;
      ++prepares;
      return true;
    }
    void frame_begin(void) override { ++begins; }
    bool frame_done(const std::atomic<bool> & stopping) override
    {
      (void)stopping;
      ++dones;
      return true;
    }
    bool wall_clock(void) const override { return paced; }
    bool lags_audio(void) const override { return lags; }
    void silence(Machine & machine) override { (void)machine; ++silences; }
    void restore(Machine & machine) override { (void)machine; ++restores; }
    void detach(Machine & machine) override { (void)machine; ++detaches; }
    uint64_t underruns(void) const override { return 7; }
    uint64_t clipped(void) const override { return 9; }

    RecBackend be;
    bool paced = true;
    bool lags = true;
    bool attach_ok = true;
    unsigned attaches = 0, prepares = 0, begins = 0, dones = 0;
    unsigned silences = 0, restores = 0, detaches = 0;
};

/** @brief One chip tune, 6581 */
SidFile one_chip_tune(void)
{
  SidFile t;
  t.sid_count = 1;
  return t;
}

/** @brief Voice 1 sawtooth at full volume through the machine, as a tune would */
void play_voice1(Machine & m)
{
  m.sid().io_write(0xd418, 0x0f);
  m.sid().io_write(0xd400, 0x00);
  m.sid().io_write(0xd401, 0x20);
  m.sid().io_write(0xd405, 0x00);
  m.sid().io_write(0xd406, 0xf0);
  m.sid().io_write(0xd404, 0x21);
}

/** @brief Let time pass on the machine bus without running the CPU */
void advance(Machine & m, cycle_t cycles)
{
  m.bus().cycles(m.bus().cycles() + cycles);
}

/** @brief Largest minus smallest value of one voice, 0 for a flat line */
int32_t span(const std::vector<int16_t> & v, size_t from, size_t step, size_t count)
{
  int32_t lo = v[from], hi = v[from];
  for (size_t i = 0; i < count; i++) {
    const int16_t x = v[from + i * step];
    if (x < lo) lo = x;
    if (x > hi) hi = x;
  }
  return hi - lo;
}

int test_null_audio_out(void)
{
  AudioOut a;
  US_CHECK(!a.open_null(0, 1), "a zero rate is refused");
  US_CHECK(!a.open_null(48000, 3), "three channels are refused");
  US_CHECK(a.open_null(44100, 2), "the null device opens");
  US_CHECK(a.is_open() && a.is_null(), "open and null");
  US_CHECK_EQ_U(a.rate(), 44100u, "rate is as asked");
  US_CHECK_EQ_U(a.channels(), 2u, "channels as asked");
  const int16_t s[4096] = { 0 };
  US_CHECK_EQ_U(a.push(s, 4096), 4096u, "push takes everything");
  US_CHECK_EQ_U(a.push(s, 4096), 4096u, "and again, never full");
  US_CHECK_EQ_U(a.queued(), 0u, "nothing queued");
  US_CHECK(a.space() > 1000000u, "plenty of room");
  std::this_thread::sleep_for(std::chrono::milliseconds(AudioOut::kStallMs + 100));
  US_CHECK(!a.stalled(), "no callbacks, never stalled");
  a.close();
  US_CHECK(!a.is_open() && !a.is_null(), "closed");
  US_CHECK(a.stalled(), "a closed device is stalled");
  return 0;
}

int test_muted_audio_sink(void)
{
  Machine m;
  AudioSinkOptions o = ScopeTeeSink::default_shadow_options();
  AudioSessionSink sink(o);
  sink.set_scope(true);
  US_CHECK(sink.attach(m), "a muted sink attaches without a device");
  const SidFile tune = one_chip_tune();
  US_CHECK(sink.prepare(m, &tune), "prepares");
  US_CHECK(!sink.wall_clock(), "muted never paces on the wall clock");

  /* One second of idle time, more than any ring, must not wait */
  const std::atomic<bool> stopping{ false };
  m.sid().io_write(0xd418, 0x0f);
  for (int i = 0; i < 16; i++) sink.backend().wait(0xffff);
  const auto t0 = std::chrono::steady_clock::now();
  US_CHECK(sink.frame_done(stopping), "frame done");
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() - t0).count();
  US_CHECK(ms < 400, "no waiting on a ring: %lld ms", static_cast<long long>(ms));
  US_CHECK_EQ_U(sink.underruns(), 0u, "no underruns");

  std::vector<int16_t> out(2048 * 3);
  const ScopeWindow w = sink.read_scope(out.data(), 2048, out.size());
  US_CHECK_EQ_U(w.voices, 3u, "three voices for one chip");
  US_CHECK_EQ_U(w.frames, 2048u, "scope frames came out");
  US_CHECK_EQ_U(w.channels, 1u, "mono mix");
  return 0;
}

int test_tee_inactive(void)
{
  Machine m;
  MockSink * mock = new MockSink();
  ScopeTeeSink tee{ std::unique_ptr<SessionSink>(mock) };
  const SidFile tune = one_chip_tune();

  US_CHECK(tee.attach(m), "attach");
  US_CHECK(tee.prepare(m, &tune), "prepare");
  US_CHECK(&m.sid().backend() == &tee.backend(), "machine writes to the fan-out");
  US_CHECK(&tee.backend() != &mock->be, "which is not the real backend");
  US_CHECK_EQ_U(m.sid().config().access_overhead, 1u, "access cost of the real output kept");
  US_CHECK(!m.sid().config().render_idle, "idle time stays off for the real output");
  US_CHECK(tee.backend().get_backend_type() == SidBackend::SidBackendType::USB,
           "backend type follows the real one");
  US_CHECK(!tee.backend().read_v3_backend() && tee.backend().read_v3_virtual(),
           "voice 3 reads are answered as for the real one");
  US_CHECK_EQ_U(mock->attaches, 1u, "real attach ran once");
  US_CHECK_EQ_U(mock->prepares, 1u, "real prepare ran once");

  play_voice1(m);
  for (int i = 0; i < 50; i++) m.sid().io_write(0xd402, static_cast<data_t>(i));
  tee.frame_begin();
  tee.frame_done(std::atomic<bool>{ false });
  US_CHECK_EQ_U(mock->be.log.size(), 56u, "real got every write");
  US_CHECK_EQ_U(tee.fan_out().shadow_writes(), 0u, "shadow got none");
  US_CHECK_EQ_U(tee.fan_out().shadow_cycles(), 0u, "and no time");
  US_CHECK(!tee.shadow_active(), "shadow is off");
  US_CHECK(!tee.scope(), "scope is off");
  US_CHECK(tee.load() == 0.0f, "no synthesis load");
  int16_t out[96];
  const ScopeWindow w = tee.read_scope(out, 32, 96);
  US_CHECK_EQ_U(w.frames, 0u, "no scope frames");
  US_CHECK(!tee.fm_used(), "no FM");
  US_CHECK_EQ_U(mock->begins, 1u, "frame_begin delegated");
  US_CHECK_EQ_U(mock->dones, 1u, "frame_done delegated");
  return 0;
}

int test_tee_activation(void)
{
  Machine m;
  MockSink * mock = new MockSink();
  ScopeTeeSink tee{ std::unique_ptr<SessionSink>(mock) };
  const SidFile tune = one_chip_tune();
  tee.attach(m);
  tee.prepare(m, &tune);

  /* Song is under way, scope is off */
  play_voice1(m);
  advance(m, 5000);
  m.sid().io_write(0xd402, 0x10);
  const size_t before = mock->be.log.size();
  US_CHECK_EQ_U(tee.fan_out().shadow_writes(), 0u, "nothing forwarded while off");

  tee.set_scope(true);
  US_CHECK(tee.scope(), "scope asked for");
  US_CHECK(!tee.shadow_active(), "engine has not picked it up yet");
  tee.frame_begin();
  US_CHECK(tee.shadow_active(), "frame_begin starts the shadow");

  /* One frame of time, one write inside it */
  advance(m, 9000);
  m.sid().io_write(0xd402, 0x20);
  advance(m, 10000);
  tee.frame_done(std::atomic<bool>{ false });
  US_CHECK_EQ_U(mock->be.log.size(), before + 1, "real still gets every write");
  US_CHECK_EQ_U(tee.fan_out().shadow_writes(), 1u, "shadow gets writes after the start");
  US_CHECK(tee.fan_out().shadow_cycles() >= 19000u, "and the idle time up to the frame end: %llu",
           static_cast<unsigned long long>(tee.fan_out().shadow_cycles()));

  /* The voice was started before the shadow, replay must have carried it */
  std::vector<int16_t> out(1024 * 3);
  const ScopeWindow w = tee.read_scope(out.data(), 1024, out.size());
  US_CHECK_EQ_U(w.voices, 3u, "voices");
  US_CHECK_EQ_U(w.frames, 1024u, "frames");
  /* Last 512 frames only, the first of the window have no history */
  US_CHECK(span(out, 512 * 3, 3, 512) > 1000, "voice 1 sounds, registers were replayed: %d",
           static_cast<int>(span(out, 512 * 3, 3, 512)));
  US_CHECK_EQ_U(span(out, 512 * 3 + 1, 3, 512), 0u, "voice 2 is a flat line");

  /* Reads only reach the real backend, nothing synthesised answers */
  US_CHECK_EQ_U(tee.backend().read(0x1b, 3), 0x42u, "read answered by real");
  tee.backend().note_read(0x1b, 0x42, 3);
  US_CHECK_EQ_U(mock->be.reads, 1u, "one read on real");
  US_CHECK_EQ_U(mock->be.note_reads, 1u, "one note on real");

  /* Wait, flush and reset pass to both */
  const uint64_t cycles = tee.fan_out().shadow_cycles();
  tee.backend().wait(100);
  US_CHECK_EQ_U(mock->be.waited, 100u, "wait on real");
  US_CHECK_EQ_U(tee.fan_out().shadow_cycles(), cycles + 100u, "wait on shadow");
  tee.backend().flush();
  US_CHECK_EQ_U(mock->be.flushes, 1u, "flush on real");

  /* The access cost taken off for the board is given back */
  m.sid().io_write(0xd403, 0x00);
  const uint64_t c1 = tee.fan_out().shadow_cycles();
  advance(m, 40);
  m.sid().io_write(0xd403, 0x01);
  US_CHECK_EQ_U(mock->be.log.back().cycles, 39u, "real got its delta with the cost off");
  US_CHECK_EQ_U(tee.fan_out().shadow_cycles(), c1 + 40u, "shadow got the whole gap");

  tee.set_scope(false);
  tee.frame_begin();
  US_CHECK(!tee.shadow_active(), "off again at the following frame");
  const uint64_t w1 = tee.fan_out().shadow_writes();
  m.sid().io_write(0xd402, 0x30);
  US_CHECK_EQ_U(tee.fan_out().shadow_writes(), w1, "nothing forwarded once off");
  US_CHECK_EQ_U(tee.read_scope(out.data(), 64, out.size()).frames, 0u, "scope reads empty");

  /* Back on later, replay again */
  tee.set_scope(true);
  tee.frame_begin();
  US_CHECK(tee.shadow_active(), "on again");
  tee.backend().reset();
  US_CHECK_EQ_U(mock->be.resets, 1u, "reset on real");

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  /* A tap starts the shadow, unless told to leave it alone */
  struct Tap final : SessionTap {
    void frame(const SessionFrame &) override {}
  } tap;
  tee.set_scope(false);
  tee.set_audio_tap(&tap);
  tee.frame_begin();
  US_CHECK(tee.shadow_active(), "tap starts the shadow");
  tee.set_audio_tap(nullptr);
  tee.frame_begin();
  US_CHECK(!tee.shadow_active(), "and lets it go");
  tee.set_tap_audio(false);
  tee.set_audio_tap(&tap);
  tee.frame_begin();
  US_CHECK(!tee.shadow_active(), "tap without audio leaves the shadow off");
#endif
  return 0;
}

/** @brief Shadow time follows machine time, idle time counts once */
int test_tee_time(void)
{
  Machine m;
  MockSink * mock = new MockSink();
  ScopeTeeSink tee{ std::unique_ptr<SessionSink>(mock) };
  const SidFile tune = one_chip_tune();
  tee.attach(m);
  tee.prepare(m, &tune);
  advance(m, 100);
  m.sid().io_write(0xd418, 0x0f);
  advance(m, 7000);
  tee.set_scope(true);
  tee.frame_begin();
  uint64_t machine = 0;
  const auto run = [&](uint32_t cycles) {
    advance(m, cycles);
    machine += cycles;
  };
  for (int f = 0; f < 200; f++) {
    tee.frame_begin();
    /* Writes in most frames, long silences, some reads */
    run(4000);
    if (f % 50 < 30) m.sid().io_write(0xd402, static_cast<data_t>(f));
    run(6000);
    if (f % 7 == 0) m.sid().io_read(0xd41b);
    run(9656);
    tee.frame_done(std::atomic<bool>{ false });
    US_CHECK_EQ_U(tee.fan_out().shadow_cycles(), machine, "shadow at frame end");
    if (tee.fan_out().shadow_cycles() != machine) break;
  }
  return 0;
}

int test_tee_delegates(void)
{
  Machine m;
  MockSink * mock = new MockSink();
  ScopeTeeSink tee{ std::unique_ptr<SessionSink>(mock) };
  const SidFile tune = one_chip_tune();
  US_CHECK_EQ_STR(tee.name(), "mock", "name of the real output");
  tee.attach(m);
  tee.prepare(m, &tune);

  US_CHECK(tee.wall_clock(), "wall clock follows real");
  mock->paced = false;
  US_CHECK(!tee.wall_clock(), "wall clock follows real, off");
  US_CHECK(tee.lags_audio(), "lags follows real");
  mock->lags = false;
  US_CHECK(!tee.lags_audio(), "lags follows real, off");
  US_CHECK_EQ_U(tee.underruns(), 7u, "underruns of real");
  US_CHECK_EQ_U(tee.clipped(), 9u, "clipped of real");

  /* Pause: the shadow stops feeding, resume replays */
  play_voice1(m);
  tee.set_scope(true);
  tee.frame_begin();
  US_CHECK(tee.shadow_active(), "shadow on");
  tee.silence(m);
  US_CHECK_EQ_U(mock->silences, 1u, "silence reaches real");
  US_CHECK(!tee.shadow_active(), "and holds the shadow");
  const uint64_t held = tee.fan_out().shadow_writes();
  m.sid().io_write(0xd402, 0x44);
  US_CHECK_EQ_U(tee.fan_out().shadow_writes(), held, "no writes to a held shadow");
  tee.frame_begin();
  US_CHECK(!tee.shadow_active(), "frame_begin does not wake a held shadow");
  tee.restore(m);
  US_CHECK_EQ_U(mock->restores, 1u, "restore reaches real");
  US_CHECK(tee.shadow_active(), "and wakes the shadow");

  tee.detach(m);
  US_CHECK_EQ_U(mock->detaches, 1u, "detach reaches real");
  US_CHECK(!tee.shadow_active(), "detach holds the shadow");

  /* A failing real output fails the tee */
  Machine m2;
  MockSink * bad = new MockSink();
  bad->attach_ok = false;
  ScopeTeeSink tee2{ std::unique_ptr<SessionSink>(bad) };
  US_CHECK(!tee2.attach(m2), "attach failure passes on");
  return 0;
}

int test_tee_fm_address(void)
{
  Machine m;
  MockSink * mock = new MockSink();
  ScopeTeeSink tee{ std::unique_ptr<SessionSink>(mock) };
  const SidFile tune = one_chip_tune();
  tee.attach(m);
  tee.prepare(m, &tune);
  /* A board with an FM chip: $df40/$df50 come out as registers of that chip */
  m.sid().config().fmopl_sid = 1;
  tee.set_scope(true);
  tee.frame_begin();
  m.sid().io_write(0xdf40, 0x01);
  m.sid().io_write(0xdf50, 0x20);
  advance(m, 20000);
  tee.frame_done(std::atomic<bool>{ false });
  US_CHECK_EQ_U(mock->be.log.size(), 2u, "real got both FM writes");
  US_CHECK_EQ_U(mock->be.log[0].reg, 0x00u, "as chip registers");
  US_CHECK(tee.fm_used(), "shadow saw them as FM");
  return 0;
}

int test_tee_session(void)
{
  Session s;
  NullSessionSink * real = new NullSessionSink(true);
  ScopeTeeSink * tee = new ScopeTeeSink(std::unique_ptr<SessionSink>(real));
  s.set_sink(std::unique_ptr<SessionSink>(tee));
  SessionOptions o;
  o.default_song_ms = 0;
  s.set_options(o);

  /* Same three song tune as test_session, init sets the volume, play bumps a register */
  std::vector<data_t> f(0x7c, 0);
  memcpy(f.data(), "PSID", 4);
  f[0x05] = 2; f[0x07] = 0x7c;
  f[0x08] = 0x10; f[0x0a] = 0x10; f[0x0c] = 0x10; f[0x0d] = 0x06;
  f[0x0f] = 1; f[0x11] = 1;
  const data_t code[] = { 0xa9, 0x0f, 0x8d, 0x18, 0xd4, 0x60, 0xee, 0x01, 0xd4, 0x60 };
  f.insert(f.end(), code, code + sizeof(code));
  US_CHECK(s.load(f.data(), f.size()), "loads");
  US_CHECK(s.play(), "plays");

  std::vector<int16_t> out(512 * 6);
  US_CHECK(!tee->scope(), "scope starts off");
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  US_CHECK_EQ_U(tee->fan_out().shadow_writes(), 0u, "no shadow writes while off");
  const uint32_t writes = real->writes();
  US_CHECK(writes > 0, "real output is written meanwhile: %u", writes);

  tee->set_scope(true);
  bool got = false;
  for (int i = 0; i < 400 && !got; i++) {
    got = tee->read_scope(out.data(), 256, out.size()).frames == 256;
    if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  US_CHECK(got, "scope frames arrive while playing");
  bool wrote = false;
  for (int i = 0; i < 400 && !wrote; i++) {
    wrote = tee->fan_out().shadow_writes() > 0;
    if (!wrote) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  US_CHECK(wrote, "shadow got writes");
  tee->set_scope(false);
  US_CHECK_EQ_U(tee->read_scope(out.data(), 256, out.size()).frames, 0u, "off reads empty at once");
  s.stop();
  return 0;
}

} /* namespace */

namespace {

/* Command line player: fan-out in front of a plain backend, muted reSIDfp never attached to a machine */
void test_fan_raw_shadow(void)
{
  RecBackend real;
  ResidFpSidBackend shadow;
  US_CHECK(shadow.configure(1, 985248.0, 32000, SoftSidQuality::Fast, SoftSidModel::Mos6581),
           "shadow configured");
  shadow.set_scope(true);
  ScopeFanOut fan(real, shadow);
  fan.set_shadow(true);

  /* Voice 1: triangle, fastest attack, full sustain, volume 15 */
  fan.write(0x05, 0x00, 4);
  fan.write(0x06, 0xf0, 4);
  fan.write(0x01, 0x10, 4);
  fan.write(0x18, 0x0f, 4);
  fan.write(0x04, 0x11, 4);
  for (int frame = 0; frame < 40; frame++) fan.wait(0xffff);

  US_CHECK_EQ_U(real.log.size(), 5u, "real backend saw every write");
  US_CHECK_EQ_U(static_cast<unsigned>(fan.shadow_writes()), 5u, "shadow saw every write");

  std::vector<int16_t> audio(4096);
  while (shadow.take(audio.data(), audio.size()) != 0) {}
  /* Collect every scope frame, judge the settled tail: voices carry a DC level that decays after power on */
  std::vector<int16_t> all;
  std::vector<int16_t> frames(3 * 4096);
  size_t n;
  while ((n = shadow.take_scope(frames.data(), 4096, 3)) != 0) {
    all.insert(all.end(), frames.begin(), frames.begin() + static_cast<long>(n * 3));
  }
  const size_t got = all.size() / 3;
  US_CHECK(got > 10000, "shadow rendered voice frames");
  const size_t tail = got - 4000;
  int lo[2] = { 32767, 32767 }, hi[2] = { -32768, -32768 };
  for (size_t f = tail; f < got; f++) {
    for (int v = 0; v < 2; v++) {
      const int x = all[f * 3 + static_cast<size_t>(v)];
      lo[v] = std::min(lo[v], x);
      hi[v] = std::max(hi[v], x);
    }
  }
  US_CHECK(hi[0] - lo[0] > 1000, "voice 1 moves in the scope frames");
  US_CHECK(hi[1] - lo[1] < (hi[0] - lo[0]) / 10, "voice 2 stays flat");
}

/** @brief The shadow sees the tune layout: -f and -fa board registers map back */
int test_logical_reg(void)
{
  Machine m;
  Mos6581_8580 & sid = m.sid();
  /* Plain: nothing moves */
  US_CHECK_EQ_U(sid.logical_reg(0x25), 0x25u, "plain keeps register");
  /* -fa 20: tune chip 1 sits on board chip 2 */
  sid.config().force_address = true;
  sid.config().forced_address = 0x20;
  US_CHECK_EQ_U(sid.logical_reg(0x25), 0x05u, "-fa shifted back");
  US_CHECK_EQ_U(sid.logical_reg(0x05), static_cast<unsigned>(kSidNotMapped), "-fa below offset unmapped");
  for (addr_t l = 0; l < 0x40; l++) {
    US_CHECK_EQ_U(sid.logical_reg(sid.physical_reg(l)), l, "-fa round trip");
  }
  /* -f with a populated socket two: board chips rotate by socket one size */
  sid.config().force_address = false;
  sid.config().force_socket_two = true;
  sid.config().sids_socket_one = 1;
  sid.config().sids_socket_two = 1;
  for (addr_t l = 0; l < 0x40; l++) {
    US_CHECK_EQ_U(sid.logical_reg(sid.physical_reg(l)), l, "-f rotate round trip");
  }
  US_CHECK_EQ_U(sid.physical_reg(0x03), 0x23u, "-f moves chip 1 to socket two");
  /* -f with socket two empty: offset by socket one size */
  sid.config().sids_socket_two = 0;
  sid.config().sids_socket_one = 1;
  for (addr_t l = 0; l < 0x40; l++) {
    US_CHECK_EQ_U(sid.logical_reg(sid.physical_reg(l)), l, "-f offset round trip");
  }
  return 0;
}

/** @brief Loudest sample of latest mix, -1 without a full window */
int mix_peak(const AudioSessionSink & sink)
{
  std::vector<int16_t> voices(2048 * 3);
  std::vector<int16_t> mix(2048 * 2);
  const ScopeWindow w = sink.read_scope(voices.data(), 2048, voices.size(), nullptr, mix.data());
  if (w.frames != 2048) return -1;
  int peak = 0;
  for (size_t i = 0; i < w.frames * w.channels; i++) peak = std::max(peak, std::abs(static_cast<int>(mix[i])));
  return peak;
}

/** @brief Wait until latest mix is above or below a level */
bool wait_peak(const AudioSessionSink & sink, bool loud)
{
  for (int i = 0; i < 1000; i++) {
    const int peak = mix_peak(sink);
    if (peak >= 0 && (loud ? peak > 2000 : peak < 200)) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  printf("  last peak %d\n", mix_peak(sink));
  return false;
}

/** @brief Volume and mutes reach a playing software audio output without a new start */
int test_live_volume_and_mute(void)
{
  Session s;
  AudioSinkOptions options;
  options.muted = true;
  AudioSessionSink * sink = new AudioSessionSink(options);
  sink->set_scope(true);
  s.set_sink(std::unique_ptr<SessionSink>(sink));
  SessionOptions o;
  o.default_song_ms = 0;
  s.set_options(o);

  std::vector<data_t> f(0x7c, 0);
  memcpy(f.data(), "PSID", 4);
  f[0x05] = 2; f[0x07] = 0x7c;
  f[0x08] = 0x10; f[0x0a] = 0x10; f[0x0c] = 0x10;
  f[0x0f] = 1; f[0x11] = 1;
  /* Init holds a sawtooth of voice 1 at full volume, play writes its pitch: a chip
   * mute takes effect at a write */
  const data_t code[] = { 0xa9, 0xf0, 0x8d, 0x06, 0xd4, 0xa9, 0x20, 0x8d, 0x01, 0xd4,
                          0xa9, 0x0f, 0x8d, 0x18, 0xd4, 0xa9, 0x21, 0x8d, 0x04, 0xd4, 0x60,
                          0xa9, 0x20, 0x8d, 0x01, 0xd4, 0x60 };
  f[0x0d] = 21;
  f.insert(f.end(), code, code + sizeof(code));
  US_CHECK(s.load(f.data(), f.size()) && s.play(), "plays");
  US_CHECK(wait_peak(*sink, true), "voice is heard");

  const uint64_t frames = s.status().frames;
  sink->set_volume(0, 100);
  US_CHECK(wait_peak(*sink, false), "SID volume 0 is silent");
  sink->set_volume(100, 100);
  US_CHECK(wait_peak(*sink, true), "and back");

  s.set_mute(1, 1, true);
  US_CHECK(wait_peak(*sink, false), "muted voice is silent");
  s.set_mute(1, 1, false);
  US_CHECK(wait_peak(*sink, true), "unmuted voice is heard");
  s.set_mute(1, 0, true);
  US_CHECK(wait_peak(*sink, false), "muted chip is silent");
  s.set_mute(1, 0, false);
  US_CHECK(s.status().frames > frames && s.status().playing, "song never started again");
  s.stop();
  return 0;
}

} /* namespace */

int us_test_scope_tee(void)
{
  US_TEST_BEGIN("scope_tee");

  test_null_audio_out();
  test_muted_audio_sink();
  test_tee_inactive();
  test_tee_activation();
  test_tee_time();
  test_tee_delegates();
  test_tee_fm_address();
  test_tee_session();
  test_fan_raw_shadow();
  test_logical_reg();
  test_live_volume_and_mute();

  US_TEST_END("scope_tee");
}

US_TEST_MAIN(us_test_scope_tee)

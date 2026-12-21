/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_residfp_threads.cpp
 * Threaded reSIDfp rendering against one thread, output must match bit for bit.
 * Same pseudo random writes, gaps, FM/OPL writes and reads go to both backends.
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
#include <cstdint>
#include <cstdio>
#include <vector>

#include "residfp.h"
#include "sid_residfp.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

constexpr uint8_t kChips = 8;
constexpr double kPalHz = 985248.0;
constexpr unsigned kRate = 48000;
constexpr uint32_t kFrameCycles = 19656;
/* $df40/$df50 as they reach a backend, see kFmOplRange in sid_residfp.cpp */
constexpr addr_t kFmIndex = static_cast<addr_t>(kMaxSids * 0x20);
constexpr addr_t kFmData = static_cast<addr_t>(kFmIndex + 0x10);

/** @brief Small LCG, same sequence on every platform */
struct Rng {
  uint32_t s;
  uint32_t next(void) { s = s * 1664525u + 1013904223u; return s >> 8; }
  uint32_t below(uint32_t n) { return next() % n; }
};

/** @brief One comparison run */
struct Case {
  const char * name;
  SoftSidQuality quality;
  bool stereo;
  bool scope;
  bool toggle;       /* switch workers off and on again mid-run (threaded side only) */
  uint32_t frames;
};

/** @brief Everything a backend hands out over a run */
struct Result {
  std::vector<int16_t> out;
  std::vector<int16_t> scope;
  std::vector<int16_t> fm;
  std::vector<data_t> reads;
  uint64_t clocked = 0;
  uint64_t samples = 0;
  uint64_t clipped = 0;
  bool fm_used = false;
  bool threaded_seen = false;
  bool virtual_v3_seen = false;
};

/** @brief Take all rendered output, scope frames alongside like AudioSessionSink */
void drain_output(ResidFpSidBackend & b, Result & r)
{
  int16_t buf[512 * 2];
  std::vector<int16_t> sbuf(512u * b.scope_voices());
  int16_t fbuf[512];
  size_t got = 0;
  while ((got = b.take(buf, 512)) != 0) {
    r.out.insert(r.out.end(), buf, buf + got * b.channels());
    if (b.scope()) {
      const size_t have = b.take_scope(sbuf.data(), got, b.scope_voices(), fbuf);
      r.scope.insert(r.scope.end(), sbuf.begin(),
                     sbuf.begin() + static_cast<long>(have * b.scope_voices()));
      r.fm.insert(r.fm.end(), fbuf, fbuf + have);
    }
  }
}

/** @brief Pseudo random register value, biased towards sound */
data_t pick_value(Rng & rng, uint8_t reg)
{
  const data_t v = static_cast<data_t>(rng.below(256));
  switch (reg) {
    case 0x04: case 0x0b: case 0x12:
      /* One waveform, gate mostly on */
      return static_cast<data_t>((0x10u << rng.below(4)) | (rng.below(4) != 0 ? 1u : 0u));
    case 0x18:
      /* Volume high, voice 3 off and filter modes random */
      return static_cast<data_t>((v & 0xf0) | 0x0f);
    default:
      return v;
  }
}

/**
 * @brief Feed one backend a deterministic stream and collect what it hands out
 *
 * @param b       configured backend
 * @param c       case settings
 * @param seed    stream seed
 * @param workers threaded side gets these, 0 for one thread
 * @param r       result
 */
void run(ResidFpSidBackend & b, const Case & c, uint32_t seed, unsigned workers, Result & r)
{
  Rng rng{ seed };
  if (c.stereo) {
    for (uint8_t chip = 1; chip <= kChips; chip++) {
      b.set_pan(chip, (chip % 3 == 0) ? SidPan::Center : ((chip % 3 == 1) ? SidPan::Left : SidPan::Right));
    }
  }
  b.set_scope(c.scope);

  for (uint32_t f = 0; f < c.frames; f++) {
    uint32_t spent = 0;
    const uint32_t writes = 10 + rng.below(30);
    for (uint32_t w = 0; w < writes; w++) {
      const uint16_t gap = static_cast<uint16_t>(rng.below(kFrameCycles / writes));
      spent += gap;
      const uint8_t chip = static_cast<uint8_t>(rng.below(kChips));
      const uint8_t reg = static_cast<uint8_t>(rng.below(0x19));
      b.write(static_cast<addr_t>(chip * 0x20 + reg), pick_value(rng, reg), gap);
    }
    if (f % 7 == 3) {
      /* OPL: index then data, a few registers */
      for (int i = 0; i < 4; i++) {
        b.write(kFmIndex, static_cast<data_t>(0x20 + rng.below(0xd6)), 12);
        b.write(kFmData, static_cast<data_t>(rng.below(256)), 12);
        spent += 24;
      }
    }
    if (f % 5 == 2) {
      const uint8_t chip = static_cast<uint8_t>(rng.below(kChips));
      r.reads.push_back(b.read(static_cast<addr_t>(chip * 0x20 + 0x1b), 4));
      r.reads.push_back(b.read(static_cast<addr_t>(chip * 0x20 + 0x1c), 4));
      spent += 8;
    }
    if (spent < kFrameCycles) b.wait(static_cast<uint16_t>(kFrameCycles - spent));

    /* Event longer than one reSIDfp step */
    if (f == c.frames / 3) b.drain(150000);

    if (f == c.frames / 2) {
      SoftSidFilter filter = b.filter();
      filter.curve_6581 = 0.7;
      filter.range_6581 = 0.4;
      filter.enabled = false;
      b.set_filter(filter);
    }
    if (f == (c.frames * 3) / 4) {
      SoftSidFilter filter = b.filter();
      filter.enabled = true;
      filter.curve_8580 = 0.3;
      b.set_filter(filter);
    }
    if (c.toggle && workers != 0) {
      if (f == c.frames / 4) b.set_workers(0);
      if (f == c.frames / 2 + 1) b.set_workers(2);
    }

    if (b.threaded()) r.threaded_seen = true;
    if (b.read_v3_virtual()) r.virtual_v3_seen = true;

    /* Take output on most frames, let it pile up on some */
    if (f % 4 != 1) drain_output(b, r);
  }
  drain_output(b, r);
  r.clocked = b.cycles_clocked();
  r.samples = b.samples();
  r.clipped = b.clipped();
  r.fm_used = b.fm_used();
}

/** @brief First index where two vectors differ, or size when equal */
template <typename T>
size_t first_diff(const std::vector<T> & a, const std::vector<T> & b)
{
  const size_t n = (a.size() < b.size()) ? a.size() : b.size();
  for (size_t i = 0; i < n; i++) {
    if (a[i] != b[i]) return i;
  }
  return (a.size() == b.size()) ? a.size() : n;
}

/**
 * @brief Run one case on one thread and on workers, compare everything
 *
 * Every chip of a model shares one dither noise cursor, also across backends
 * Both runs start from one cursor position, restored before the second
 */
int compare_case(const Case & c, int * shared, double * single_ms, double * threaded_ms)
{
  const uint32_t seed = 0x5eed1234u;
  Result a;
  Result b;
  const int cursor = *shared;

  {
    ResidFpSidBackend one;
    US_CHECK(one.configure(kChips, kPalHz, kRate, c.quality, SoftSidModel::Mos6581, c.stereo),
             "%s: one thread configures", c.name);
    const auto t0 = std::chrono::steady_clock::now();
    run(one, c, seed, 0, a);
    const auto t1 = std::chrono::steady_clock::now();
    if (single_ms) *single_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  }
  *shared = cursor;
  {
    ResidFpSidBackend many;
    many.set_workers(3);
    US_CHECK(many.configure(kChips, kPalHz, kRate, c.quality, SoftSidModel::Mos6581, c.stereo),
             "%s: threaded configures", c.name);
    US_CHECK(many.threaded(), "%s: threaded mode active with %u chips", c.name, kChips);
    const auto t0 = std::chrono::steady_clock::now();
    run(many, c, seed, 3, b);
    const auto t1 = std::chrono::steady_clock::now();
    if (threaded_ms) *threaded_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  }

  US_CHECK(!a.threaded_seen && !a.virtual_v3_seen, "%s: one thread never threaded", c.name);
  US_CHECK(b.threaded_seen && b.virtual_v3_seen, "%s: threaded side forces virtual voice 3", c.name);
  US_CHECK(a.out.size() > static_cast<size_t>(kRate), "%s: rendered over a second (%zu)", c.name, a.out.size());
  US_CHECK_EQ_U(b.out.size(), a.out.size(), "output length");
  const size_t d = first_diff(a.out, b.out);
  US_CHECK(d == a.out.size() && a.out.size() == b.out.size(),
           "%s: output differs at %zu of %zu", c.name, d, a.out.size());
  US_CHECK_EQ_U(b.scope.size(), a.scope.size(), "scope length");
  US_CHECK(first_diff(a.scope, b.scope) == a.scope.size(), "%s: scope differs", c.name);
  US_CHECK(first_diff(a.fm, b.fm) == a.fm.size() && a.fm.size() == b.fm.size(),
           "%s: FM trace differs", c.name);
  if (c.scope) US_CHECK(!a.scope.empty(), "%s: scope recorded", c.name);
  US_CHECK(a.reads == b.reads, "%s: voice 3 reads differ", c.name);
  US_CHECK_EQ_U(b.clocked, a.clocked, "cycles clocked");
  US_CHECK_EQ_U(b.samples, a.samples, "samples");
  US_CHECK_EQ_U(b.clipped, a.clipped, "clipped");
  US_CHECK(a.fm_used && b.fm_used, "%s: FM used on both", c.name);
  return 0;
}

/**
 * @brief Shared dither cursor position changes output, a match above is no accident
 *
 * @param shared shared dither cursor of the 6581 model
 */
int test_dither_matters(int * shared)
{
  const Case c = { "dither", SoftSidQuality::Fast, false, false, false, 20 };
  const int cursor = *shared;
  Result a;
  Result b;
  {
    ResidFpSidBackend one;
    US_CHECK(one.configure(kChips, kPalHz, kRate, c.quality, SoftSidModel::Mos6581), "dither: configures");
    run(one, c, 77, 0, a);
  }
  *shared = (cursor + 1) & 0x3ff;
  {
    ResidFpSidBackend one;
    US_CHECK(one.configure(kChips, kPalHz, kRate, c.quality, SoftSidModel::Mos6581), "dither: configures again");
    run(one, c, 77, 0, b);
  }
  US_CHECK(a.out.size() == b.out.size() && first_diff(a.out, b.out) != a.out.size(),
           "dither: other start cursor gives other output");
  return 0;
}

/** @brief Below kSoftThreadMinChips and with workers 0 nothing changes mode */
int test_mode_gate(void)
{
  ResidFpSidBackend b;
  b.set_workers(2);
  US_CHECK(b.configure(2, kPalHz, kRate, SoftSidQuality::Fast, SoftSidModel::Mos6581),
           "two chips configure");
  US_CHECK(!b.threaded(), "two chips stay on one thread");
  US_CHECK(!b.read_v3_virtual() && b.read_v3_backend(), "two chips read voice 3 from reSIDfp");
  US_CHECK(b.configure(kSoftThreadMinChips, kPalHz, kRate, SoftSidQuality::Fast, SoftSidModel::Mos6581),
           "three chips configure");
  US_CHECK(b.threaded(), "three chips go threaded");
  US_CHECK(b.read_v3_virtual() && !b.read_v3_backend(), "threaded reads virtual voice 3");
  b.set_render(false);
  US_CHECK(!b.threaded(), "skipping is never threaded");
  b.set_render(true);
  US_CHECK(b.threaded(), "rendering again");
  b.set_workers(0);
  US_CHECK(!b.threaded() && b.workers() == 0, "workers 0 stops threads");
  US_CHECK(b.read_v3_backend(), "voice 3 back to reSIDfp");
  b.set_workers(100);
  US_CHECK_EQ_U(b.workers(), kMaxSoftSids - 1u, "workers clamped");
  return 0;
}

} /* namespace */

int us_test_residfp_threads(void)
{
  US_TEST_BEGIN("residfp_threads");

  test_mode_gate();

  /* Probe chip gives access to shared dither cursor of the 6581 model */
  reSIDfp::residfp probe;
  probe.setChipModel(reSIDfp::MOS6581);
  int * shared = probe.sharedNoiseCursor();

  const Case cases[] = {
    { "good mono",                SoftSidQuality::Good, false, false, false, 100 },
    { "good mono scope",          SoftSidQuality::Good, false, true,  false, 100 },
    { "good stereo",              SoftSidQuality::Good, true,  false, false, 100 },
    { "good stereo scope",        SoftSidQuality::Good, true,  true,  false, 100 },
    { "fast mono",                SoftSidQuality::Fast, false, false, false, 100 },
    { "fast mono scope",          SoftSidQuality::Fast, false, true,  false, 100 },
    { "fast stereo",              SoftSidQuality::Fast, true,  false, false, 100 },
    { "fast stereo scope",        SoftSidQuality::Fast, true,  true,  false, 100 },
    { "good stereo scope toggle", SoftSidQuality::Good, true,  true,  true,  100 },
  };
  test_dither_matters(shared);
  for (const Case & c : cases) compare_case(c, shared, nullptr, nullptr);

  /* Timing, printed only: 8 chips Good over 500 PAL frames (about 10 s) */
  const Case timing = { "timing", SoftSidQuality::Good, false, false, false, 500 };
  double single_ms = 0.0;
  double threaded_ms = 0.0;
  compare_case(timing, shared, &single_ms, &threaded_ms);
  printf("  8 chips Good 500 frames: one thread %.1f ms, 3 workers %.1f ms, ratio %.2f\n",
         single_ms, threaded_ms, (threaded_ms > 0.0) ? single_ms / threaded_ms : 0.0);

  US_TEST_END("residfp_threads");
}

US_TEST_MAIN(us_test_residfp_threads)

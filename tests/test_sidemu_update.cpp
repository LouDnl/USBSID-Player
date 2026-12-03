/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_sidemu_update.cpp
 * SIDEmu update runner: fake board, synthetic parts, optional real PRGs (env USPLAYER_SIDEMU_FW_DIR)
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
#include <string>
#include <vector>

#include "machine.h"
#include "player.h"
#include "sid_backend.h"
#include "sidemu_update.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

/**
 * @brief Stand in for board: read "SIDEMU" at $00-$05 and 1 at $0d, answer $cc
 * written to $1c with scripted value
 */
class FakeBoard final : public SidBackend
{
  public:
    void write(addr_t reg, data_t value, uint16_t cycles) override
    {
      ++writes;
      if (!parts.empty()) {
        Ev e;
        e.reg = static_cast<uint8_t>(reg);
        e.value = value;
        e.cycles = cycles;
        parts.back().resize(parts.back().size() + 1, e);
      }
      if (reg == 0x15) ++data_writes;
      if (reg == 0x18) ++volume_writes;
      if (reg == 0x1c && value == 0xcc) {
        per_part.push_back(data_writes);
        result_ = (next_ < script.size()) ? script[next_] : 0xff;
        ++next_;
      }
    }
    data_t read(addr_t reg, uint16_t cycles) override
    {
      (void)cycles;
      static const char sig[] = "SIDEMU";
      if (reg < 6) return static_cast<data_t>(sig[reg]);
      if (reg == 0x0d) return 1;
      if (reg == 0x1c) return result_;
      return 0;
    }
    /* One value per $cc write: 0 gives green, nonzero gives yellow or red */
    std::vector<data_t> script;
    struct Ev { uint8_t reg; uint8_t value; uint16_t cycles; };
    std::vector<std::vector<Ev>> parts; /* ordered writes per part, opened by begin_part() */
    void begin_part(void) { parts.resize(parts.size() + 1); parts.back().reserve(70000); }
    uint32_t writes = 0;
    uint32_t data_writes = 0;   /* writes to $d415 */
    uint32_t volume_writes = 0; /* writes to $d418 */
    std::vector<uint32_t> per_part; /* $d415 write count at each $cc write */
    size_t verdicts(void) const { return next_; }

  private:
    size_t next_ = 0;
    data_t result_ = 0;
};

/* ---- synthetic parts ---- */

enum class End { Backend, Red, Infinite };


struct Body {
  unsigned delay = 1;       /* units of about 23 frames */
  bool clear = true;        /* JSR $e518 as in real parts */
  bool set_marker = false;  /* $c800 = $a5 */
  bool check_marker = false;/* end red unless $c800 is $a5 */
  End end = End::Backend;
  bool fast_red = false;    /* whole part is SEI, border red, CLI, RTS */
};

void put(std::vector<data_t> & v, std::initializer_list<int> bytes)
{
  for (int b : bytes) v.push_back(static_cast<data_t>(b));
}

std::vector<data_t> make_prg(int part, const Body & b)
{
  std::vector<data_t> prg = { 0x01, 0x08 };
  /* 10 SYS2061 */
  put(prg, { 0x0b, 0x08, 0x0a, 0x00, 0x9e, '2', '0', '6', '1', 0x00, 0x00, 0x00 });
  if (b.fast_red) {
    put(prg, { 0x78, 0xa9, 0x02, 0x8d, 0x20, 0xd0, 0x58, 0x60 });
    prg.resize(0x3d9, 0);
    static const int fflags[3] = { 1, 0, 2 };
    put(prg, { part / 3, fflags[part % 3] });
    prg.resize(0x3e0, 0);
    return prg;
  }
  put(prg, { 0x78 });                                  /* SEI */
  if (b.clear) put(prg, { 0x20, 0x18, 0xe5 });         /* JSR $e518 */
  if (b.set_marker) put(prg, { 0xa9, 0xa5, 0x8d, 0x00, 0xc8 });
  /* delay, cycle border through all colors */
  put(prg, { 0xa9, static_cast<int>(b.delay), 0x85, 0xfb });
  put(prg, { 0xa0, 0xc8 });                            /* L0: LDY #200 */
  put(prg, { 0xa2, 0x00 });                            /* L1: LDX #0 */
  put(prg, { 0x8e, 0x20, 0xd0, 0xca, 0xd0, 0xfa });    /* L2: STX $d020, DEX, BNE L2 */
  put(prg, { 0x88, 0xd0, 0xf5 });                      /* DEY, BNE L1 */
  put(prg, { 0xc6, 0xfb, 0xd0, 0xef });                /* DEC $fb, BNE L0 */
  /* check after delay: part must outlast one frame to be seen running */
  if (b.check_marker) {
    put(prg, { 0xad, 0x00, 0xc8, 0xc9, 0xa5, 0xf0, 0x07,
               0xa2, 0x02, 0x8e, 0x20, 0xd0, 0x58, 0x60 });
  }
  switch (b.end) {
    case End::Backend:
      put(prg, { 0xa9, 0xcc, 0x8d, 0x1c, 0xd4, 0xa2, 0x07, 0xad, 0x1c, 0xd4,
                 0xd0, 0x02, 0xa2, 0x05, 0x8e, 0x20, 0xd0 });
      break;
    case End::Red:
      put(prg, { 0xa2, 0x02, 0x8e, 0x20, 0xd0 });
      break;
    case End::Infinite: {
      const unsigned at = 0x0801 + static_cast<unsigned>(prg.size() - 2);
      put(prg, { 0x4c, static_cast<int>(at & 0xff), static_cast<int>(at >> 8) });
      break;
    }
  }
  put(prg, { 0x58, 0x60 });                            /* CLI, RTS */
  /* add parameters at $0bd8: core select and flags */
  prg.resize(0x3d9, 0);
  static const int flags[3] = { 1, 0, 2 };
  put(prg, { part / 3, flags[part % 3] });
  prg.resize(0x3e0, 0);
  return prg;
}

struct Rig {
  Machine machine;
  FakeBoard board;
  Player player;
  std::string log;

  Rig(void) : player(machine)
  {
    machine.set_video_model(VideoModel::Pal6569);
    machine.set_sid_backend(board);
    machine.sid().config().real_reads = true;
  }
};

SidemuResult run_synth(Rig & rig, const Body * bodies, uint32_t timeout_frames = 3000)
{
  SidemuUpdate up(rig.machine, rig.player, "", [&rig](const std::string & s) { rig.log += s; }, false);
  up.set_timeout_frames(timeout_frames);
  up.set_wall_ms(0);
  std::string err;
  for (int i = 0; i < SidemuUpdate::kParts; i++) {
    if (!up.set_part(i, make_prg(i, bodies[i]), err)) {
      printf("  set_part %d: %s\n", i, err.c_str());
      return SidemuResult();
    }
  }
  return up.run();
}

void default_bodies(Body * b)
{
  for (int i = 0; i < SidemuUpdate::kParts; i++) b[i] = Body();
  b[0].delay = 2; /* give part 1 longer delay */
}

void test_names_and_order(void)
{
  US_CHECK_EQ_STR(SidemuUpdate::file_name(0), "sidemu_fw_core1_1_of_3.prg", "first file");
  US_CHECK_EQ_STR(SidemuUpdate::file_name(2), "sidemu_fw_core1_3_of_3.prg", "third file");
  US_CHECK_EQ_STR(SidemuUpdate::file_name(3), "sidemu_fw_core2_1_of_3.prg", "fourth file");
  US_CHECK_EQ_STR(SidemuUpdate::file_name(5), "sidemu_fw_core2_3_of_3.prg", "last file");
  US_CHECK(SidemuUpdate::file_name(6) == nullptr, "out of range name");
  US_CHECK_EQ_U(SidemuUpdate::expected_border(0), 7, "part 1 yellow");
  US_CHECK_EQ_U(SidemuUpdate::expected_border(1), 7, "part 2 yellow");
  US_CHECK_EQ_U(SidemuUpdate::expected_border(2), 5, "part 3 green");
  US_CHECK_EQ_U(SidemuUpdate::expected_border(5), 5, "part 6 green");
}

void test_validation(void)
{
  Rig rig;
  SidemuUpdate up(rig.machine, rig.player, "", nullptr, false);
  std::string err;
  US_CHECK(up.set_part(0, make_prg(0, Body()), err), "valid part 1 accepted");
  US_CHECK(!up.set_part(1, make_prg(0, Body()), err), "part 1 data as part 2 refused");
  US_CHECK(err.find("core 0 flags 1") != std::string::npos, "refusal names core and flags: %s", err.c_str());
  US_CHECK(!up.set_part(3, make_prg(2, Body()), err), "core 1 file as core 2 part 1 refused");
  std::vector<data_t> bad = make_prg(0, Body());
  bad[0] = 0x00;
  US_CHECK(!up.set_part(0, bad, err), "wrong load address refused");
  US_CHECK(!up.set_part(0, std::vector<data_t>(10, 0), err), "short file refused");
  SidemuUpdate missing(rig.machine, rig.player, "no_such_dir_here", nullptr, false);
  US_CHECK(!missing.prepare(err), "missing directory refused");
  US_CHECK(err.find("missing file") != std::string::npos, "missing file reason: %s", err.c_str());
}

void test_full_run(void)
{
  Rig rig;
  Body b[6];
  default_bodies(b);
  /* part 1 sets marker needed by part 2: expect no machine reset between parts */
  b[0].set_marker = true;
  b[1].check_marker = true;
  b[2].delay = 3; /* outlast stale READY and yellow border of part 2 */
  rig.board.script = { 1, 1, 0, 1, 1, 0 };
  const SidemuResult r = run_synth(rig, b);
  US_CHECK(r.ok, "full run ok, reason: %s", r.reason.c_str());
  US_CHECK_EQ_U(r.part, 5, "ended on part 6");
  US_CHECK_EQ_U(rig.board.verdicts(), 6, "six verdicts asked");
  US_CHECK_EQ_U(rig.machine.ram().dma_read(0xc800), 0xa5, "marker survived chain");
  US_CHECK(rig.log.find("SUCCESS") != std::string::npos, "success line printed");
  US_CHECK(rig.log.find("READY.") != std::string::npos, "screen grab printed");
}

void test_no_reboot_marker_lost(void)
{
  Rig rig;
  Body b[6];
  default_bodies(b);
  b[1].check_marker = true; /* marker never set by part 1 */
  rig.board.script = { 1, 1, 0, 1, 1, 0 };
  const SidemuResult r = run_synth(rig, b);
  US_CHECK(!r.ok, "missing marker aborts");
  US_CHECK_EQ_U(r.part, 1, "aborted on part 2");
  US_CHECK_EQ_U(r.border, 2, "red border");
}

void test_red_abort(void)
{
  Rig rig;
  Body b[6];
  default_bodies(b);
  b[0].end = End::Red;
  rig.board.script = { 1, 1, 0, 1, 1, 0 };
  const SidemuResult r = run_synth(rig, b);
  US_CHECK(!r.ok, "red aborts");
  US_CHECK_EQ_U(r.part, 0, "on part 1");
  US_CHECK_EQ_U(r.border, 2, "border red");
  US_CHECK(r.reason.find("red") != std::string::npos, "reason names red: %s", r.reason.c_str());
  US_CHECK(rig.log.find("Part 2 of 6") == std::string::npos, "nothing loaded after abort");
  US_CHECK(rig.log.find("READY.") != std::string::npos, "screen printed on abort");
}

void test_fast_failure(void)
{
  Rig rig;
  Body b[6];
  default_bodies(b);
  b[0].fast_red = true; /* end inside one frame, as with missing board */
  rig.board.script = { 1, 1, 0, 1, 1, 0 };
  const SidemuResult r = run_synth(rig, b);
  US_CHECK(!r.ok, "fast red aborts");
  US_CHECK_EQ_U(r.part, 0, "on part 1");
  US_CHECK_EQ_U(r.border, 2, "border red");
  US_CHECK(r.reason.find("red") != std::string::npos, "red not timeout: %s", r.reason.c_str());
  US_CHECK(rig.log.find("READY.") != std::string::npos, "screen printed");
}

void test_verdict_mismatch(void)
{
  Rig rig;
  Body b[6];
  default_bodies(b);
  rig.board.script = { 1, 1, 1, 1, 1, 0 }; /* part 3 reads nonzero: yellow, green due */
  SidemuResult r = run_synth(rig, b);
  US_CHECK(!r.ok, "yellow on part 3 aborts");
  US_CHECK_EQ_U(r.part, 2, "on part 3");
  US_CHECK_EQ_U(r.border, 7, "border yellow");

  Rig rig2;
  rig2.board.script = { 0, 1, 0, 1, 1, 0 }; /* part 1 green: mismatch */
  r = run_synth(rig2, b);
  US_CHECK(!r.ok, "green on part 1 aborts");
  US_CHECK_EQ_U(r.part, 0, "on part 1");
  US_CHECK_EQ_U(r.border, 5, "border green");
}

void test_realtime(void)
{
  /* Time paced run against wall clock */
  Rig rig;
  Body b[6];
  default_bodies(b);
  SidemuUpdate up(rig.machine, rig.player, "", nullptr, false);
  std::string err;
  for (int i = 0; i < 6; i++) up.set_part(i, make_prg(i, b[i]), err);
  up.set_realtime(true);
  up.set_wall_ms(0);
  rig.board.script = { 1, 1, 0, 1, 1, 0 };
  const auto t0 = std::chrono::steady_clock::now();
  const SidemuResult r = up.run();
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  /* expect at least delay loop frames per part, at 50.12 Hz */
  US_CHECK(r.ok, "paced run ok: %s", r.reason.c_str());
  US_CHECK(secs >= 6 * 20 / 50.2 * 0.9, "paced run takes real time, got %.2f s", secs);
}

void test_custom_list(void)
{
  /* Take verdict from flags: make_prg index 1 has flags 0 (yellow),
   * index 2 flags 2 (green) */
  {
    Rig rig;
    SidemuUpdate up(rig.machine, rig.player, "", [&rig](const std::string & s) { rig.log += s; }, false);
    up.set_files({ "alpha.prg", "beta.prg" });
    up.set_wall_ms(0);
    std::string err;
    US_CHECK_EQ_U(up.parts(), 2, "two parts");
    US_CHECK(up.set_part(0, make_prg(1, Body()), err), "custom part 1 accepted: %s", err.c_str());
    Body slow;
    slow.delay = 2;
    US_CHECK(up.set_part(1, make_prg(2, slow), err), "custom part 2 accepted: %s", err.c_str());
    rig.board.script = { 1, 0 };
    const SidemuResult r = up.run();
    US_CHECK(r.ok, "custom list ok: %s", r.reason.c_str());
    US_CHECK_EQ_U(r.part, 1, "ended on part 2");
    US_CHECK(rig.log.find("Part 2 of 2: beta.prg, expects border green") != std::string::npos, "real name and count printed");
    US_CHECK(rig.log.find("Part 1 of 2: alpha.prg, expects border yellow") != std::string::npos, "flags give yellow");
    US_CHECK(rig.log.find("SUCCESS: all 2 parts") != std::string::npos, "success names count");
  }
  /* Enforce verdict from flags */
  {
    Rig rig;
    SidemuUpdate up(rig.machine, rig.player, "", nullptr, false);
    up.set_files({ "alpha.prg" });
    up.set_wall_ms(0);
    std::string err;
    up.set_part(0, make_prg(2, Body()), err); /* flags 2: green due */
    rig.board.script = { 1 };                 /* reads back nonzero: yellow */
    const SidemuResult r = up.run();
    US_CHECK(!r.ok && r.border == 7, "yellow where flags want green aborts");
  }
  /* Unknown layout (short files): expect last green, others yellow, plus note */
  {
    Rig rig;
    SidemuUpdate up(rig.machine, rig.player, "", [&rig](const std::string & s) { rig.log += s; }, false);
    up.set_files({ "one.prg", "two.prg" });
    up.set_wall_ms(0);
    std::string err;
    std::vector<data_t> a = make_prg(0, Body()), b = make_prg(0, Body());
    a.resize(0x300);
    b.resize(0x300);
    US_CHECK(up.set_part(0, a, err), "short file accepted: %s", err.c_str());
    US_CHECK(up.set_part(1, b, err), "short file accepted: %s", err.c_str());
    rig.board.script = { 1, 0 };
    const SidemuResult r = up.run();
    US_CHECK(r.ok, "fallback verdicts ok: %s", r.reason.c_str());
    US_CHECK(rig.log.find("one.prg: layout unknown, expecting border yellow") != std::string::npos, "note for first file");
    US_CHECK(rig.log.find("two.prg: layout unknown, expecting border green") != std::string::npos, "note for last file");
  }
  /* Refuse non BASIC start PRG, name missing file in error */
  {
    Rig rig;
    SidemuUpdate up(rig.machine, rig.player, "no_such_dir_here", nullptr, false);
    up.set_files({ "gone_one.prg", "gone_two.prg" });
    std::string err;
    std::vector<data_t> bad = make_prg(0, Body());
    bad[1] = 0x10;
    US_CHECK(!up.set_part(0, bad, err), "non BASIC PRG refused");
    US_CHECK(err.find("gone_one.prg is not BASIC") != std::string::npos, "refusal names file: %s", err.c_str());
    US_CHECK(!up.prepare(err), "missing custom file refused");
    US_CHECK(err.find("gone_one.prg") != std::string::npos, "error names file: %s", err.c_str());
  }
}

void test_timeout_and_cancel(void)
{
  Rig rig;
  Body b[6];
  default_bodies(b);
  b[0].end = End::Infinite;
  rig.board.script = { 1, 1, 0, 1, 1, 0 };
  const SidemuResult r = run_synth(rig, b, 200);
  US_CHECK(!r.ok, "hang aborts");
  US_CHECK_EQ_U(r.part, 0, "on part 1");
  US_CHECK(r.reason.find("timeout") != std::string::npos, "timeout reason: %s", r.reason.c_str());
  US_CHECK_EQ_U(r.border, 0xff, "no border verdict");

  Rig rig2;
  SidemuUpdate up(rig2.machine, rig2.player, "", nullptr, false);
  std::string err;
  default_bodies(b);
  for (int i = 0; i < 6; i++) up.set_part(i, make_prg(i, b[i]), err);
  up.set_cancel([] { return true; });
  const SidemuResult c = up.run();
  US_CHECK(!c.ok && c.reason == "cancelled", "cancel hook aborts: %s", c.reason.c_str());
}

void test_real_prgs(void)
{
  const char * dir = getenv("USPLAYER_SIDEMU_FW_DIR");
  if (dir == nullptr || *dir == 0) {
    printf("[SKIP] real PRGs: set USPLAYER_SIDEMU_FW_DIR to folder with six files\n");
    return;
  }
  Rig rig;
  rig.board.script = { 1, 1, 0, 1, 1, 0 };
  SidemuUpdate up(rig.machine, rig.player, dir, [&rig](const std::string & s) {
    rig.log += s;
    if (s.compare(0, 5, "Part ") == 0 && s.find(" of 6:") != std::string::npos) rig.board.begin_part();
  }, false);
  up.set_wall_ms(0);
  const SidemuResult r = up.run();
  US_CHECK(r.ok, "real PRGs ok, part %d border %u reason: %s", r.part + 1, r.border, r.reason.c_str());
  US_CHECK_EQ_U(rig.board.verdicts(), 6, "six verdicts asked");
  US_CHECK_EQ_U(rig.board.volume_writes, 0, "no $d418 write parts did not make");
  /* expect one $d415 write per data byte: 48, 48, 16 KB per core,
   * no player extras */
  static const uint32_t kBytes[6] = { 49152, 49152, 16384, 49152, 49152, 16384 };
  uint32_t total = 0;
  for (size_t i = 0; i < rig.board.per_part.size() && i < 6; i++) {
    total += kBytes[i];
    US_CHECK_EQ_U(rig.board.per_part[i], total, "data writes up to this part");
  }
  /* Expect $d415 stream to equal file data from $0bde on (proves RAM under ROM
   * reads back), print control writes */
  US_CHECK_EQ_U(rig.board.parts.size(), 6, "six parts recorded");
  size_t recorded = 0;
  for (const auto & part : rig.board.parts) recorded += part.size();
  US_CHECK_EQ_U(rig.board.writes, recorded, "no board write before first part, boot is kept off");
  US_CHECK(!rig.board.parts.empty() && !rig.board.parts[0].empty() && rig.board.parts[0][0].reg == 0x1f,
           "first board write is part's own $d41f");
  for (size_t i = 0; i < rig.board.parts.size() && i < 6; i++) {
    std::vector<data_t> file;
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, SidemuUpdate::file_name(static_cast<int>(i)));
    FILE * f = fopen(path, "rb");
    if (f == nullptr) { US_CHECK(false, "reopen %s", path); continue; }
    data_t buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) file.insert(file.end(), buf, buf + got);
    fclose(f);
    const unsigned bcd = file[0x3de];
    const size_t want = ((bcd >> 4) * 10 + (bcd & 15)) * 1024;
    std::vector<data_t> got_stream;
    printf("  part %zu control writes:", i + 1);
    for (const auto & e : rig.board.parts[i]) {
      if (e.reg == 0x15) got_stream.push_back(e.value);
      else printf(" %02x=%02x", e.reg, e.value);
    }
    printf("\n");
    US_CHECK_EQ_U(got_stream.size(), want, "data stream length");
    /* check data write cycle deltas: groups of 8, tight inside group, one loop
     * delay between groups */
    unsigned in_min = 0xffff, in_max = 0, gap_min = 0xffff, gap_max = 0;
    size_t n = 0, in_total = 0, in_slow = 0;
    for (const auto & e : rig.board.parts[i]) {
      if (e.reg != 0x15) continue;
      if (n++ == 0) continue;
      if ((n - 1) % 8 == 0) { if (e.cycles < gap_min) gap_min = e.cycles; if (e.cycles > gap_max) gap_max = e.cycles; }
      else { ++in_total; if (e.cycles > 12) ++in_slow; if (e.cycles < in_min) in_min = e.cycles; if (e.cycles > in_max) in_max = e.cycles; }
    }
    printf("  part %zu data deltas: in group %u..%u, between groups %u..%u, %zu of %zu slow\n", i + 1, in_min, in_max, gap_min, gap_max, in_slow, in_total);
    US_CHECK(in_min >= 6, "part %zu in group delta %u too small", i + 1, in_min);
    US_CHECK(in_slow * 4 < in_total, "part %zu: %zu of %zu in group deltas above 12 cycles", i + 1, in_slow, in_total);
    US_CHECK(gap_min >= 350 && gap_max <= 520, "part %zu group gap %u..%u out of range", i + 1, gap_min, gap_max);
    size_t bad = 0, first = 0;
    for (size_t k = 0; k < got_stream.size() && 0x3df + k < file.size(); k++) {
      if (got_stream[k] != file[0x3df + k]) { if (bad++ == 0) first = k; }
    }
    US_CHECK(bad == 0, "part %zu stream differs at %zu bytes, first at stream offset %zu (file offset 0x%zx)",
             i + 1, bad, first, 0x3df + first);
    US_CHECK(0x3df + got_stream.size() <= file.size(), "part %zu file shorter than stream", i + 1);
  }
  /* print progress lines only, add screens on failure */
  size_t at = 0;
  while ((at = rig.log.find("Part ", at)) != std::string::npos) {
    const size_t end = rig.log.find('\n', at);
    const std::string line = rig.log.substr(at, end - at);
    if (r.ok ? line.find("finished") != std::string::npos : true) printf("  %s\n", line.c_str());
    at = end;
  }
  if (!r.ok) printf("%s", rig.log.c_str());
}

} /* namespace */

int us_test_sidemu_update(void)
{
  US_TEST_BEGIN("host/sidemu_update");
  US_NEEDS_STOCK_ROMS("host/sidemu_update");

  test_names_and_order();
  test_validation();
  test_full_run();
  test_no_reboot_marker_lost();
  test_red_abort();
  test_fast_failure();
  test_verdict_mismatch();
  test_custom_list();
  test_realtime();
  test_timeout_and_cancel();
  test_real_prgs();

  US_TEST_END("host/sidemu_update");
}

US_TEST_MAIN(us_test_sidemu_update)

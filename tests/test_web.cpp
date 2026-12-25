/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_web.cpp
 * Browser backend, tested without a browser
 *
 * Web build: register writes go into a ring in the WASM heap and a page
 * drains it ~ the ring is plain C++, checked natively: entry layout, a page
 * that stops draining, and a tune drained frame by frame giving the same
 * registers and gaps as a traced run
 *
 * JavaScript and the WASM link need emscripten and node, see temp/tools/web_smoke.mjs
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

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "machine_harness.h"
#include "mos6581_8580.h"
#include "player.h"
#include "sid_trace.h"
#include "sid_web.h"
#include "test_common.h"
#include "tests.h"
#include "usplayer.h"

#ifndef US_TUNE_DIR
#define US_TUNE_DIR "../sid-tunes/favorites"
#endif

using namespace usbsid;
using namespace us_test;

namespace {

bool read_file(const char * path, std::vector<data_t> & out)
{
  FILE * f = fopen(path, "rb");
  if (f == nullptr) return false;
  fseek(f, 0, SEEK_END);
  const long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size <= 0) { fclose(f); return false; }
  out.resize(static_cast<size_t>(size));
  const size_t got = fread(out.data(), 1, out.size(), f);
  fclose(f);
  return got == out.size();
}

/* ---- what the page sees ------------------------------------------------- */
/* Drain loop as usplayer-web.js writes it: take everything between tail and head,
 * then put the new tail back.
 * Entries are read out of the byte array directly, the byte layout is the contract
 * with the JavaScript */

struct DrainedWrite { data_t reg; data_t value; uint16_t cycles; };

/**
 * @brief FNV-1a over a drained stream
 *
 * Same hash the node smoke test computes over the same tune ~ a differing number
 * means the emulation compiled to wasm differs from the one run in this test
 */
uint32_t stream_hash(const std::vector<DrainedWrite> & writes)
{
  uint32_t h = 2166136261u;
  for (const DrainedWrite & w : writes) {
    const uint8_t bytes[4] = { w.reg, w.value,
                               static_cast<uint8_t>(w.cycles >> 8),
                               static_cast<uint8_t>(w.cycles & 0xff) };
    for (uint8_t b : bytes) { h = (h ^ b) * 16777619u; }
  }
  return h;
}

uint32_t drain(WebSidBackend & backend, std::vector<DrainedWrite> & out)
{
  const uint32_t head = backend.head();
  const uint32_t tail = backend.tail();
  const uint8_t * ring = backend.ring_ptr();
  const uint32_t entries = backend.ring_entries();

  for (uint32_t i = tail; i != head; i++) {
    const uint8_t * e = &ring[(i % entries) * WebSidBackend::kEntryBytes];
    out.push_back({ e[0], e[1],
                    static_cast<uint16_t>((e[2] << 8) | e[3]) });
  }
  backend.set_tail(head);
  return head - tail;
}

/* ---- the ring alone ----------------------------------------------------- */

int test_ring_shape(void)
{
  WebSidBackend backend;

  US_CHECK_EQ_U(backend.head(), 0u, "a fresh ring is empty");
  US_CHECK_EQ_U(backend.pending(), 0u, "and nothing is pending");

  /* The gap sent is one short of the gap measured, the access costs the board a
     cycle, zero and one both send zero, unsigned wrapping would ask for a 65 ms pause mid tune */
  backend.write(0x18, 0x0f, 100);
  backend.write(0x01, 0x22, 1);
  backend.write(0x00, 0x33, 0);
  backend.write(0x24, 0x44, 0xffff);

  US_CHECK_EQ_U(backend.pending(), 4u, "four writes are pending");
  US_CHECK_EQ_U(backend.writes(), 4u, "and four were counted");

  std::vector<DrainedWrite> got;
  US_CHECK_EQ_U(drain(backend, got), 4u, "the page took four");
  US_CHECK_EQ_U(backend.pending(), 0u, "which emptied the ring");

  US_CHECK_EQ_U(got[0].reg, 0x18u, "register of the first write");
  US_CHECK_EQ_U(got[0].value, 0x0fu, "value of the first write");
  US_CHECK_EQ_U(got[0].cycles, 100u, "a gap of 100 is sent as 100");
  US_CHECK_EQ_U(got[1].cycles, 1u, "a gap of 1 is sent as 1");
  US_CHECK_EQ_U(got[2].cycles, 0u, "a gap of 0 does not wrap");
  US_CHECK_EQ_U(got[3].reg, 0x24u, "the second chip keeps its register");
  US_CHECK_EQ_U(got[3].cycles, 0xffffu, "the widest gap survives");

  /* A frame boundary is a flush, it moves no writes */
  const uint32_t head_before = backend.head();
  backend.flush();
  US_CHECK_EQ_U(backend.flushes(), 1u, "the flush was counted");
  US_CHECK_EQ_U(backend.head(), head_before, "and queued nothing");

  /* Silencing drops what is queued ~ the reset the page sends is not stuck behind a burst of a stopped tune */
  backend.write(0x04, 0x21, 10);
  backend.reset_hardware();
  US_CHECK_EQ_U(backend.pending(), 0u, "silencing dropped the backlog");
  US_CHECK_EQ_U(backend.resets(), 1u, "and asked the page to reset");

  /* Gaps too wide to carry with a write are counted and dropped like the desktop backend does, the page keeps real time */
  backend.wait(50000);
  US_CHECK_EQ_U(backend.cycles_waited(), 50000u, "the wait was counted");
  US_CHECK_EQ_U(backend.pending(), 0u, "and queued nothing");

  /* Reads cannot be answered, the ring only goes one way */
  US_CHECK_EQ_U(backend.read(0x1b, 10), 0xffu, "a read answers open bus");
  US_CHECK_EQ_U(backend.reads(), 1u, "and is counted");

  return 0;
}

int test_ring_overflow(void)
{
  WebSidBackend backend;
  const uint32_t cap = backend.ring_entries();

  for (uint32_t i = 0; i < cap + 100; i++) {
    backend.write(static_cast<data_t>(i & 0x1f), static_cast<data_t>(i), 4);
  }

  US_CHECK_EQ_U(backend.pending(), cap, "the ring holds its capacity");
  US_CHECK_EQ_U(backend.drops(), 100u, "and counted every write it lost");
  US_CHECK_EQ_U(backend.writes(), cap + 100, "all of them were seen");

  /* What survived is the oldest run, unbroken ~ dropping the newest keeps the stream in order,
     overwriting the oldest would leave the page draining entries from two parts of the tune */
  std::vector<DrainedWrite> got;
  drain(backend, got);
  US_CHECK_EQ_U(got.size(), cap, "the page took the whole ring");
  bool ordered = true;
  for (uint32_t i = 0; i < cap; i++) {
    if (got[i].value != static_cast<data_t>(i)) { ordered = false; break; }
  }
  US_CHECK(ordered, "and they came out in the order they were written");

  return 0;
}

int test_ring_wraps(void)
{
  WebSidBackend backend;
  const uint32_t cap = backend.ring_entries();
  const uint32_t total = cap * 3 + 17; /* past the index wrap, three times */

  std::vector<DrainedWrite> got;
  for (uint32_t i = 0; i < total; i++) {
    backend.write(static_cast<data_t>(i & 0x1f), static_cast<data_t>(i & 0xff),
                  static_cast<uint16_t>((i % 300) + 1));
    if ((i % 97) == 0) drain(backend, got); /* the page, draining as it goes */
  }
  drain(backend, got);

  US_CHECK_EQ_U(got.size(), total, "every write came through");
  US_CHECK_EQ_U(backend.drops(), 0u, "a page that drains loses nothing");

  bool intact = true;
  for (uint32_t i = 0; i < total; i++) {
    const uint16_t want = static_cast<uint16_t>((i % 300) + 1); /* as given */
    if (got[i].reg != static_cast<data_t>(i & 0x1f) ||
        got[i].value != static_cast<data_t>(i & 0xff) ||
        got[i].cycles != want) {
      intact = false;
      printf("  entry %u: $%02x:%02x [C]%u\n", i, got[i].reg, got[i].value,
             got[i].cycles);
      break;
    }
  }
  US_CHECK(intact, "registers, values and gaps survive the index wrapping");

  return 0;
}

/* ---- a real tune, drained frame by frame -------------------------------- */

/**
 * @brief The web path against the reference path, event for event
 *
 * Two identically built machines play the same tune, one recording into a trace
 * and one filling the ring, drained once a frame like the page does.
 * Catches a wrongly drained ring, a wrong byte order in an entry or the access
 * cycle subtracted twice
 */
int test_tune_through_the_ring(void)
{
  const char * path = US_TUNE_DIR "/psid/Aint_Somebody.sid";
  std::vector<data_t> bytes;
  if (!read_file(path, bytes)) {
    printf("  skipped the tune comparison, no tune available\n");
    return 0;
  }

  const uint32_t frames = 50; /* a second of PAL */

  /* the reference: what the emulation produced */
  std::vector<TraceSidBackend::Event> buffer(200000);
  TraceSidBackend trace(buffer.data(), buffer.size());
  TestC64 traced;
  traced.machine.set_sid_backend(trace);
  Player reference(traced.machine);
  US_CHECK(reference.load_sid(bytes.data(), bytes.size()), "the tune loads");
  US_CHECK(reference.init_tune(0), "and initialises");
  trace.reset();
  reference.run_frames(frames);

  /* the web path: the same tune, drained once a frame */
  WebSidBackend backend;
  TestC64 web;
  web.machine.set_sid_backend(backend);
  Player player(web.machine);
  US_CHECK(player.load_sid(bytes.data(), bytes.size()), "it loads again");
  US_CHECK(player.init_tune(0), "and initialises again");
  backend.reset();

  std::vector<DrainedWrite> got;
  uint32_t drains = 0;
  for (uint32_t f = 0; f < frames; f++) {
    player.run_frame();
    drain(backend, got);
    ++drains;
  }

  US_CHECK_EQ_U(drains, frames, "one drain per frame");
  US_CHECK_EQ_U(backend.flushes(), frames, "one flush per frame");
  US_CHECK_EQ_U(backend.drops(), 0u, "nothing was dropped");

  size_t expected = 0;
  for (size_t i = 0; i < trace.count(); i++) {
    if (trace.at(i).kind == 'w') ++expected;
  }
  printf("  %u frames: %zu writes traced, %zu drained, %u waits, hash %08x\n",
         frames, expected, got.size(),
         static_cast<unsigned>(backend.cycles_waited()), stream_hash(got));

  US_CHECK(expected > 100, "the tune wrote a useful number of registers");
  US_CHECK_EQ_U(got.size(), expected, "the ring carried every write");

  size_t n = 0;
  bool same = true;
  for (size_t i = 0; i < trace.count() && n < got.size(); i++) {
    const TraceSidBackend::Event & e = trace.at(i);
    if (e.kind != 'w') continue;
    /* Straight through, the access cycle came off upstream in cycles_since_last_event(),
       the ring carries what the trace saw */
    const uint16_t want = e.delta;
    if (got[n].reg != e.reg || got[n].value != e.value ||
        got[n].cycles != want) {
      same = false;
      printf("  write %zu: ring $%02x:%02x [C]%u, trace $%02x:%02x [C]%u\n",
             n, got[n].reg, got[n].value, got[n].cycles, e.reg, e.value, want);
      break;
    }
    ++n;
  }
  US_CHECK(same, "every drained write matches the traced one");

  return 0;
}

/* ---- FM/OPL park -------------------------------------------------------- */

/**
 * @brief Unclaimed FM/OPL writes reach the ring as regs $80 and $90.
 *
 * The page packs those two into ASID 0x60. Real chip 5+ registers below the
 * park stay dropped.
 */
int test_fmopl_park(void)
{
  Bus bus;
  WebSidBackend backend;
  Mos6581_8580 sid(bus, backend);
  sid.config().count = 1;
  sid.config().base[0] = 0xd400;
  sid.config().fmopl_sid = -1;

  bus.run(1);
  sid.io_write(0xdf40, 0x20);
  sid.io_write(0xdf50, 0xa5);

  std::vector<DrainedWrite> got;
  US_CHECK_EQ_U(drain(backend, got), 2u, "both unclaimed FM/OPL writes are queued");
  if (got.size() == 2) {
    US_CHECK_EQ_U(got[0].reg, 0x80u, "$df40 is ring reg $80");
    US_CHECK_EQ_U(got[0].value, 0x20u, "with its value");
    US_CHECK_EQ_U(got[1].reg, 0x90u, "$df50 is ring reg $90");
    US_CHECK_EQ_U(got[1].value, 0xa5u, "with its value");
  }

  /* chip 5 and up, below the park: still dropped */
  backend.write(0x80, 0x11, 1);
  backend.write(0x1df, 0x22, 1);
  US_CHECK_EQ_U(backend.pending(), 0u, "chip 5+ registers are still dropped");

  /* the park addresses directly */
  backend.write(0x1e0, 0x33, 1);
  backend.write(0x1f0, 0x44, 1);
  got.clear();
  drain(backend, got);
  US_CHECK_EQ_U(got.size(), 2u, "park regs queue directly too");
  if (got.size() == 2) {
    US_CHECK_EQ_U(got[0].reg, 0x80u, "$1e0 maps to $80");
    US_CHECK_EQ_U(got[1].reg, 0x90u, "$1f0 maps to $90");
  }
  return 0;
}

/* ---- what the page asks the C API for ------------------------------------ */

/**
 * @brief The queries the wall clock pump is paced by
 *
 * The page steps whole frames against real time and needs the tune frame rate
 * and region (for the device SID clock).
 * PAL is 50.125 frames a second, a page that rounds to 50 drifts a whole frame
 * every eight seconds
 */
int test_api_queries(void)
{
  const char * path = US_TUNE_DIR "/psid/Aint_Somebody.sid";
  std::vector<data_t> bytes;
  if (!read_file(path, bytes)) {
    printf("  skipped the API queries, no tune available\n");
    return 0;
  }

  load_sidtune(bytes.data(), static_cast<int>(bytes.size()), 0);
  US_CHECK(usplayer_loaded(), "the tune loaded through the C API");
  US_CHECK(usplayer_is_prg() == false, "and it is not a program");
  US_CHECK(usplayer_songs() >= 1, "it has at least one song");

  const double hz = usplayer_refresh_hz();
  const uint32_t clock = usplayer_clock_hz();
  printf("  %s, %u song%s, %u Hz clock, %.3f frames/s\n",
         usplayer_tune_name(), usplayer_songs(),
         usplayer_songs() == 1 ? "" : "s", clock, hz);

  if (usplayer_is_pal()) {
    US_CHECK_EQ_U(clock, 985248u, "a PAL tune asks for the PAL clock");
    US_CHECK(hz > 50.1 && hz < 50.2, "PAL is 50.125 frames a second, not 50");
  } else {
    US_CHECK(clock > 1000000u, "an NTSC tune asks for an NTSC clock");
    US_CHECK(hz > 59.7 && hz < 60.0, "NTSC is 59.83 frames a second, not 60");
  }

  /* Rubbish does not leave a stale tune looking loaded, the page fallback
     "not a SID, try it as a program" depends on it */
  std::vector<data_t> junk(400, 0x5a);
  load_sidtune(junk.data(), static_cast<int>(junk.size()), 0);
  US_CHECK(usplayer_loaded() == false, "a file that is not a SID is refused");

  stop_sidplayer();
  return 0;
}

/* ---- the VIC chip choice ------------------------------------------------- */

/* PSID header flags, bits 2 and 3 */
constexpr data_t kAnyStandard = 0x00;
constexpr data_t kPalTune = 0x04;
constexpr data_t kNtscTune = 0x08;

/* Board clock index of the last request, -1 for none */
int g_asked_clock = -1;
void note_clock(int index, bool) { g_asked_clock = index; }

/** @brief Load a one song PSID with given video flags through the C API, init and play it */
void load_flagged(data_t video_flags)
{
  std::vector<data_t> file(0x7c + 4, 0);
  memcpy(file.data(), "PSID", 4);
  file[0x05] = 0x02;
  file[0x07] = 0x7c;
  file[0x08] = 0x10; file[0x0a] = 0x10; file[0x0c] = 0x10; file[0x0d] = 0x03;
  file[0x0f] = 0x01; file[0x11] = 0x01;
  file[0x77] = video_flags;
  file[0x78] = 0x04; file[0x79] = 0x02;
  file[0x7c] = 0x60;
  load_sidtune(file.data(), static_cast<int>(file.size()), 0);
  init_sidplayer();
  start_sidplayer(false);
}

/** @brief Load a program of one RTS at $c000 through the C API */
void load_rts_program(void)
{
  data_t prg[] = { 0x00, 0xc0, 0x60 };
  load_prg(prg, sizeof(prg), false);
}

int test_vic_chip_choice(void)
{
  struct Chip { const char * name; uint32_t clock_hz; uint32_t cycles; int board_clock; };
  const Chip chips[] = {
    { "6569",      985248, 63 * 312, 1 },
    { "6569r1",    985248, 63 * 312, 1 },
    { "6569r5",    985248, 63 * 312, 1 },
    { "8565",      985248, 63 * 312, 1 },
    { "6572",     1023440, 65 * 312, 3 },
    { "6567",     1022727, 65 * 263, 2 },
    { "6567r56a", 1022727, 64 * 262, 2 },
    { "8562",     1022727, 65 * 263, 2 },
  };
  void (* const before)(int, bool) = us_apply_clockrate;
  us_apply_clockrate = &note_clock;

  /* Without a choice each tune picks its chip */
  usplayer_upload_start();
  US_CHECK_EQ_STR(usplayer_vic_chip(), "", "no chip without a loaded file");
  load_flagged(kPalTune);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6569", "a PAL tune");
  load_flagged(kNtscTune);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6567", "an NTSC tune");
  load_rts_program();
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6567", "a program keeps chip of last tune");
  load_flagged(kAnyStandard);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6569", "a tune without a standard is PAL");

  /* Each chip: name, clock, frame rate, board clock and the frames that run */
  for (const Chip & c : chips) {
    US_CHECK(usplayer_set_vic_chip(c.name), "%s is a chip", c.name);
    g_asked_clock = -1;
    load_flagged(kAnyStandard);
    US_CHECK_EQ_STR(usplayer_vic_chip(), c.name, "a tune plays on the chosen chip");
    US_CHECK_EQ_U(usplayer_clock_hz(), c.clock_hz, c.name);
    US_CHECK_EQ_U(static_cast<uint32_t>(usplayer_refresh_hz() * 1000.0),
                  static_cast<uint32_t>(c.clock_hz * 1000.0 / c.cycles), c.name);
    US_CHECK_EQ_U(g_asked_clock, c.board_clock, c.name);
    for (int i = 0; i < 10; i++) loop_sidplayer();
    US_CHECK_EQ_U(usplayer_frames(), 10u, c.name);
    load_rts_program();
    US_CHECK_EQ_STR(usplayer_vic_chip(), c.name, "a program plays on the chosen chip");
  }

  /* A tune that asks for the other standard plays on its default chip */
  US_CHECK(usplayer_set_vic_chip("6567R56A"), "upper case is read too");
  load_flagged(kPalTune);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6569", "a PAL tune refuses an NTSC chip");
  load_flagged(kAnyStandard);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6567r56a", "choice is kept for following tune");
  load_flagged(kPalTune);
  load_rts_program();
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6567r56a", "a program after it takes the choice");
  US_CHECK(usplayer_set_vic_chip("8565"), "8565 is a chip");
  load_flagged(kNtscTune);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6567", "an NTSC tune refuses a PAL chip");
  load_flagged(kPalTune);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "8565", "a PAL tune takes it");

  /* A choice waits for the following load, an unknown name changes nothing */
  US_CHECK(usplayer_set_vic_chip("6572"), "6572 is a chip");
  US_CHECK_EQ_STR(usplayer_vic_chip(), "8565", "the loaded tune keeps its chip");
  US_CHECK(usplayer_set_vic_chip("6581") == false, "6581 is no VIC chip");
  load_flagged(kAnyStandard);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6572", "an unknown name keeps the choice");

  /* Back to automatic, nothing of a chosen chip stays */
  US_CHECK(usplayer_set_vic_chip(""), "empty is automatic");
  load_rts_program();
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6569", "a program drops the chosen chip");
  load_flagged(kNtscTune);
  US_CHECK(usplayer_set_vic_chip("8562"), "8562 is a chip");
  load_flagged(kAnyStandard);
  US_CHECK(usplayer_set_vic_chip(nullptr), "null is automatic");
  load_rts_program();
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6569", "default chip of the last tune, not 8562");
  load_flagged(kNtscTune);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6567", "an NTSC tune, automatic");
  load_flagged(kAnyStandard);
  US_CHECK_EQ_STR(usplayer_vic_chip(), "6569", "a tune without a standard, automatic");

  stop_sidplayer();
  us_apply_clockrate = before;
  return 0;
}

/* ---- a program after a tune ---------------------------------------------- */

/** @brief Version 4 header of a two song tune with name, author and release filled in */
std::vector<data_t> named_header(const char * magic)
{
  std::vector<data_t> file(0x7c, 0);
  memcpy(file.data(), magic, 4);
  file[0x05] = 0x04;
  file[0x07] = 0x7c;
  file[0x0f] = 0x02; file[0x11] = 0x01;
  memcpy(&file[0x16], "Title", 5);
  memcpy(&file[0x36], "Author", 6);
  memcpy(&file[0x56], "Released", 8);
  return file;
}

int test_program_after_tune(void)
{
  /* Three SID PSID, init and play are one RTS at $1000 */
  std::vector<data_t> tune = named_header("PSID");
  tune[0x08] = 0x10; tune[0x0a] = 0x10; tune[0x0c] = 0x10;
  tune[0x77] = kNtscTune;
  tune[0x7a] = 0x42; tune[0x7b] = 0x44;
  tune.push_back(0x60);

  usplayer_upload_start();
  usplayer_upload_feed(tune.data(), tune.size());
  usplayer_upload_finish_song(2);
  init_sidplayer();
  US_CHECK_EQ_STR(usplayer_tune_name(), "Title", "the tune has a name");
  US_CHECK_EQ_U(usplayer_sid_count(), 3u, "the tune asks for three chips");
  US_CHECK_EQ_U(usplayer_song(), 2u, "second song");
  US_CHECK_EQ_U(usplayer_start_mode(), USP_START_DRIVER, "started by the driver");
  const usbsid::SidConfig & layout = usbsid::usplayer_machine().sid().config();
  US_CHECK_EQ_U(layout.count, 3u, "three chips wired up");

  load_rts_program();
  US_CHECK_EQ_U(layout.count, 1u, "a program gets one chip, not those of the tune");
  US_CHECK_EQ_U(layout.base[1], 0u, "nothing at $d420");
  US_CHECK_EQ_U(layout.base[2], 0u, "nor at $d440");
  US_CHECK_EQ_STR(usplayer_tune_name(), "", "a program has no name");
  US_CHECK_EQ_STR(usplayer_tune_author(), "", "a program has no author");
  US_CHECK_EQ_STR(usplayer_tune_released(), "", "a program has no release");
  US_CHECK_EQ_U(usplayer_song(), 1u, "a program is on song one");
  US_CHECK_EQ_U(usplayer_songs(), 1u, "a program has one song");
  US_CHECK_EQ_U(usplayer_sid_count(), 1u, "a program lists one chip");
  US_CHECK_EQ_U(usplayer_sid_addr(0), 0xd400u, "at $d400");
  US_CHECK_EQ_U(usplayer_sid_addr(1), 0u, "no second chip");
  US_CHECK_EQ_U(usplayer_video_known(), 0, "a program states no video standard");
  US_CHECK_EQ_U(usplayer_start_mode(), USP_START_PRG, "started as a program");

  /* An RSID holding a BASIC program is a program with a header */
  std::vector<data_t> basic = named_header("RSID");
  basic[0x77] = 0x02;
  const data_t program[] = { 0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x80, 0x00, 0x00, 0x00 };
  basic.insert(basic.end(), program, program + sizeof(program));
  load_sidtune(basic.data(), static_cast<int>(basic.size()), 0);
  init_sidplayer();
  US_CHECK_EQ_STR(usplayer_tune_name(), "Title", "a BASIC tune keeps its name");
  US_CHECK_EQ_STR(usplayer_tune_author(), "Author", "and its author");
  US_CHECK_EQ_U(usplayer_songs(), 2u, "and its songs");
  US_CHECK_EQ_U(usplayer_start_mode(), USP_START_BASIC, "started by RUN");

  /* A chosen number of chips survives a tune */
  usplayer_set_prg_sids(2);
  load_sidtune(tune.data(), static_cast<int>(tune.size()), 0);
  init_sidplayer();
  US_CHECK_EQ_U(layout.count, 3u, "tune layout");
  load_rts_program();
  US_CHECK_EQ_U(layout.count, 2u, "chosen program layout");
  US_CHECK_EQ_U(layout.base[1], 0xd420u, "second chip at $d420");
  usplayer_set_prg_sids(1);

  stop_sidplayer();
  return 0;
}

} /* namespace */

int us_test_web(void)
{
  us_test_failures = 0;
  us_test_checks = 0;
  US_TEST_BEGIN("web backend");

  test_ring_shape();
  test_ring_overflow();
  test_ring_wraps();
  test_fmopl_park();
  test_tune_through_the_ring();
  test_api_queries();
  test_vic_chip_choice();
  test_program_after_tune();

  US_TEST_END("web backend");
}

US_TEST_MAIN(us_test_web)

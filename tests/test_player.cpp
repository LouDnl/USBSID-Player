/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_player.cpp
 * PSID and RSID parsing, the driver install and a tune that runs and writes
 * SID registers, headless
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
#include <cstring>
#include <vector>

#include "machine_harness.h"
#include "boot_image.h"
#include "player.h"
#include "sid_trace.h"
#include "sidfile.h"
#include "test_common.h"
#include "tests.h"

#ifndef US_TUNE_DIR
#define US_TUNE_DIR "../sid-tunes/favorites"
#endif

using namespace usbsid;
using namespace us_test;

namespace {

/* ---- a hand built PSID header ------------------------------------------- */

int test_parse_synthetic(void)
{
  /* A minimal version 2 PSID: two subtunes, load $1000, init $1000,
   * play $1003, CIA driven for song 2. */
  std::vector<data_t> file(0x7c + 4, 0);
  memcpy(file.data(), "PSID", 4);
  file[0x05] = 0x02;                  /* version 2 */
  file[0x07] = 0x7c;                  /* data offset */
  file[0x08] = 0x10; file[0x09] = 0x00; /* load $1000 */
  file[0x0a] = 0x10; file[0x0b] = 0x00; /* init $1000 */
  file[0x0c] = 0x10; file[0x0d] = 0x03; /* play $1003 */
  file[0x0f] = 0x02;                  /* two songs */
  file[0x11] = 0x02;                  /* default song 2 */
  file[0x15] = 0x02;                  /* speed: song 2 uses a CIA */
  memcpy(&file[0x16], "Test Tune", 9);
  memcpy(&file[0x36], "Nobody", 6);
  memcpy(&file[0x56], "2026", 4);
  file[0x77] = 0x04;                  /* flags: built for PAL */
  file[0x78] = 0x04;                  /* driver may go at page 4 */
  file[0x79] = 0x02;
  file[0x7c] = 0x60;                  /* the "tune": rts */

  SidFile tune;
  US_CHECK(sidfile_parse(file.data(), file.size(), tune), "the header parses");
  US_CHECK(tune.valid, "and is marked valid");
  US_CHECK(tune.is_rsid == false, "it is a PSID");
  US_CHECK_EQ_U(tune.version, 2u, "version 2");
  US_CHECK_EQ_U(tune.load_addr, 0x1000u, "load address");
  US_CHECK_EQ_U(tune.init_addr, 0x1000u, "init address");
  US_CHECK_EQ_U(tune.play_addr, 0x1003u, "play address");
  US_CHECK_EQ_U(tune.songs, 2u, "two songs");
  US_CHECK_EQ_U(tune.start_song, 2u, "default song");
  US_CHECK_EQ_STR(tune.name, "Test Tune", "title");
  US_CHECK_EQ_STR(tune.author, "Nobody", "author");
  US_CHECK(tune.video_known, "the video standard is known");
  US_CHECK(tune.video_model == VideoModel::Pal6569, "and it is PAL");
  US_CHECK(tune.song_uses_cia(2), "song 2 is CIA driven");
  US_CHECK(tune.song_uses_cia(1) == false, "song 1 is raster driven");
  US_CHECK_EQ_U(tune.data_size, 4u, "the payload is what follows the header");

  /* rubbish is rejected */
  std::vector<data_t> junk(200, 0x55);
  SidFile bad;
  US_CHECK(sidfile_parse(junk.data(), junk.size(), bad) == false,
           "a file with no magic is rejected");
  US_CHECK(sidfile_parse(file.data(), 4, bad) == false, "a truncated file too");

  return 0;
}

/* ---- the CIA1 timer the driver is entered with --------------------------- */

/* Load a one song raster PSID flagged for the given video standard, return the CIA1 timer A latch after the driver setup */
static uint16_t cia1_latch_after_setup(uint8_t video_flags)
{
  std::vector<data_t> file(0x7c + 4, 0);
  memcpy(file.data(), "PSID", 4);
  file[0x05] = 0x02;                  /* version 2 */
  file[0x07] = 0x7c;                  /* data offset */
  file[0x08] = 0x10; file[0x09] = 0x00; /* load $1000 */
  file[0x0a] = 0x10; file[0x0b] = 0x00; /* init $1000 */
  file[0x0c] = 0x10; file[0x0d] = 0x03; /* play $1003 */
  file[0x0f] = 0x01;                  /* one song */
  file[0x11] = 0x01;                  /* default song 1 */
  file[0x77] = video_flags;           /* flags bits 2-3: video standard */
  file[0x78] = 0x04;                  /* driver may go at page 4 */
  file[0x79] = 0x02;
  file[0x7c] = 0x60;                  /* the "tune": rts */

  TestC64 c64;
  Player player(c64.machine);
  if (!player.load_sid(file.data(), file.size())) return 0;
  if (!player.init_tune(0)) return 0;
  return c64.machine.cia1().latch_a();
}

/* Video model after loading a one song PSID with the given flags, on a machine preset to NTSC */
static VideoModel model_after_load(uint8_t video_flags, bool keep, VideoModel model = VideoModel::Ntsc6567R8)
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

  TestC64 c64(model);
  Player player(c64.machine);
  player.keep_video_model(keep);
  if (!player.load_sid(file.data(), file.size())) return VideoModel::Count;
  return c64.machine.video_model();
}

int test_unspecified_clock_is_pal(void)
{
  US_CHECK(model_after_load(0x00, false) == VideoModel::Pal6569,
           "an unspecified clock gives PAL after an NTSC machine");
  US_CHECK(model_after_load(0x08, false) == VideoModel::Ntsc6567R8,
           "a tune that states NTSC keeps NTSC");
  US_CHECK(model_after_load(0x00, true) == VideoModel::Ntsc6567R8,
           "a forced model survives an unspecified clock");

  /* A forced chip goes with tunes of its own standard */
  const VideoModel c64c = VideoModel::Pal8565;
  US_CHECK(model_after_load(0x00, true, c64c) == c64c, "a forced chip survives an unspecified clock");
  US_CHECK(model_after_load(0x04, true, c64c) == c64c, "a forced chip survives a tune of its standard");
  US_CHECK(model_after_load(0x08, true, c64c) == VideoModel::Ntsc6567R8, "a tune of the other standard gets its default chip");
  US_CHECK(model_after_load(0x04, true, VideoModel::Ntsc6567R8) == VideoModel::Pal6569, "forced NTSC gives way to a PAL tune");
  US_CHECK(model_after_load(0x04, false, c64c) == VideoModel::Pal6569, "a chip that is not forced does not stay");
  return 0;
}

int test_cia1_default_timer(void)
{
  /* $4025 for PAL and $4295 for NTSC */
  US_CHECK_EQ_U(cia1_latch_after_setup(0x04), 0x4025u, "PAL CIA1 timer A latch is $4025");
  US_CHECK_EQ_U(cia1_latch_after_setup(0x08), 0x4295u, "NTSC CIA1 timer A latch is $4295");
  return 0;
}

/* ---- v5 SID count against the generated addresses ----------------------- */

/* Parse a minimal v5 header with the given multiSidConfig and start byte. */
bool parse_v5_multi(uint8_t multi_cfg, uint8_t start_byte, SidFile & tune)
{
  std::vector<data_t> file(0x7c + 4, 0);
  memcpy(file.data(), "PSID", 4);
  file[0x05] = 0x05;                  /* version 5 */
  file[0x07] = 0x7c;                  /* data offset */
  file[0x08] = 0x10;                  /* load $1000 */
  file[0x0a] = 0x10;                  /* init $1000 */
  file[0x0c] = 0x10; file[0x0d] = 0x03; /* play $1003 */
  file[0x0f] = 0x01;                  /* one song */
  file[0x11] = 0x01;                  /* default song 1 */
  file[0x7a] = multi_cfg;
  file[0x7b] = start_byte;
  file[0x7c] = 0x60;                  /* the "tune": rts */
  return sidfile_parse(file.data(), file.size(), tune);
}

int test_v5_sid_count(void)
{
  SidFile t;

  /* total 0 and 1 are a single SID */
  US_CHECK(parse_v5_multi(0x30, 0x00, t), "count 0 parses");
  US_CHECK_EQ_U(t.sid_count, 1u, "count 0 is one SID");
  US_CHECK(parse_v5_multi(0x31, 0x00, t), "count 1 parses");
  US_CHECK_EQ_U(t.sid_count, 1u, "count 1 is one SID");

  /* cfg 3, step $100: $D400 $D500 $D600 $D700 $DE00 $DF00, then past $DFE0 */
  US_CHECK(parse_v5_multi(0x36, 0x00, t), "cfg 3 count 6 parses");
  US_CHECK_EQ_U(t.sid_count, 6u, "cfg 3 count 6 yields six SIDs");
  US_CHECK_EQ_U(t.sid_addr[5], 0xdf00u, "the sixth lands at $DF00");
  US_CHECK(parse_v5_multi(0x37, 0x00, t) == false, "cfg 3 count 7 is rejected");

  /* cfg 3 with SID #2 override at $DE00: $DF00 is the last valid address */
  US_CHECK(parse_v5_multi(0x33, 0xe0, t), "cfg 3 start $DE00 count 3 parses");
  US_CHECK_EQ_U(t.sid_count, 3u, "cfg 3 start $DE00 count 3 yields three SIDs");
  US_CHECK(parse_v5_multi(0x34, 0xe0, t) == false,
           "cfg 3 start $DE00 count 4 is rejected");

  /* cfg 3 with SID #2 override at $DF00: the following address is past $DFE0 */
  US_CHECK(parse_v5_multi(0x32, 0xf0, t), "cfg 3 start $DF00 count 2 parses");
  US_CHECK_EQ_U(t.sid_count, 2u, "cfg 3 start $DF00 count 2 yields two SIDs");
  US_CHECK(parse_v5_multi(0x33, 0xf0, t) == false,
           "cfg 3 start $DF00 count 3 is rejected");

  /* cfg 6, steps $100 and $300: $D400 $D500 $DE00 $DF00, then past $DFE0 */
  US_CHECK(parse_v5_multi(0x64, 0x00, t), "cfg 6 count 4 parses");
  US_CHECK_EQ_U(t.sid_count, 4u, "cfg 6 count 4 yields four SIDs");
  US_CHECK(parse_v5_multi(0x65, 0x00, t) == false, "cfg 6 count 5 is rejected");

  /* reserved configurations generate no further SID */
  US_CHECK(parse_v5_multi(0x72, 0x00, t) == false, "reserved cfg 7 count 2 is rejected");
  US_CHECK(parse_v5_multi(0xf2, 0x00, t) == false, "reserved cfg 15 count 2 is rejected");

  return 0;
}

/* ---- real tunes ---------------------------------------------------------- */

struct TuneCase { const char * path; const char * label; };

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

int test_real_tunes(void)
{
  const TuneCase tunes[] = {
    { US_TUNE_DIR "/rsid/Afterburner.sid", "Afterburner (RSID)" },
    { US_TUNE_DIR "/rsid/Antarctic_Burial.sid", "Antarctic Burial (RSID)" },
    { US_TUNE_DIR "/rsid/50Kent_in_da_Club.sid", "50Kent (RSID)" },
    { US_TUNE_DIR "/psid/A2_Arcade_Memories_3SID.sid", "Arcade Memories (3SID)" },
  };

  for (const TuneCase & t : tunes) {
    std::vector<data_t> bytes;
    if (!read_file(t.path, bytes)) {
      printf("  skipped %s (not readable)\n", t.label);
      continue;
    }

    SidFile tune;
    ++us_test_checks;
    if (!sidfile_parse(bytes.data(), bytes.size(), tune)) {
      ++us_test_failures;
      printf("  FAIL %s does not parse\n", t.label);
      continue;
    }

    printf("  %-24s %s v%u, %u song%s, load $%04x-$%04x, init $%04x, "
           "play $%04x, %u SID%s, %s\n",
           t.label, tune.is_rsid ? "RSID" : "PSID", tune.version,
           tune.songs, tune.songs == 1 ? "" : "s",
           tune.load_addr, tune.load_last_addr, tune.init_addr, tune.play_addr,
           tune.sid_count, tune.sid_count == 1 ? "" : "s",
           tune.video_known
             ? vic_timing(tune.video_model).name : "video unspecified");

    US_CHECK(tune.songs >= 1, "at least one song");
    US_CHECK(tune.start_song >= 1 && tune.start_song <= tune.songs,
             "the default song is in range");
    US_CHECK(tune.load_addr >= 0x0100, "the load address is sane");
    US_CHECK(tune.data_size > 0, "there is a payload");
  }

  return 0;
}

/* ---- a tune that actually runs ------------------------------------------ */

int test_tune_runs(void)
{
  const char * path = US_TUNE_DIR "/rsid/50Kent_in_da_Club.sid";
  std::vector<data_t> bytes;
  if (!read_file(path, bytes)) {
    printf("  skipped the playback test, no tune available\n");
    return 0;
  }

  TestC64 c64;
  std::vector<TraceSidBackend::Event> buffer(200000);
  TraceSidBackend trace(buffer.data(), buffer.size());
  c64.machine.set_sid_backend(trace);

  Player player(c64.machine);
  US_CHECK(player.load_sid(bytes.data(), bytes.size()), "the tune loads");
  US_CHECK(player.init_tune(0), "and initialises");

  printf("  driver installed at $%04x, playing song %u of %u\n",
         player.driver_address(), player.song(), player.songs());

  trace.reset();
  player.run_frames(50); /* one second of PAL */

  unsigned writes = 0, flushes = 0;
  data_t volume_seen = 0;
  for (size_t i = 0; i < trace.count(); i++) {
    const TraceSidBackend::Event & e = trace.at(i);
    if (e.kind == 'w') {
      ++writes;
      if (e.reg == 0x18) volume_seen = e.value;
    }
    if (e.kind == 'f') ++flushes;
  }

  printf("  50 frames produced %u SID writes and %u flushes\n", writes, flushes);
  US_CHECK(writes > 100, "the tune wrote a useful number of registers");
  US_CHECK_EQ_U(flushes, 50u, "one flush per frame");
  US_CHECK(volume_seen != 0, "the tune set a volume");

  /* the first few writes, a change of behaviour shows in the log */
  unsigned shown = 0;
  for (size_t i = 0; i < trace.count() && shown < 5; i++) {
    if (trace.at(i).kind != 'w') continue;
    printf("    [W]$%02x:%02x [C]%5u\n",
           trace.at(i).reg, trace.at(i).value, trace.at(i).delta);
    ++shown;
  }

  /* subtunes */
  const uint16_t before = player.song();
  player.next_subtune();
  US_CHECK(player.song() != before || player.songs() == 1,
           "next subtune moved, or there was only one");
  player.previous_subtune();
  US_CHECK_EQ_U(player.song(), before, "previous subtune came back");

  player.run_frames(5);
  US_CHECK(player.playing(), "still playing after switching subtunes");

  return 0;
}

/* ---- the sweep listing --------------------------------------------------- */

int test_dir_listing(void)
{
  /* A sweep that lists nothing must not pass as skipped, listing has to be reliable and repeatable */
  namespace fs = std::filesystem;
  std::error_code ec;

  const fs::path root = fs::temp_directory_path(ec) / "usplayer-listing-test";
  fs::remove_all(root, ec);
  fs::create_directories(root, ec);
  if (ec) { printf("  skipped: no writable temp directory\n"); return 0; }

  std::vector<std::string> got;

  /* A directory that is not there is a machine without the collection. */
  US_CHECK(us_list_dir((root / "nothing-there").string().c_str(), ".sid", got)
             == UsDir::Missing, "a missing directory is reported");

  /* A directory that is there and yields nothing must be distinguishable from the one above */
  US_CHECK(us_list_dir(root.string().c_str(), ".sid", got) == UsDir::Empty,
           "an empty directory is not the same as a missing one");
  US_CHECK_EQ_U(got.size(), 0u, "nothing was listed from an empty directory");

  /* Files, sorted, only the extension asked for ~ written out of order on purpose, a failing sweep names the same tune on every machine */
  for (const char * name : { "b.sid", "a.sid", "c.SID", "notes.txt", "d.prg" }) {
    FILE * f = fopen((root / name).string().c_str(), "wb");
    if (f != nullptr) { fputc('x', f); fclose(f); }
  }
  US_CHECK(us_list_dir(root.string().c_str(), ".sid", got) == UsDir::Listed,
           "a directory with files is reported as listed");
  US_CHECK_EQ_U(got.size(), 3u, "three .sid files, and not the .txt or the .prg");
  if (got.size() == 3) {
    US_CHECK_EQ_STR(fs::path(got[0]).filename().string().c_str(), "a.sid",
                    "listed in order");
    US_CHECK_EQ_STR(fs::path(got[2]).filename().string().c_str(), "c.SID",
                    "the extension test is case insensitive");
  }

  /* Appends, one sweep can walk two directories into one list */
  const size_t before = got.size();
  us_list_dir(root.string().c_str(), ".prg", got);
  US_CHECK_EQ_U(got.size(), before + 1, "a second call appends");

  fs::remove_all(root, ec);
  return 0;
}

/* ---- how many tunes survive a few frames -------------------------------- */

int test_tune_sweep(void)
{
  /* Load every tune in the collection, run a second of each and report how many produced SID writes ~ a tune that stops writing hit a bug */
  static const char * const dirs[] = { US_TUNE_DIR "/psid", US_TUNE_DIR "/rsid" };

  unsigned total = 0, parsed = 0, played = 0, silent = 0;
  unsigned present = 0, empty = 0;
  std::vector<std::string> files;

  for (const char * dir : dirs) {
    switch (us_list_dir(dir, ".sid", files)) {
      case UsDir::Missing: break;
      case UsDir::Empty:   ++present; ++empty;
                           printf("    empty: %s\n", dir); break;
      case UsDir::Listed:  ++present; break;
    }
  }

  for (const std::string & file : files) {
    const char * path = file.c_str();

    std::vector<data_t> bytes;
    if (!read_file(path, bytes)) continue;
    ++total;

    SidFile tune;
    if (!sidfile_parse(bytes.data(), bytes.size(), tune)) continue;
    ++parsed;

    TestC64 c64;
    NullSidBackend backend;
    c64.machine.set_sid_backend(backend);
    Player player(c64.machine);
    if (!player.load_sid(bytes.data(), bytes.size())) continue;
    if (!player.init_tune(0)) continue;

    backend.reset();
    /* Six seconds, several tunes unpack or wait a couple of seconds before their first register write */
    player.run_frames(300);

    if (backend.writes > 50) ++played;
    else { ++silent; printf("    silent: %s\n", path); }
  }

  printf("  %u tunes, %u parsed, %u played, %u silent\n",
         total, parsed, played, silent);

  /* No collection on this machine: the suite still runs and a skip is fine ~ a collection that is there and yields nothing is a broken harness, see us_list_dir() */
  if (present == 0) {
    ++us_test_checks;
    printf("  skipped the sweep, no tune directories on this machine\n");
    return 0;
  }
  US_CHECK_EQ_U(empty, 0u, "every tune directory that exists has tunes in it");
  US_CHECK(total > 0, "the sweep found tunes to run");
  if (total == 0) return us_test_failures;
  US_CHECK_EQ_U(parsed, total, "every tune in the collection parses");
  /* Every tune in the collection plays, one dropping out is a regression */
  US_CHECK_EQ_U(played, total, "every tune plays");

  return 0;
}

} /* namespace */

/* ---- the recorded boot state matches the ROMs --------------------------- */
/* src/player/boot_image.h = recorded C64 state once the KERNAL reached the BASIC prompt (saves 2 240 002 cycles per tune start) */
/* Generated file, checked against the real boot ~ regenerate with temp/tools/gen_boot_image.cpp after a ROM change in src/mem/roms */
int test_boot_image_matches_roms(void)
{
  TestC64 c64;
  NullSidBackend sink;
  c64.machine.set_sid_backend(sink);
  c64.machine.power_on();

  /* the boot, watched for in screen memory the way Player does it */
  static const data_t kReady[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2e };
  bool reached = false;
  for (uint64_t cycles = 0; cycles < 20000000ull && !reached; cycles += 5000) {
    c64.machine.run(5000);
    for (addr_t base = 0x0400; base < 0x07e2 && !reached; base++) {
      size_t i = 0;
      while (i < sizeof(kReady) &&
             c64.machine.ram().dma_read(static_cast<addr_t>(base + i)) == kReady[i]) {
        i++;
      }
      if (i == sizeof(kReady)) reached = true;
    }
  }
  US_CHECK(reached, "the KERNAL still boots to the BASIC prompt");
  if (!reached) return 0;

  const uint32_t line = c64.machine.vic().timing().cycles_per_line;
  const uint32_t phase = c64.machine.vic().raster() * line +
                         c64.machine.vic().cycle_in_line();
  US_CHECK_EQ_U(phase, kBootImagePhase,
                "and finishes at the point in the frame the table records");

  /* every byte both ways: nothing recorded that is missing, nothing there that is unrecorded */
  unsigned wrong = 0, missing = 0, count = 0;
  uint16_t next = 0;
  for (uint32_t addr = 0; addr < 0x10000; addr++) {
    const data_t value = c64.machine.ram().dma_read(static_cast<addr_t>(addr));
    const data_t blank = ((addr >> 6) & 1) ? 0xff : 0x00;
    const bool listed = (next < kBootImageCount) &&
                        (kBootImage[next].addr == addr);
    if (value != blank) {
      ++count;
      if (!listed) ++missing;
      else if (kBootImage[next].value != value) ++wrong;
    } else if (listed) {
      ++wrong; /* recorded a change that the boot does not make */
    }
    if (listed) ++next;
  }

  printf("  boot image: %u bytes of RAM, phase %u\n", count, phase);
  US_CHECK_EQ_U(missing, 0u, "every byte the boot changes is in the table");
  US_CHECK_EQ_U(wrong, 0u, "and every byte in the table has the right value");
  US_CHECK_EQ_U(next, kBootImageCount, "with nothing left over");

  return 0;
}

/* ---- header strings stay Windows-1252, converted only for display ------ */

int test_win1252_to_utf8(void)
{
  char out[kUtf8FieldSize];
  /* 0xe1 a-acute: two bytes. 0x80 euro sign: three ~ ASCII passes through */
  const char in[] = { 'M', 'i', 'h', static_cast<char>(0xe1), ' ',
                      static_cast<char>(0x80), 0 };
  win1252_to_utf8(in, out, sizeof(out));
  US_CHECK_EQ_STR(out, "Mih\xc3\xa1 \xe2\x82\xac", "a-acute and euro sign as UTF-8");

  /* truncation keeps whole characters */
  char small[4];
  win1252_to_utf8(in + 3, small, sizeof(small));
  US_CHECK_EQ_STR(small, "\xc3\xa1 ", "no half character at the end");

  /* the parser keeps the bytes the file stores */
  data_t file[0x7c] = { 0 };
  memcpy(file, "PSID", 4);
  file[5] = 2;              /* version 2 */
  file[7] = 0x7c;           /* data offset */
  file[0x0f] = 1;           /* one song */
  file[0x11] = 1;           /* start song */
  file[0x36] = 'M';
  file[0x37] = static_cast<data_t>(0xe1);
  std::vector<data_t> bytes(file, file + sizeof(file));
  bytes.push_back(0x00); bytes.push_back(0x10); bytes.push_back(0x60);
  SidFile tune;
  US_CHECK(sidfile_parse(bytes.data(), bytes.size(), tune), "synthetic tune parses");
  US_CHECK(static_cast<uint8_t>(tune.author[1]) == 0xe1, "author kept as Windows-1252");
  return 0;
}

int us_test_player(void)
{
  US_TEST_BEGIN("player");

  test_win1252_to_utf8();

#if US_EMBED_ROMS
  test_boot_image_matches_roms();
#endif
  test_parse_synthetic();
  test_cia1_default_timer();
  test_unspecified_clock_is_pal();
  test_v5_sid_count();
  test_real_tunes();
  test_tune_runs();
  test_dir_listing();
  test_tune_sweep();

  US_TEST_END("player");
}

US_TEST_MAIN(us_test_player)

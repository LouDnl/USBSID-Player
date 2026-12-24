/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_prg.cpp
 * Programs load and run like on a real machine
 *
 * The Acid800 CPU tests also run in test_cpu.cpp, poked into memory,
 * this test goes through the loader: booted machine, file at its load address,
 * BASIC told its end, RUN typed at the prompt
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
#include "player.h"
#include "prgfile.h"
#include "test_common.h"
#include "tests.h"

#ifndef US_TUNE_DIR
#define US_TUNE_DIR "../sid-tunes/favorites"
#endif

using namespace usbsid;
using namespace us_test;

namespace {

/* ---- the file formats ---------------------------------------------------- */

int test_parse(void)
{
  /* a plain PRG: load address, then bytes */
  {
    const data_t prg[] = { 0x00, 0xc0, 0xa9, 0x00, 0x60 };
    PrgFile f;
    US_CHECK(prgfile_parse(prg, sizeof(prg), f), "a PRG parses");
    US_CHECK_EQ_U(f.load_addr, 0xc000u, "the load address is the first word");
    US_CHECK_EQ_U(f.data_size, 3u, "and the rest is the program");
    US_CHECK_EQ_U(f.end_addr, 0xc002u, "the end address follows from it");
    US_CHECK(f.is_basic() == false, "$c000 is not where BASIC lives");
    US_CHECK(f.has_sys_stub == false, "and there is no SYS line");
  }

  /* one with a BASIC stub: 10 SYS2061 */
  {
    const data_t prg[] = {
      0x01, 0x08,                          /* load at $0801 */
      0x0b, 0x08,                          /* link to the following line */
      0x0a, 0x00,                          /* line 10 */
      0x9e, '2', '0', '6', '1',            /* SYS 2061 */
      0x00,                                /* end of line */
      0x00, 0x00,                          /* end of program */
      0xa9, 0x00, 0x60                     /* the code at $080d */
    };
    PrgFile f;
    US_CHECK(prgfile_parse(prg, sizeof(prg), f), "a BASIC stub PRG parses");
    US_CHECK(f.is_basic(), "it loads where BASIC programs go");
    US_CHECK(f.has_sys_stub, "the SYS line is found");
    US_CHECK_EQ_U(f.sys_addr, 2061u, "and it says $080d");
  }

  /* the same thing inside a PC64 container */
  {
    std::vector<data_t> p00(26, 0);
    memcpy(p00.data(), "C64File", 7);
    const char * name = "TESTPROG";
    memcpy(&p00[8], name, strlen(name));
    const data_t body[] = { 0x00, 0xc0, 0xa2, 0x00, 0x60 };
    p00.insert(p00.end(), body, body + sizeof(body));

    PrgFile f;
    US_CHECK(prgfile_parse(p00.data(), p00.size(), f), "a P00 parses");
    US_CHECK(f.is_p00, "and is recognised as one");
    US_CHECK_EQ_STR(f.name, "TESTPROG", "the container carries the C64 name");
    US_CHECK_EQ_U(f.load_addr, 0xc000u, "the load address is inside it");
    US_CHECK_EQ_U(f.data_size, 3u, "and the program is as well");
  }

  /* rubbish is refused */
  {
    PrgFile f;
    const data_t two[] = { 0x01, 0x08 };
    US_CHECK(prgfile_parse(two, sizeof(two), f) == false,
             "a file with nothing after the load address is rejected");
    US_CHECK(prgfile_parse(nullptr, 100, f) == false, "and nothing at all is rejected too");

    /* a program that would not fit in memory is not one */
    std::vector<data_t> huge(0x2000, 0x00);
    huge[0] = 0x00; huge[1] = 0xff;      /* load at $ff00, 8 KB of it */
    US_CHECK(prgfile_parse(huge.data(), huge.size(), f) == false,
             "a program that runs off the top of memory is rejected");
  }

  return 0;
}

/* ---- the Acid800 tests, through the loader ------------------------------- */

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

/**
 * @brief Load one Acid800 test through the player and read its verdict
 *
 * Programs write $00 to $d7ff on pass and $ff on fail, set the border colour to 5 or 10 and loop
 * The border is checked, a sentinel written after init_prg() returns would overwrite the answer
 * (tests finish during the KERNAL key scan) ~ light blue is the power on border
 */
int run_through_loader(const char * name, uint64_t cycle_limit)
{
  constexpr data_t kBorderPassed = 5;
  constexpr data_t kBorderFailed = 10;
  constexpr uint8_t kRegBorder = 0x20;

  char path[512];
  snprintf(path, sizeof(path), "%s/tests/Acid800/%s.prg", US_ASSET_DIR, name);

  std::vector<data_t> bytes;
  if (!read_file(path, bytes)) {
    printf("  skipped %s, not readable\n", name);
    return 0;
  }

  TestC64 c64;
  NullSidBackend backend;
  c64.machine.set_sid_backend(backend);

  Player player(c64.machine);
  ++us_test_checks;
  if (!player.load_prg(bytes.data(), bytes.size())) {
    ++us_test_failures;
    printf("  FAIL %s does not parse\n", name);
    return 1;
  }

  const PrgFile & prg = player.prg();

  ++us_test_checks;
  if (!player.init_prg()) {
    ++us_test_failures;
    printf("  FAIL %s does not start\n", name);
    return 1;
  }

  uint64_t cycles = 0;
  data_t border = c64.machine.vic().peek(kRegBorder) & 0x0f;
  while (cycles < cycle_limit &&
         border != kBorderPassed && border != kBorderFailed) {
    c64.machine.tick();
    ++cycles;
    if ((cycles & 0x3ff) == 0) border = c64.machine.vic().peek(kRegBorder) & 0x0f;
  }
  border = c64.machine.vic().peek(kRegBorder) & 0x0f;

  const addr_t stopped_at = c64.machine.cpu().pc();
  const data_t code = c64.result();

  ++us_test_checks;
  if (border != kBorderPassed || code != 0x00) {
    ++us_test_failures;
    printf("  FAIL %s through the loader: border %u, $d7ff $%02x, "
           "pc $%04x after %llu cycles\n",
           name, border, code, stopped_at,
           static_cast<unsigned long long>(cycles));
    char screen[1200];
    c64.screen_text(screen, sizeof(screen));
    printf("%s\n", screen);
    return 1;
  }

  /* It has to end up inside the program it loaded, anywhere else the right answer
     arrived for the wrong reason */
  US_CHECK(stopped_at >= prg.load_addr && stopped_at <= prg.end_addr,
           "%s finished inside its own code, at $%04x", name, stopped_at);

  printf("  %-22s loaded $%04x-$%04x, SYS %u, passed at $%04x\n",
         name, prg.load_addr, prg.end_addr, prg.sys_addr, stopped_at);
  return 0;
}

int test_acid800_through_loader(void)
{
  /* The quick ones. cpu_insn and cpu_illegal take minutes of emulated time and run in
    test_cpu.cpp ~ this tests the path into them */
  run_through_loader("cpu_flags", 60ull * 1000ull * 1000ull);
  run_through_loader("cpu_decimal", 200ull * 1000ull * 1000ull);
  run_through_loader("cpu_clisei", 60ull * 1000ull * 1000ull);
  run_through_loader("cpu_bugs", 60ull * 1000ull * 1000ull);

  return 0;
}

/* ---- what the loader leaves behind --------------------------------------- */

int test_loader_state(void)
{
  /* A three byte machine code program at $c000: load address, then an rts ~ not an Acid800
     test, those clear the zero page where the checked pointers live */
  const data_t prg[] = { 0x00, 0xc0, 0x60 };

  TestC64 c64;
  NullSidBackend backend;
  c64.machine.set_sid_backend(backend);
  Player player(c64.machine);

  US_CHECK(player.load_prg(prg, sizeof(prg)), "the program loads");
  US_CHECK(player.is_prg(), "and the player knows it is a program");
  US_CHECK(player.init_prg(), "and it starts");
  US_CHECK(player.playing(), "and reports that it is running");

  Ram & ram = c64.machine.ram();
  const PrgFile & loaded = player.prg();

  US_CHECK_EQ_U(loaded.load_addr, 0xc000u, "it loads outside BASIC");
  US_CHECK_EQ_U(ram.dma_read(0xc000), 0x60u, "and its byte is where it belongs");

  /* BASIC was told how far it reaches */
  const addr_t vartab = static_cast<addr_t>(
    ram.dma_read(0x2d) | (ram.dma_read(0x2e) << 8));
  US_CHECK_EQ_U(vartab, static_cast<unsigned>(loaded.end_addr + 1),
                "variables start where the program ends");

  /* It was started with SYS, which the editor echoed before running it */
#if US_EMBED_ROMS
  char screen[1400];
  c64.screen_text(screen, sizeof(screen));
  US_CHECK(strstr(screen, "sys49152") != nullptr,
           "SYS 49152 was typed at the prompt");
#endif

  /* and a program is not a tune */
  US_CHECK(player.init_tune(1) == false, "a program cannot be started as a tune");

  return 0;
}

/* ---- RSID BASIC tunes ---------------------------------------------------- */

/**
 * @brief In memory RSID v2 with the BASIC flag: 10 POKE49152,PEEK(780)
 *
 * The program copies $030C (the 0 based song) to $c000
 */
std::vector<data_t> make_basic_rsid(void)
{
  std::vector<data_t> f(0x7c, 0);
  memcpy(f.data(), "RSID", 4);
  f[0x05] = 2;     /* version */
  f[0x07] = 0x7c;  /* data offset */
  f[0x0f] = 5;     /* songs */
  f[0x11] = 1;     /* start song */
  f[0x77] = 0x02;  /* flags: BASIC */
  const data_t body[] = {
    0x01, 0x08,                    /* load address in the data */
    0x13, 0x08, 0x0a, 0x00,        /* next line, line 10 */
    0x97, '4', '9', '1', '5', '2', ',', 0xc2, '(', '7', '8', '0', ')', 0x00,
    0x00, 0x00                     /* end of program */
  };
  f.insert(f.end(), body, body + sizeof(body));
  return f;
}

int test_basic_subtunes(void)
{
  TestC64 c64;
  NullSidBackend backend;
  c64.machine.set_sid_backend(backend);
  if (!c64.machine.mmu().roms.complete()) {
    ++us_test_checks;
    printf("  skipped the BASIC subtune test, no ROMs\n");
    return 0;
  }

  const std::vector<data_t> rsid = make_basic_rsid();
  Player player(c64.machine);
  Ram & ram = c64.machine.ram();

  US_CHECK(player.load_sid(rsid.data(), rsid.size(), 3), "the BASIC RSID loads");
  US_CHECK(player.is_basic_tune(), "and is a BASIC tune");
  US_CHECK(player.init_prg(), "and starts");
  player.run_frames(30);
  US_CHECK_EQ_U(ram.dma_read(0xc000), 2u, "BASIC read song 3 as 2 from $030C");
  US_CHECK_EQ_U(ram.dma_read(0x030c), 2u, "$030C holds it");
  US_CHECK_EQ_U(ram.dma_read(0x030d), 2u, "$030D too");
  US_CHECK_EQ_U(ram.dma_read(0x030e), 2u, "$030E too");

  ram.dma_write(0xc000, 0xff);
  US_CHECK(player.restart_song(5), "restart to song 5");
  player.run_frames(30);
  US_CHECK_EQ_U(player.song(), 5u, "it is song 5");
  US_CHECK_EQ_U(ram.dma_read(0xc000), 4u, "and the program ran again with 4");

  US_CHECK(player.restart_song(6) == false, "song 6 is out of range");
  US_CHECK_EQ_U(player.song(), 5u, "and changes nothing");

  ram.dma_write(0xc000, 0xff);
  player.next_subtune();
  player.run_frames(30);
  US_CHECK_EQ_U(player.song(), 1u, "next from the last song wraps to 1");
  US_CHECK_EQ_U(ram.dma_read(0xc000), 0u, "and the program read 0");

  ram.dma_write(0xc000, 0xff);
  player.previous_subtune();
  player.run_frames(30);
  US_CHECK_EQ_U(player.song(), 5u, "previous from song 1 wraps to 5");
  US_CHECK_EQ_U(ram.dma_read(0xc000), 4u, "and the program read 4");

  const data_t plain[] = { 0x00, 0xc0, 0x60 };
  US_CHECK(player.load_prg(plain, sizeof(plain)), "a plain program loads after it");
  US_CHECK(player.is_basic_tune() == false, "and is no BASIC tune");

  return 0;
}

/* ---- the whole collection ------------------------------------------------ */

int test_prg_sweep(void)
{
  /* Same regression net as the tune sweep: load every program, start it the way a person
     would and count the ones that make a sound */
  unsigned total = 0, parsed = 0, played = 0, silent = 0, needs = 0;
  std::vector<std::string> files;
  const UsDir listing = us_list_dir(US_TUNE_DIR "/prg", ".prg", files);

  for (const std::string & file : files) {
    const char * path = file.c_str();

    std::vector<data_t> bytes;
    if (!read_file(path, bytes)) continue;
    ++total;

    TestC64 c64;
    NullSidBackend backend;
    c64.machine.set_sid_backend(backend);
    Player player(c64.machine);

    /* A file that is no program is no loader failure ~ the collection has an assembler source
       with a .prg extension, refusing that is the parser working */
    if (!player.load_prg(bytes.data(), bytes.size())) {
      printf("    not a program: %s\n", path);
      continue;
    }
    ++parsed;
    if (!player.init_prg()) {
      /* Without ROMs a BASIC program has nothing to RUN it */
      if (player.needs_roms() && !c64.machine.mmu().roms.complete()) {
        ++needs;
        printf("    needs ROMs: %s\n", path);
      } else {
        ++silent;
        printf("    will not start: %s\n", path);
      }
      continue;
    }

    backend.reset();
    player.run_frames(300);

    if (backend.writes > 50) ++played;
    else if (player.stuck_without_roms()) { ++needs; printf("    needs ROMs to run: %s\n", path); }
    else { ++silent; printf("    silent: %s\n", path); }
  }

  printf("  %u programs, %u are programs, %u made sound, %u silent, %u need ROMs\n",
         total, parsed, played, silent, needs);

  /* Missing is a machine without the collection, a legitimate skip ~ empty is a directory that is
     there and gave nothing, see us_list_dir() */
  if (listing == UsDir::Missing) {
    ++us_test_checks;
    printf("  skipped the sweep, no program directory on this machine\n");
    return 0;
  }
  US_CHECK(listing == UsDir::Listed, "the program directory has programs in it");
  US_CHECK(total > 0, "the sweep found programs to run");
  if (total == 0) return us_test_failures;
  US_CHECK_EQ_U(played + needs, parsed, "every program that parses starts and plays");

  return 0;
}

} /* namespace */

int us_test_prg(void)
{
  US_TEST_BEGIN("prg");

  test_parse();
  test_loader_state();
  test_basic_subtunes();
  test_acid800_through_loader();
  test_prg_sweep();

  US_TEST_END("prg");
}

US_TEST_MAIN(us_test_prg)

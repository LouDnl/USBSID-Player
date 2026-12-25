/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_sid.cpp
 * Address translation for one to four chips and the cycle deltas that
 * go out with every write
 *
 * Deltas are checked against a 6502 program with exactly known cycle counts,
 * a trace you cannot predict can only be compared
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
#include <vector>

#include "machine_harness.h"
#include "mos6581_8580.h"
#include "sid_trace.h"
#include "sid_voice3.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;
using namespace us_test;

namespace {

/* ---- address translation ------------------------------------------------ */

int test_translation(void)
{
  Bus bus;
  NullSidBackend null_backend;
  Mos6581_8580 sid(bus, null_backend);
  uint8_t chip = 0;

  {
    /* one chip at the usual place */
    SidConfig & c = sid.config();
    c.count = 1;
    c.base[0] = 0xd400;

    US_CHECK_EQ_U(sid.translate(0xd400, chip), 0x00u, "$d400 is register 0");
    US_CHECK_EQ_U(chip, 1u, "and it is the first chip");
    US_CHECK_EQ_U(sid.translate(0xd418, chip), 0x18u, "$d418 is the volume register");
    US_CHECK_EQ_U(sid.translate(0xd41f, chip), 0x1fu, "$d41f is the last one");

    /* a single chip machine still answers the spare addresses, tunes write to them */
    US_CHECK_EQ_U(sid.translate(0xd420, chip), 0x00u, "$d420 folds onto the one chip");
    US_CHECK_EQ_U(sid.translate(0xd5c0, chip), 0x00u, "$d5c0 folds too");

    /* the PLA decodes all of $d400-$d7ff to the chip, the last mirror is register $1f (written by the test suites) */
    US_CHECK_EQ_U(sid.translate(0xd7ff, chip), 0x1fu, "$d7ff is register $1f");
    US_CHECK_EQ_U(sid.translate(0xd600, chip), 0x00u, "and $d600 is register 0");

    /* nothing outside the page does */
    US_CHECK_EQ_U(sid.translate(0xd800, chip), kSidNotMapped, "colour RAM is not a SID");
    US_CHECK_EQ_U(sid.translate(0xdc00, chip), kSidNotMapped, "nor is the CIA");
  }

  {
    /* two chips, the second at $d420 */
    SidConfig & c = sid.config();
    c.count = 2;
    c.base[0] = 0xd400;
    c.base[1] = 0xd420;

    US_CHECK_EQ_U(sid.translate(0xd400, chip), 0x00u, "first chip");
    US_CHECK_EQ_U(chip, 1u, "chip 1");
    US_CHECK_EQ_U(sid.translate(0xd420, chip), 0x20u, "second chip starts at $20");
    US_CHECK_EQ_U(chip, 2u, "chip 2");
    US_CHECK_EQ_U(sid.translate(0xd43f, chip), 0x3fu, "and ends at $3f");
  }

  {
    /* four chips */
    SidConfig & c = sid.config();
    c.count = 4;
    c.base[0] = 0xd400;
    c.base[1] = 0xd420;
    c.base[2] = 0xd440;
    c.base[3] = 0xd460;

    US_CHECK_EQ_U(sid.translate(0xd440, chip), 0x40u, "third chip at $40");
    US_CHECK_EQ_U(chip, 3u, "chip 3");
    US_CHECK_EQ_U(sid.translate(0xd460, chip), 0x60u, "fourth chip at $60");
    US_CHECK_EQ_U(chip, 4u, "chip 4");
  }

  {
    /* forcing playback into socket two shifts every chip along */
    SidConfig & c = sid.config();
    c.count = 1;
    c.base[0] = 0xd400;
    c.base[1] = 0;
    c.force_socket_two = true;
    c.sids_socket_one = 1;
    US_CHECK_EQ_U(sid.translate(0xd400, chip), 0x20u,
                  "one SID in socket one moves the tune to $20");
    c.sids_socket_one = 2;
    US_CHECK_EQ_U(sid.translate(0xd400, chip), 0x40u,
                  "two SIDs in socket one move it to $40");
    US_CHECK_EQ_U(sid.translate(0xd420, chip), 0x40u,
                  "a mirror of the first chip moves with it");

    c.count = 2;
    c.base[1] = 0xd420;
    US_CHECK_EQ_U(sid.translate(0xd420, chip), 0x60u,
                  "the second chip follows the first into socket two");
    US_CHECK_EQ_U(chip, 2u, "still chip 2");

    /* swap populated socket two with socket one */
    c.sids_socket_one = 1;
    c.sids_socket_two = 1;
    US_CHECK_EQ_U(sid.translate(0xd400, chip), 0x20u, "1+1: chip 1 to socket two");
    US_CHECK_EQ_U(sid.translate(0xd420, chip), 0x00u, "1+1: chip 2 to socket one");
    US_CHECK_EQ_U(chip, 2u, "still chip 2 after swap");

    c.count = 4;
    c.base[2] = 0xd440;
    c.base[3] = 0xd460;
    c.sids_socket_one = 2;
    c.sids_socket_two = 2;
    US_CHECK_EQ_U(sid.translate(0xd400, chip), 0x40u, "2+2: chip 1 to $40");
    US_CHECK_EQ_U(sid.translate(0xd420, chip), 0x60u, "2+2: chip 2 to $60");
    US_CHECK_EQ_U(sid.translate(0xd440, chip), 0x00u, "2+2: chip 3 to $00");
    US_CHECK_EQ_U(sid.translate(0xd460, chip), 0x20u, "2+2: chip 4 to $20");

    c.sids_socket_two = 1;
    US_CHECK_EQ_U(sid.translate(0xd400, chip), 0x40u, "2+1: chip 1 to $40");
    US_CHECK_EQ_U(sid.translate(0xd420, chip), 0x00u, "2+1: chip 2 to $00");
    US_CHECK_EQ_U(sid.translate(0xd440, chip), 0x20u, "2+1: chip 3 to $20");
    US_CHECK_EQ_U(sid.translate(0xd460, chip), 0x60u, "2+1: chip 4 stays");
    c.base[2] = 0;
    c.base[3] = 0;
    c.count = 2;
    c.sids_socket_one = 2;
    c.sids_socket_two = 0;
    c.force_socket_two = false;

    /* or an explicit address wins over everything */
    c.force_address = true;
    c.forced_address = 0x60;
    US_CHECK_EQ_U(sid.translate(0xd407, chip), 0x67u, "a forced address is used as is");
    US_CHECK_EQ_U(sid.translate(0xd427, chip), 0x87u,
                  "the second chip lands one block past the forced address");
    c.force_address = false;
    c.count = 1;
    c.base[1] = 0;
  }

  {
    /* the mirror keeps the tune layout while writes are forced */
    SidConfig & c = sid.config();
    c.count = 1;
    c.base[0] = 0xd400;
    c.force_address = true;
    c.forced_address = 0x40;
    sid.io_write(0xd405, 0x5a);
    US_CHECK_EQ_U(sid.peek(0x05), 0x5au, "mirror holds the write at the tune's register");
    US_CHECK_EQ_U(sid.peek(0x45), 0x00u, "not at the forced board register");
    US_CHECK_EQ_U(sid.io_read(0xd405), 0x5au, "reads come back from the tune's register");
    c.force_address = false;
  }

  {
    /* the FM/OPL address goes to whichever chip claims it */
    SidConfig & c = sid.config();
    c.count = 2;
    c.base[0] = 0xd400;
    c.base[1] = 0xd420;
    c.fmopl_sid = 2;
    US_CHECK_EQ_U(sid.translate(0xdf40, chip), 0x20u, "FM/OPL lands on chip 2");
    US_CHECK_EQ_U(chip, 2u, "and reports chip 2");

    /* several boards: a logical slot past board one's four */
    c.fmopl_sid = 6;
    US_CHECK_EQ_U(sid.translate(0xdf50, chip), 0xb0u, "FM/OPL lands on logical slot 6");
    US_CHECK_EQ_U(chip, 6u, "and reports chip 6");

    c.fmopl_sid = -1;
    const data_t parked = sid.translate(0xdf40, chip);
    US_CHECK(parked >= 0x80, "with no FM/OPL chip the write is parked out of range");
    US_CHECK(chip > 4, "and no real chip claims it");
  }

  return 0;
}

/* ---- the cycle deltas --------------------------------------------------- */

/*
 * A program with cycle counts that can be worked out on paper:
 *
 *   lda #$11        2
 * loop:
 *   sta $d400       4   <- write, 12 cycles after the previous one
 *   nop             2
 *   nop             2
 *   sta $d401       4   <- write, 8 cycles later
 *   jmp loop        3
 */
int test_cycle_deltas(void)
{
  TestC64 c64;
  if (!c64.boot()) {
    ++us_test_failures; ++us_test_checks;
    printf("  FAIL cycle deltas: the machine did not boot\n");
    return 1;
  }

  std::vector<TraceSidBackend::Event> buffer(4096);
  TraceSidBackend trace(buffer.data(), buffer.size());
  c64.machine.set_sid_backend(trace);
  trace.reset();

  /* blank the screen (no bad line steals a cycle in the middle of it) and stop the KERNAL interrupt */
  c64.machine.mmu().write(0xd011, 0x0b);
  c64.machine.mmu().write(0xdc0d, 0x7f);
  (void)c64.machine.mmu().read(0xdc0d);

  /* Blanking takes effect from the following frame, DEN is sampled on raster $30. Step over that point with the screen off,
   * or a bad line lands in the loop and the measured gap is the stall */
  while (c64.machine.vic().raster() != 0) c64.machine.tick();
  while (c64.machine.vic().raster() < 0x40) c64.machine.tick();

  const data_t program[] = {
    0xa9, 0x11,             /* lda #$11        */
    0x8d, 0x00, 0xd4,       /* sta $d400       */
    0xea,                   /* nop             */
    0xea,                   /* nop             */
    0x8d, 0x01, 0xd4,       /* sta $d401       */
    0x4c, 0x02, 0x03,       /* jmp $0302       */
  };
  for (size_t i = 0; i < sizeof(program); i++) {
    c64.machine.ram().dma_write(static_cast<addr_t>(0x0300 + i), program[i]);
  }

  c64.sync_to_instruction();
  c64.machine.cpu().sp(0xfd);
  c64.machine.cpu().p(0x04); /* interrupts off */
  c64.machine.cpu().pc(0x0300);

  /* Deltas are measured from the previous access, nothing resets that on a frame boundary.
   * Without this the first write carries the whole KERNAL boot, as the player does when a tune starts */
  c64.machine.sid().resync();

  /* run a few loops */
  for (unsigned i = 0; i < 200; i++) c64.machine.tick();

  US_CHECK(trace.count() >= 6, "the trace recorded some writes");

  /* The first delta is measured from the last event ~ start at the second write and on a write to register 0,
   * the trace opens at a varying place in the loop and the halves would be paired the wrong way round */
  size_t first = 2;
  while (first + 1 < trace.count() &&
         !(trace.at(first).kind == 'w' && trace.at(first).reg == 0x00)) {
    ++first;
  }

  unsigned checked = 0;
  for (size_t i = first; i + 1 < trace.count() && checked < 6; i += 2) {
    const TraceSidBackend::Event & a = trace.at(i);
    const TraceSidBackend::Event & b = trace.at(i + 1);
    if (a.kind != 'w' || b.kind != 'w') continue;

    US_CHECK_EQ_U(a.reg, 0x00u, "first write of the loop is register 0");
    US_CHECK_EQ_U(a.value, 0x11u, "and carries the accumulator");
    US_CHECK_EQ_U(b.reg, 0x01u, "second write of the loop is register 1");
    /* The gaps are eight and seven cycles, one is taken off each because the access costs the hardware a cycle */
    US_CHECK_EQ_U(b.delta, 7u, "sta, nop, nop, sta is eight cycles, less one");
    US_CHECK_EQ_U(a.delta, 6u, "sta, jmp, sta round the loop is seven, less one");
    ++checked;
  }
  US_CHECK(checked > 0, "found loop iterations to check");

  return 0;
}

/* ---- long gaps and the frame flush -------------------------------------- */

int test_wait_and_flush(void)
{
  {
    /* a gap longer than sixteen bits is split into waits plus a remainder */
    Bus bus;
    std::vector<TraceSidBackend::Event> buffer(64);
    TraceSidBackend trace(buffer.data(), buffer.size());
    Mos6581_8580 sid(bus, trace);
    sid.config().count = 1;
    sid.config().base[0] = 0xd400;
    trace.reset();

    bus.run(1);
    sid.io_write(0xd400, 0x01);       /* sets the baseline */
    bus.run(0x1ffff);                 /* two full chunks and a bit */
    sid.io_write(0xd401, 0x02);

    unsigned waits = 0;
    uint16_t last_delta = 0;
    for (size_t i = 0; i < trace.count(); i++) {
      if (trace.at(i).kind == 'i') waits++;
      if (trace.at(i).kind == 'w') last_delta = trace.at(i).delta;
    }
    US_CHECK_EQ_U(waits, 2u, "two full chunks were sent as waits");
    US_CHECK_EQ_U(last_delta, 0x1ffffu - 2u * 0xffffu - 1u,
                  "and the remainder, less the access cycle, rode along");
  }

  {
    /* the VIC flushes the backend at the end of every frame */
    TestC64 c64;
    std::vector<TraceSidBackend::Event> buffer(4096);
    TraceSidBackend trace(buffer.data(), buffer.size());
    c64.machine.set_sid_backend(trace);
    trace.reset();

    const uint64_t frames_before = c64.machine.vic().frames();
    while (c64.machine.vic().frames() < frames_before + 2) c64.machine.tick();

    unsigned flushes = 0;
    for (size_t i = 0; i < trace.count(); i++) {
      if (trace.at(i).kind == 'f') flushes++;
    }
    US_CHECK_EQ_U(flushes, 2u, "one flush per frame");
  }

  return 0;
}

/* ---- holding one voice silent -------------------------------------------- */

/** @brief Values that restore a chip after a pause keep voice and chip mutes */
int test_output_value(void)
{
  Bus bus;
  std::vector<TraceSidBackend::Event> buffer(64);
  TraceSidBackend trace(buffer.data(), buffer.size());
  Mos6581_8580 sid(bus, trace);
  sid.config().count = 2;
  sid.config().base[0] = 0xd400;
  sid.config().base[1] = 0xd420;
  sid.io_write(0xd40b, 0x41);
  sid.io_write(0xd40d, 0xc7);
  sid.io_write(0xd418, 0x1f);
  sid.io_write(0xd438, 0x2f);
  US_CHECK_EQ_U(sid.output_value(0x0b), 0x41u, "without a mute the value of the tune");
  US_CHECK_EQ_U(sid.output_value(0x18), 0x1fu, "volume too");

  sid.set_voice_mute(1, 2, true);
  sid.set_chip_mute(2, true);
  US_CHECK_EQ_U(sid.output_value(0x0b), 0x40u, "muted voice has no gate");
  US_CHECK_EQ_U(sid.output_value(0x0d), 0x07u, "and no sustain");
  US_CHECK_EQ_U(sid.output_value(0x18), 0x1fu, "volume of the other chip stays");
  US_CHECK_EQ_U(sid.output_value(0x38), 0x20u, "muted chip has volume zero, filter mode stays");
  return 0;
}

/*
 * A mute changes two registers on its way to the hardware: the gate bit of the control
 * register and the sustain nibble of the sustain/release register.
 * Checked: either could be wrong, the last two would be silent bugs (a mute that ate the
 * release nibble, one the emulation could see)
 */
int test_voice_mute(void)
{
  /* Registers of voice two, chip one: control, attack/decay, sustain/release */
  constexpr data_t kV2Control = 0x0b;
  constexpr data_t kV2AttDec  = 0x0c;
  constexpr data_t kV2SusRel  = 0x0d;

  {
    Bus bus;
    std::vector<TraceSidBackend::Event> buffer(64);
    TraceSidBackend trace(buffer.data(), buffer.size());
    Mos6581_8580 sid(bus, trace);
    sid.config().count = 1;
    sid.config().base[0] = 0xd400;

    /* the tune's values, before anything is muted */
    sid.io_write(0xd400 + kV2Control, 0x41);  /* pulse, gate on */
    sid.io_write(0xd400 + kV2SusRel, 0xc7);   /* sustain 12, release 7 */
    sid.io_write(0xd400 + kV2AttDec, 0x59);

    /* muting pushes both registers, sustain first ~ the note stops without waiting for the tune to write again */
    trace.reset();
    sid.set_voice_mute(1, 2, true);
    US_CHECK_EQ_U(trace.count(), 2u, "muting sends two writes and no more");
    if (trace.count() == 2) {
      US_CHECK_EQ_U(trace.at(0).reg, kV2SusRel, "sustain goes first");
      US_CHECK_EQ_U(trace.at(0).value, 0x07u,
                    "with sustain zeroed and release kept");
      US_CHECK_EQ_U(trace.at(1).reg, kV2Control, "then control");
      US_CHECK_EQ_U(trace.at(1).value, 0x40u,
                    "with the gate cleared and the waveform kept");
    }

    /* while muted, the tune writes are masked the same way */
    trace.reset();
    sid.io_write(0xd400 + kV2Control, 0x21);  /* sawtooth, gate on */
    sid.io_write(0xd400 + kV2SusRel, 0xfa);   /* sustain 15, release 10 */
    sid.io_write(0xd400 + kV2AttDec, 0x24);
    US_CHECK_EQ_U(trace.count(), 3u, "three writes went out");
    if (trace.count() == 3) {
      US_CHECK_EQ_U(trace.at(0).value, 0x20u, "gate stays clear, waveform passes");
      US_CHECK_EQ_U(trace.at(1).value, 0x0au,
                    "sustain stays clear, release passes untouched");
      US_CHECK_EQ_U(trace.at(2).value, 0x24u,
                    "attack and decay are not a mute's business");
    }

    /* and the mirror kept what the tune wrote, unmuting restores from it ~ no separate saved copy */
    US_CHECK_EQ_U(sid.peek(kV2Control), 0x21u, "the mirror holds the tune's gate");
    US_CHECK_EQ_U(sid.peek(kV2SusRel), 0xfau, "and the tune's sustain");

    /* unmuting puts both back, in the same order, from the mirror */
    trace.reset();
    sid.set_voice_mute(1, 2, false);
    US_CHECK_EQ_U(trace.count(), 2u, "unmuting sends two writes");
    if (trace.count() == 2) {
      US_CHECK_EQ_U(trace.at(0).reg, kV2SusRel, "sustain first again");
      US_CHECK_EQ_U(trace.at(0).value, 0xfau,
                    "restored to what the tune wrote while muted");
      US_CHECK_EQ_U(trace.at(1).reg, kV2Control, "then control");
      US_CHECK_EQ_U(trace.at(1).value, 0x21u, "gate back up, note restarts");
    }

    /* muting the same voice twice is not two mutes */
    sid.set_voice_mute(1, 2, true);
    trace.reset();
    sid.set_voice_mute(1, 2, true);
    US_CHECK_EQ_U(trace.count(), 0u, "muting an already muted voice sends nothing");
  }

  {
    /* the other two voices and a second chip are untouched by one voice mask ~ voices one and three share the register shape of voice two, an off by one in either table shows in this check */
    Bus bus;
    std::vector<TraceSidBackend::Event> buffer(64);
    TraceSidBackend trace(buffer.data(), buffer.size());
    Mos6581_8580 sid(bus, trace);
    sid.config().count = 2;
    sid.config().base[0] = 0xd400;
    sid.config().base[1] = 0xd420;

    sid.set_voice_mute(1, 2, true);
    trace.reset();

    sid.io_write(0xd404, 0x41);  /* chip one, voice one, control */
    sid.io_write(0xd406, 0xc7);  /* chip one, voice one, sustain/release */
    sid.io_write(0xd412, 0x41);  /* chip one, voice three, control */
    sid.io_write(0xd414, 0xc7);  /* chip one, voice three, sustain/release */
    sid.io_write(0xd42b, 0x41);  /* chip two, voice two, control */
    sid.io_write(0xd42d, 0xc7);  /* chip two, voice two, sustain/release */

    US_CHECK_EQ_U(trace.count(), 6u, "all six writes went out");
    unsigned unchanged = 0;
    for (size_t i = 0; i < trace.count(); i++) {
      if (trace.at(i).value == 0x41u || trace.at(i).value == 0xc7u) unchanged++;
    }
    US_CHECK_EQ_U(unchanged, 6u,
                  "muting voice two of chip one changes nothing else, on either chip");
  }

  {
    /* all three voices: no register table off by one */
    for (uint8_t voice = 1; voice <= 3; voice++) {
      Bus bus;
      std::vector<TraceSidBackend::Event> buffer(16);
      TraceSidBackend trace(buffer.data(), buffer.size());
      Mos6581_8580 sid(bus, trace);
      sid.config().count = 1;
      sid.config().base[0] = 0xd400;

      const data_t control = static_cast<data_t>(0x04 + (voice - 1) * 7);
      const data_t susrel  = static_cast<data_t>(0x06 + (voice - 1) * 7);
      sid.io_write(static_cast<addr_t>(0xd400 + control), 0x41);
      sid.io_write(static_cast<addr_t>(0xd400 + susrel), 0xc7);

      trace.reset();
      sid.set_voice_mute(1, voice, true);
      if (trace.count() == 2) {
        US_CHECK_EQ_U(trace.at(0).reg, susrel, "voice's own sustain register");
        US_CHECK_EQ_U(trace.at(0).value, 0x07u, "sustain cleared");
        US_CHECK_EQ_U(trace.at(1).reg, control, "voice's own control register");
        US_CHECK_EQ_U(trace.at(1).value, 0x40u, "gate cleared");
      } else {
        ++us_test_failures; ++us_test_checks;
        printf("  FAIL voice %u: expected two writes, got %u\n", voice,
               static_cast<unsigned>(trace.count()));
      }
    }
  }

  {
    /*
     * The emulation must not be able to tell ~ voice three answers $d41b, which tunes read as a timer and random source.
     * Run the same sequence twice, muted and not, on separate machines with the same writes at the same cycles, and compare the readings
     */
    data_t readings[2][4] = { { 0 } };
    data_t mirror[2][2] = { { 0 } };
    for (int pass = 0; pass < 2; pass++) {
      Bus bus;
      std::vector<TraceSidBackend::Event> buffer(32);
      TraceSidBackend trace(buffer.data(), buffer.size());
      Mos6581_8580 sid(bus, trace);
      sid.config().count = 1;
      sid.config().base[0] = 0xd400;

      sid.io_write(0xd40e, 0xff);  /* voice three frequency, to make it move */
      sid.io_write(0xd40f, 0x0f);
      sid.io_write(0xd412, 0x11);  /* triangle, gate on */
      sid.io_write(0xd414, 0xc7);  /* sustain 12, release 7 */

      if (pass == 1) sid.set_voice_mute(1, 3, true);

      for (int i = 0; i < 4; i++) {
        bus.run(1000);
        readings[pass][i] = sid.io_read(0xd41b);
      }
      mirror[pass][0] = sid.peek(0x12);
      mirror[pass][1] = sid.peek(0x14);
    }

    /* Four equal zeroes prove nothing */
    unsigned moved = 0;
    for (int i = 1; i < 4; i++) {
      if (readings[0][i] != readings[0][i - 1]) moved++;
    }
    US_CHECK(moved > 0,
             "voice three's oscillator moves, making the comparison meaningful");

    unsigned same = 0;
    for (int i = 0; i < 4; i++) {
      if (readings[0][i] == readings[1][i]) same++;
    }
    US_CHECK_EQ_U(same, 4u, "$d41b reads identically whether the voice is muted");
    US_CHECK_EQ_U(mirror[1][0], mirror[0][0], "and the mirror's gate is unchanged");
    US_CHECK_EQ_U(mirror[1][1], mirror[0][1], "and the mirror's sustain too");
    US_CHECK_EQ_U(mirror[1][0], 0x11u, "the mirror holds the tune's own control value");
    US_CHECK_EQ_U(mirror[1][1], 0xc7u, "and the tune's own sustain and release");
  }

  return 0;
}

/* ---- what the machine does with it -------------------------------------- */

int test_machine_integration(void)
{
  TestC64 c64;
  if (!c64.boot()) {
    ++us_test_failures; ++us_test_checks;
    printf("  FAIL integration: the machine did not boot\n");
    return 1;
  }

  /* a SID is fitted: a write to its page goes to the chip and the RAM underneath is untouched, like a real machine */
  c64.machine.ram().dma_write(0xd400, 0x00);
  c64.machine.mmu().write(0xd400, 0x7e);
  US_CHECK_EQ_U(c64.machine.sid().peek(0x00), 0x7eu, "the write reached the chip");
  US_CHECK_EQ_U(c64.machine.ram().dma_read(0xd400), 0x00u,
                "and not the RAM underneath");

  /* reads come back from the register mirror while real reads are off */
  US_CHECK_EQ_U(c64.machine.mmu().read(0xd400), 0x7eu, "and reads back");

  /* the KERNAL cleared the SID at boot ~ something did write to it */
  US_CHECK(c64.machine.sid().writes() > 0, "the KERNAL wrote to the SID during boot");

  return 0;
}

/* ---- a trace of a real program ------------------------------------------ */

int test_trace_dump(void)
{
  /* Not a tune, this is the SID initialisation the KERNAL does at boot, a real
     program writing real registers (shows the trace format) */
  TestC64 c64;
  std::vector<TraceSidBackend::Event> buffer(256);
  TraceSidBackend trace(buffer.data(), buffer.size());
  c64.machine.set_sid_backend(trace);
  trace.reset();

  if (!c64.boot()) {
    ++us_test_failures; ++us_test_checks;
    printf("  FAIL trace: the machine did not boot\n");
    return 1;
  }

  US_CHECK(trace.count() > 0, "the boot produced SID events");
  printf("  boot wrote %u SID registers, first few events:\n",
         c64.machine.sid().writes());

  unsigned shown = 0;
  for (size_t i = 0; i < trace.count() && shown < 6; i++) {
    if (trace.at(i).kind != 'w') continue;
    printf("    [W]$%02x:%02x [C]%5u\n", trace.at(i).reg, trace.at(i).value,
           trace.at(i).delta);
    ++shown;
  }

  return 0;
}


/* ---- what the trace labels its events with ----------------------------- */

int test_trace_labels(void)
{
  TestC64 c64;
  if (!c64.boot()) {
    ++us_test_failures; ++us_test_checks;
    printf("  FAIL trace labels: the machine did not boot\n");
    return 1;
  }

  std::vector<TraceSidBackend::Event> buffer(512);
  TraceSidBackend trace(buffer.data(), buffer.size());
  trace.set_source(&c64.machine.sid());
  trace.set_clock_hz(1000000);
  c64.machine.set_sid_backend(trace);
  trace.reset();
  c64.machine.sid().resync();

  c64.machine.mmu().write(0xd405, 0x5a);
  for (unsigned i = 0; i < 1500000; i++) c64.machine.tick();
  c64.machine.mmu().write(0xd40c, 0xa5);

  size_t writes = 0;
  const TraceSidBackend::Event * first = nullptr;
  const TraceSidBackend::Event * last = nullptr;
  for (size_t i = 0; i < trace.count(); i++) {
    if (trace.at(i).kind != 'w') continue;
    if (first == nullptr) first = &trace.at(i);
    last = &trace.at(i);
    ++writes;
  }
  US_CHECK(writes >= 2, "both writes were traced");
  if (writes < 2) return 1;

  US_CHECK(first->addr == 0xd405 && first->chip == 1, "first event carries $d405, SID1");
  US_CHECK(last->addr == 0xd40c && last->reg == 0x0c, "last event carries $d40c");
  US_CHECK(last->play >= 1500000, "play time counts bus cycles since resync");

  FILE * f = tmpfile();
  if (f == nullptr) return 1;
  trace.dump(f);
  rewind(f);
  char text[4096] = { 0 };
  const size_t n = fread(text, 1, sizeof(text) - 1, f);
  text[n] = '\0';
  fclose(f);
  US_CHECK(strstr(text, "[W SID1] $d405 $005:5a") != nullptr, "dump prints chip, address, reg:value");
  US_CHECK(strstr(text, "[T]00:01.") != nullptr, "dump prints play time as MM:SS.mmm");
  return 0;
}


int test_trace_fm_read(void)
{
  Bus bus;
  std::vector<TraceSidBackend::Event> buffer(64);
  TraceSidBackend trace(buffer.data(), buffer.size());
  Mos6581_8580 sid(bus, trace);
  trace.set_source(&sid);
  sid.config().count = 1;
  sid.config().base[0] = 0xd400;
  trace.reset();
  sid.resync();

  sid.io_write(0xd400, 0x11);
  bus.run(100);
  const data_t value = sid.io_read(0xdf60);
  bus.run(50);
  sid.io_write(0xd401, 0x22);

  US_CHECK_EQ_U(value, 0xffu, "an OPL status read still floats high");

  const TraceSidBackend::Event * rd = nullptr;
  const TraceSidBackend::Event * after = nullptr;
  for (size_t i = 0; i < trace.count(); i++) {
    if (trace.at(i).kind == 'r' && rd == nullptr) rd = &trace.at(i);
    if (trace.at(i).kind == 'w' && trace.at(i).reg == 0x01) after = &trace.at(i);
  }
  US_CHECK(rd != nullptr, "the OPL status read was traced");
  if (rd == nullptr || after == nullptr) return 1;

  US_CHECK_EQ_U(rd->addr, 0xdf60u, "with its C64 address");
  US_CHECK(rd->chip > 4, "labelled as FM, no real chip");
  US_CHECK_EQ_U(rd->value, 0xffu, "with the value the tune saw");
  US_CHECK_EQ_U(rd->delta, 100u, "and the cycles since the previous event");
  US_CHECK_EQ_U(after->delta, 150u - sid.config().access_overhead,
                "the read does not consume the delta of the following write");

  /* Other backends never hear about it */
  {
    Bus bus2;
    NullSidBackend null_backend;
    Mos6581_8580 sid2(bus2, null_backend);
    US_CHECK_EQ_U(sid2.io_read(0xdf60), 0xffu, "no trace, same answer");
  }
  return 0;
}

/* ---- socket mirroring (--mirror) ---------------------------------------- */

/** @brief Route writes through SocketMirror into trace, like board backend */
class MirrorTrace final : public SidBackend
{
  public:
    MirrorTrace(TraceSidBackend::Event * buffer, size_t capacity) : trace(buffer, capacity) {}
    void write(addr_t reg, data_t value, uint16_t cycles) override
    {
      mirror.write(reg, value, cycles,
                   [this](addr_t r, data_t v, uint16_t c) { trace.write(r, v, c); });
    }
    void reset(void) override { mirror.reset(); }

    TraceSidBackend trace;
    SocketMirror mirror;
};

/** @brief Fill socket layout with --mirror, one tune SID per 32 byte block */
void mirror_layout(SidConfig & c, uint8_t sids, uint8_t one, uint8_t two)
{
  c = SidConfig{};
  c.mirror_sockets = true;
  c.count = sids;
  for (uint8_t i = 0; i < sids && i < kMaxSids; i++) {
    c.base[i] = static_cast<addr_t>(0xd400 + i * 0x20);
  }
  c.sids_socket_one = one;
  c.sids_socket_two = two;
}

int test_mirror_refusals(void)
{
  SidConfig c;
  SocketMirror m;
  const auto check = [&](uint8_t sids, int boards, bool select) {
    return static_cast<unsigned>(mirror_setup(c, sids, boards, select, m));
  };
  const auto is = [](MirrorState s) { return static_cast<unsigned>(s); };

  mirror_layout(c, 1, 1, 1);
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::Ok), "1 SID tune on 1+1");
  US_CHECK(m.active(), "mirror runs");
  c.mirror_sockets = false;
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::NotAsked), "not asked for");
  US_CHECK(!m.active(), "and stopped");

  mirror_layout(c, 1, 1, 1);
  US_CHECK_EQ_U(check(1, 0, false), is(MirrorState::NoBoard), "no board");
  US_CHECK_EQ_U(check(1, 2, false), is(MirrorState::ManyBoards), "two boards");
  US_CHECK_EQ_U(check(1, 1, true), is(MirrorState::SelectSids), "--select-sids");
  c.force_address = true;
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::ForcedAddress), "-fa");
  c.force_address = false;
  US_CHECK_EQ_U(check(0, 1, false), is(MirrorState::Ok), "count 0 is one SID");
  US_CHECK_EQ_U(check(2, 1, false), is(MirrorState::TooManySids), "2 SID tune on 1+1");
  US_CHECK(!m.active(), "refusal stops earlier mirror");

  mirror_layout(c, 1, 2, 0);
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::NoSocketTwo), "empty socket two");
  mirror_layout(c, 1, 0, 2);
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::TooManySids), "empty socket one");
  mirror_layout(c, 2, 2, 1);
  US_CHECK_EQ_U(check(2, 1, false), is(MirrorState::TooManySids), "2 SID tune on 2+1");
  mirror_layout(c, 2, 1, 2);
  US_CHECK_EQ_U(check(2, 1, false), is(MirrorState::TooManySids), "2 SID tune on 1+2");
  mirror_layout(c, 3, 2, 2);
  US_CHECK_EQ_U(check(3, 1, false), is(MirrorState::TooManySids), "3 SID tune on 2+2");
  US_CHECK_EQ_U(check(15, 1, false), is(MirrorState::TooManySids), "15 SID tune");

  mirror_layout(c, 1, 2, 2);
  c.pairs_share_socket = true;
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::SocketPreset), "quad mixed and flipped");

  /* Check FM/OPL SID, 1 based */
  mirror_layout(c, 1, 1, 1);
  c.fmopl_sid = 2;
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::FmOpl), "FM/OPL on copy SID");
  c.fmopl_sid = 1;
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::FmOpl), "FM/OPL on source SID");
  mirror_layout(c, 1, 2, 2);
  c.fmopl_sid = 4;
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::Ok), "FM/OPL outside both ranges");
  US_CHECK_EQ_U(check(2, 1, false), is(MirrorState::FmOpl), "but not for 2 SIDs");
  c.fmopl_sid = 2;
  US_CHECK_EQ_U(check(1, 1, false), is(MirrorState::Ok), "second SID of socket one is free");
  US_CHECK_EQ_U(check(2, 1, false), is(MirrorState::FmOpl), "until tune uses it");
  return 0;
}

int test_mirror_mapping(void)
{
  struct Case { uint8_t sids, one, two; bool f; addr_t src[2]; addr_t dst[2]; };
  static const Case cases[] = {
    { 1, 1, 1, false, { 0x00, 0 },    { 0x20, 0 } },
    { 1, 2, 2, false, { 0x00, 0 },    { 0x40, 0 } },
    { 1, 2, 1, false, { 0x00, 0 },    { 0x40, 0 } },
    { 1, 1, 2, false, { 0x00, 0 },    { 0x20, 0 } },
    { 2, 2, 2, false, { 0x00, 0x20 }, { 0x40, 0x60 } },
    { 1, 1, 1, true,  { 0x20, 0 },    { 0x00, 0 } },
    { 1, 2, 1, true,  { 0x40, 0 },    { 0x00, 0 } },
    { 1, 1, 2, true,  { 0x20, 0 },    { 0x00, 0 } },
    { 2, 2, 2, true,  { 0x40, 0x60 }, { 0x00, 0x20 } },
  };

  for (const Case & k : cases) {
    Bus bus;
    std::vector<TraceSidBackend::Event> buffer(64);
    MirrorTrace out(buffer.data(), buffer.size());
    Mos6581_8580 sid(bus, out);
    mirror_layout(sid.config(), k.sids, k.one, k.two);
    sid.config().force_socket_two = k.f;
    US_CHECK(mirror_setup(sid.config(), k.sids, 1, false, out.mirror) == MirrorState::Ok,
             "layout %u on %u+%u accepted", k.sids, k.one, k.two);
    out.trace.reset();

    for (uint8_t n = 0; n < k.sids; n++) {
      out.trace.reset();
      bus.run(10);
      sid.io_write(static_cast<addr_t>(0xd405 + n * 0x20), static_cast<data_t>(0x30 + n));
      US_CHECK_EQ_U(out.trace.count(), 2u, "write and copy");
      if (out.trace.count() != 2) continue;
      US_CHECK_EQ_U(out.trace.at(0).reg, k.src[n] + 5u, "source SID");
      US_CHECK_EQ_U(out.trace.at(1).reg, k.dst[n] + 5u, "SID of other socket");
      US_CHECK_EQ_U(out.trace.at(1).value, 0x30u + n, "same value");
      US_CHECK_EQ_U(out.trace.at(1).delta, 0u, "copy follows at once");
    }
  }
  return 0;
}

int test_mirror_timing_and_paths(void)
{
  Bus bus;
  std::vector<TraceSidBackend::Event> buffer(256);
  MirrorTrace out(buffer.data(), buffer.size());
  Mos6581_8580 sid(bus, out);
  mirror_layout(sid.config(), 1, 2, 2);
  sid.config().fmopl_sid = 4;
  mirror_setup(sid.config(), 1, 1, false, out.mirror);
  sid.resync();
  out.trace.reset();

  /* Sum board time: every write costs its delta plus one cycle */
  const auto board_cycles = [&]() {
    uint64_t total = 0;
    for (size_t i = 0; i < out.trace.count(); i++) total += out.trace.at(i).delta + 1u;
    return total;
  };

  bus.run(100);
  sid.io_write(0xd400, 1);
  bus.run(50);
  sid.io_write(0xd401, 2);
  US_CHECK_EQ_U(out.trace.count(), 4u, "two writes, two copies");
  if (out.trace.count() == 4) {
    US_CHECK_EQ_U(out.trace.at(0).delta, 99u, "first write keeps tune delta");
    US_CHECK_EQ_U(out.trace.at(2).delta, 48u, "copy cost comes off");
    US_CHECK_EQ_U(board_cycles(), 150u + 1u, "only last copy is ahead");
  }

  /* Check consecutive cycles (read modify write): debt waits for gap */
  bus.run(10);
  sid.io_write(0xd418, 3);
  bus.run(1);
  sid.io_write(0xd418, 4);
  bus.run(20);
  sid.io_write(0xd418, 5);
  US_CHECK_EQ_U(board_cycles(), 181u + 1u, "no drift after consecutive writes");

  /* Check gap past 16 bits */
  bus.run(0x10005);
  sid.io_write(0xd418, 6);
  US_CHECK_EQ_U(out.trace.at(out.trace.count() - 2).delta, 4u, "remainder pays too");

  /* Keep FM/OPL on own SID */
  out.trace.reset();
  bus.run(10);
  sid.io_write(0xdf40, 0x20);
  US_CHECK_EQ_U(out.trace.count(), 1u, "FM/OPL write is not copied");
  if (out.trace.count() == 1) US_CHECK_EQ_U(out.trace.at(0).reg, 0x60u, "on board SID 4");

  /* Check voice mute, chip mute and replay on both sockets */
  const auto pairs = [&](const char * what) {
    US_CHECK(out.trace.count() > 0 && (out.trace.count() % 2) == 0, "%s writes pairs", what);
    for (size_t i = 0; i + 1 < out.trace.count(); i += 2) {
      US_CHECK_EQ_U(out.trace.at(i + 1).reg, out.trace.at(i).reg + 0x40u, what);
      US_CHECK_EQ_U(out.trace.at(i + 1).value, out.trace.at(i).value, what);
    }
  };
  bus.run(10);
  out.trace.reset();
  sid.set_voice_mute(1, 1, true);
  pairs("voice mute");
  out.trace.reset();
  sid.set_voice_mute(1, 1, false);
  pairs("voice unmute");
  sid.set_chip_mute(1, true);
  out.trace.reset();
  bus.run(10);
  sid.io_write(0xd400, 7);
  pairs("chip mute");
  sid.set_chip_mute(1, false);
  out.trace.reset();
  bus.run(10);
  sid.io_write(0xd400, 8);
  pairs("chip unmute replay");

  /* Forget debt on reset (subtune change), keep mirroring */
  bus.run(1);
  sid.reset();
  sid.resync();
  out.trace.reset();
  bus.run(30);
  sid.io_write(0xd400, 9);
  US_CHECK(out.mirror.active(), "reset keeps mirroring");
  US_CHECK_EQ_U(out.trace.count(), 2u, "still copied");
  if (out.trace.count() == 2) US_CHECK_EQ_U(out.trace.at(0).delta, 29u, "no old debt");
  return 0;
}

int test_mirror_dropped_and_off(void)
{
  std::vector<TraceSidBackend::Event> buffer(64);
  MirrorTrace out(buffer.data(), buffer.size());

  /* Pass every write as is while off */
  out.write(0x00, 1, 0);
  out.write(0x20, 2, 1234);
  out.write(0x1e0, 3, 0xffff);
  US_CHECK_EQ_U(out.trace.count(), 3u, "off adds no write");
  if (out.trace.count() == 3) {
    US_CHECK_EQ_U(out.trace.at(1).reg, 0x20u, "register unchanged");
    US_CHECK_EQ_U(out.trace.at(1).delta, 1234u, "delta unchanged");
    US_CHECK_EQ_U(out.trace.at(2).delta, 0xffffu, "full delta unchanged");
  }

  /* Drop -m 2 of 1 SID tune on 1+1, it aims at copy SID */
  out.mirror.start(0x00, 0x20, 1, 1);
  out.trace.reset();
  out.write(0x26, 0, 10);
  US_CHECK_EQ_U(out.trace.count(), 0u, "write into copy range is dropped");
  out.write(0x00, 1, 5);
  US_CHECK_EQ_U(out.trace.at(0).delta, 16u, "its time moves to following write");

  /* Clamp carried time to 16 bit delta */
  out.mirror.start(0x00, 0x20, 1, 1);
  out.trace.reset();
  out.write(0x26, 0, 0xffff);
  out.write(0x00, 1, 0xffff);
  out.write(0x00, 2, 0);
  US_CHECK_EQ_U(out.trace.at(0).delta, 0xffffu, "clamped");
  US_CHECK_EQ_U(out.trace.at(2).delta, 0xffffu, "rest follows");

  /* Keep debt away from registers outside board */
  out.mirror.start(0x00, 0x20, 1, 1);
  out.write(0x00, 1, 5);
  out.trace.reset();
  out.write(0x1f0, 2, 7);
  US_CHECK_EQ_U(out.trace.at(0).delta, 7u, "parked FM/OPL passes unchanged");

  /* Skip compensation with -oh 0 */
  out.mirror.start(0x00, 0x20, 1, 0);
  out.trace.reset();
  out.write(0x00, 1, 5);
  out.write(0x00, 2, 5);
  US_CHECK_EQ_U(out.trace.at(2).delta, 5u, "no compensation");

  out.mirror.stop();
  out.trace.reset();
  out.write(0x00, 1, 5);
  US_CHECK_EQ_U(out.trace.count(), 1u, "stopped");
  return 0;
}

/* ---- voice three, the only part of a SID that can be read --------------- */

int test_voice3(void)
{
  /* A sawtooth ramps, tunes wait on this ~ Ring Ring Ring loops on
   *   ldy $d41b : iny : cpy $d41b : bne -3
   * which never ends unless $d41b climbs by one */
  {
    SidVoice3 v;
    v.write(kSidRegV3FreqLo, 0x00, 0);
    v.write(kSidRegV3FreqHi, 0x10, 0);   /* $1000 per cycle */
    v.write(kSidRegV3Ctrl, 0x20, 0);     /* sawtooth, gate off */

    /* $1000 a cycle needs sixteen cycles to carry into the top byte */
    US_CHECK_EQ_U(v.osc3(0), 0x00u, "the oscillator starts at zero");
    US_CHECK_EQ_U(v.osc3(16), 0x01u, "and has moved one step 16 cycles later");
    US_CHECK_EQ_U(v.osc3(32), 0x02u, "and another");

    /* it wraps at 24 bits */
    US_CHECK_EQ_U(v.osc3(16 * 255), 0xffu, "it climbs to full scale");
    US_CHECK_EQ_U(v.osc3(16 * 256), 0x00u, "and wraps round");
  }

  /* Reading it often and reading it once give the same answer ~ voice three is caught up when read instead of clocked every cycle */
  {
    SidVoice3 often, once;
    for (SidVoice3 * v : { &often, &once }) {
      v->write(kSidRegV3FreqLo, 0x37, 0);
      v->write(kSidRegV3FreqHi, 0x22, 0);
      v->write(kSidRegV3Ad, 0x0a, 0);
      v->write(kSidRegV3Sr, 0x80, 0);
      v->write(kSidRegV3Ctrl, 0x21, 0);  /* sawtooth, gate on */
    }

    for (cycle_t c = 1; c <= 20000; c++) { (void)often.osc3(c); (void)often.env3(c); }

    US_CHECK_EQ_U(once.osc3(20000), often.osc3(20000),
                  "the oscillator is the same whether it is read once or often");
    US_CHECK_EQ_U(once.env3(20000), often.env3(20000),
                  "and the envelope is as well");
  }

  /* Noise moves and does not repeat the same value */
  {
    SidVoice3 v;
    v.write(kSidRegV3FreqLo, 0xff, 0);
    v.write(kSidRegV3FreqHi, 0x0f, 0);
    v.write(kSidRegV3Ctrl, 0x80, 0);     /* noise */

    const data_t first = v.osc3(1000);
    bool moved = false;
    for (cycle_t c = 2000; c <= 60000 && !moved; c += 1000) {
      if (v.osc3(c) != first) moved = true;
    }
    US_CHECK(moved, "the noise register produces different values over time");
  }

  /* The test bit holds the oscillator at zero, tunes use it to reset */
  {
    SidVoice3 v;
    v.write(kSidRegV3FreqHi, 0x40, 0);
    v.write(kSidRegV3Ctrl, 0x20, 0);
    US_CHECK(v.osc3(100) != 0, "the oscillator is running");
    v.write(kSidRegV3Ctrl, 0x28, 200);   /* sawtooth + test */
    US_CHECK_EQ_U(v.osc3(5000), 0x00u, "and the test bit pins it at zero");
  }

  /* The envelope: attack climbs, release falls back to nothing */
  {
    SidVoice3 v;
    v.write(kSidRegV3Ad, 0x00, 0);       /* fastest attack and decay */
    v.write(kSidRegV3Sr, 0xf0, 0);       /* full sustain, fastest release */
    US_CHECK_EQ_U(v.env3(0), 0x00u, "the envelope starts closed");

    v.write(kSidRegV3Ctrl, 0x11, 0);     /* triangle, gate on */
    /* the fastest attack is 9 cycles a step. 255 steps is about 2300 */
    US_CHECK(v.env3(1000) > 0, "gating it opens the envelope");
    US_CHECK_EQ_U(v.env3(4000), 0xffu, "a fast attack reaches full scale");

    v.write(kSidRegV3Ctrl, 0x10, 4000);  /* gate off */
    US_CHECK(v.env3(4500) < 0xff, "releasing it starts to close");
    US_CHECK_EQ_U(v.env3(3000000), 0x00u, "and it closes completely");
  }

  /* Sustain is where decay stops */
  {
    SidVoice3 v;
    v.write(kSidRegV3Ad, 0x00, 0);
    v.write(kSidRegV3Sr, 0x80, 0);       /* sustain at 8 * $11 = $88 */
    v.write(kSidRegV3Ctrl, 0x11, 0);
    (void)v.env3(4000);                  /* through the attack */
    const data_t held = v.env3(2000000);
    US_CHECK_EQ_U(held, 0x88u, "decay stops at the sustain level");
  }

  /* And through the chip, at the address a tune uses for OSC3/Random */
  {
    Bus bus;
    NullSidBackend backend;
    Mos6581_8580 sid(bus, backend);
    sid.config().count = 1;
    sid.config().base[0] = 0xd400;

    sid.io_write(0xd40f, 0x20);          /* frequency high */
    sid.io_write(0xd412, 0x20);          /* sawtooth */
    const data_t before = sid.io_read(0xd41b);
    bus.run(2000);
    const data_t after = sid.io_read(0xd41b);
    US_CHECK(before != after, "$d41b moves as the machine runs");
  }

  /* And through the chip, at the address a tune uses for ENV3 */
  {
    Bus bus;
    NullSidBackend backend;
    Mos6581_8580 sid(bus, backend);
    sid.config().count = 1;
    sid.config().base[0] = 0xd400;

    sid.io_write(0xd418, 0x00);          /* mute volume */
    sid.io_write(0xd40e, 0x00);          /* frequency low */
    sid.io_write(0xd40f, 0x30);          /* frequency high */
    sid.io_write(0xd413, 0x25);          /* AD(SR) */
    sid.io_write(0xd414, 0x88);          /* (AD)SR */
    sid.io_write(0xd412, 0x11);          /* triangle and gate */

    const data_t before = sid.io_read(0xd41c);
    bus.run(1500);
    const data_t after = sid.io_read(0xd41c);
    US_CHECK(before != after, "$d41c moves as the machine runs");

    /* Unreadable register test */
    US_CHECK_EQ_U(sid.io_read(0xd41f), 0x00u,
      "an unreadable register still comes back from the mirror");
  }

  return 0;
}

} /* namespace */

int us_test_sid(void)
{
  US_NEEDS_STOCK_ROMS("sid/mos6581_8580");
  US_TEST_BEGIN("sid/mos6581_8580");

  test_translation();
  test_cycle_deltas();
  test_wait_and_flush();
  test_voice_mute();
  test_output_value();
  test_machine_integration();
  test_trace_dump();
  test_trace_labels();
  test_trace_fm_read();
  test_mirror_refusals();
  test_mirror_mapping();
  test_mirror_timing_and_paths();
  test_mirror_dropped_and_off();
  test_voice3();

  US_TEST_END("sid/mos6581_8580");
}

US_TEST_MAIN(us_test_sid)

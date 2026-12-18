/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_drive1541.cpp
 * 1541 drive (src/drive): VIA, GCR tracks, rotation and the IEC bus, with small test ROMs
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
 */

#include <cstdio>
#include <cstring>
#include <vector>

#include "d64.h"
#include "drive1541.h"
#include "test_common.h"
#include "tests.h"
#include "via6522.h"

using namespace usbsid;

namespace {

constexpr size_t kSize35 = 174848;

size_t offset(int track, int sec)
{
  int n = 0;
  for (int t = 1; t < track; t++) n += t < 18 ? 21 : (t < 25 ? 19 : (t < 31 ? 18 : 17));
  return static_cast<size_t>(n + sec) * 256;
}

/* Disk with ID "AB", every byte of sector 1/0 is its index */
std::vector<uint8_t> make_image(void)
{
  std::vector<uint8_t> img(kSize35, 0);
  img[offset(18, 0) + 0xa2] = 'A';
  img[offset(18, 0) + 0xa3] = 'B';
  for (int i = 0; i < 256; i++) img[offset(1, 0) + static_cast<size_t>(i)] = static_cast<uint8_t>(i);
  return img;
}

/* GCR nibble decode, 0xff for a code that does not exist */
uint8_t gcr_nibble(uint8_t code)
{
  static const uint8_t kCodes[16] = {
    0x0a, 0x0b, 0x12, 0x13, 0x0e, 0x0f, 0x16, 0x17, 0x09, 0x19, 0x1a, 0x1b, 0x0d, 0x1d, 0x1e, 0x15,
  };
  for (uint8_t i = 0; i < 16; i++) if (kCodes[i] == code) return i;
  return 0xff;
}

/* 5 GCR bytes to 4 bytes, false on a bad code */
bool gcr_decode(const uint8_t * in, uint8_t * out)
{
  uint64_t bits = 0;
  for (int i = 0; i < 5; i++) bits = (bits << 8) | in[i];
  for (int i = 0; i < 4; i++) {
    const uint8_t hi = gcr_nibble(static_cast<uint8_t>((bits >> (35 - 10 * i)) & 0x1f));
    const uint8_t lo = gcr_nibble(static_cast<uint8_t>((bits >> (30 - 10 * i)) & 0x1f));
    if (hi == 0xff || lo == 0xff) return false;
    out[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return true;
}

/* 16 KB ROM with code at $c000 and the reset vector pointing at it */
std::vector<uint8_t> make_rom(const std::vector<uint8_t> & code)
{
  std::vector<uint8_t> rom(Drive1541::kRomSize, 0xea);
  memcpy(rom.data(), code.data(), code.size());
  rom[0x3ffc] = 0x00;
  rom[0x3ffd] = 0xc0;
  rom[0x3ffa] = rom[0x3ffe] = 0x00;
  rom[0x3ffb] = rom[0x3fff] = 0xc0;
  return rom;
}

void test_via(void)
{
  Via6522 v;
  /* Timer 1 one shot: counter 5 flags on the clock after it counts through 0 */
  v.write(0x0e, 0xc0);  /* enable T1 interrupt */
  v.write(0x04, 5);
  v.write(0x05, 0);
  int ticks = 0;
  while (!v.irq() && ticks < 100) { v.tick(); ticks++; }
  US_CHECK_EQ_U(ticks, 6u, "T1 one shot flags the clock after the counter reaches 0");
  US_CHECK((v.read(0x0d) & 0xc0) == 0xc0, "IFR shows T1 and any");
  v.read(0x04);
  US_CHECK(!v.irq(), "reading T1 low clears the flag");
  for (int i = 0; i < 20; i++) v.tick();
  US_CHECK(!v.irq(), "one shot does not flag twice");

  /* Free running, period latch + 2 */
  Via6522 f;
  f.write(0x0b, 0x40);
  f.write(0x0e, 0xc0);
  f.write(0x04, 8);
  f.write(0x05, 0);
  int first = 0, second = 0, n = 0;
  while (second == 0 && n < 200) {
    f.tick();
    n++;
    if (f.irq()) {
      f.read(0x04);
      if (first == 0) first = n; else second = n;
    }
  }
  US_CHECK_EQ_U(second - first, 10u, "T1 free running period is latch + 2");

  /* Ports: outputs read the latch, inputs read the pins */
  Via6522 p;
  p.write(0x02, 0x0f);
  p.write(0x00, 0xa5);
  p.set_pb_pins(0x3c);
  US_CHECK_EQ_U(p.read(0x00), 0x35u, "port B mixes output latch and pins");
  US_CHECK_EQ_U(p.pb_out(), 0xf5u, "output bits, input bits read 1");

  /* CA1 edge select and handshake clear */
  Via6522 c;
  c.write(0x0c, 0x00);
  c.set_ca1(true);
  US_CHECK((c.read(0x0d) & 0x02) == 0, "negative edge mode ignores a rising edge");
  c.set_ca1(false);
  US_CHECK((c.read(0x0d) & 0x02) != 0, "falling edge sets CA1");
  c.read(0x01);
  US_CHECK((c.read(0x0d) & 0x02) == 0, "reading port A clears CA1");
  c.set_ca1(true);
  c.write(0x0c, 0x01);
  c.set_ca1(false);
  c.set_ca1(true);
  US_CHECK((c.read(0x0d) & 0x02) != 0, "positive edge mode");
  /* CA2 manual outputs */
  c.write(0x0c, 0x0c);
  US_CHECK(!c.ca2_out(), "CA2 manual low");
  c.write(0x0c, 0x0e);
  US_CHECK(c.ca2_out(), "CA2 manual high");
}

void test_gcr(void)
{
  const std::vector<uint8_t> img = make_image();
  D64Image disk;
  std::string why;
  US_CHECK(disk.parse(img.data(), img.size(), why), "image parses: %s", why.c_str());
  US_CHECK_EQ_U(disk.id1(), 'A', "disk ID 1");
  US_CHECK(disk.sector(1, 0) != nullptr && disk.sector(1, 0)[7] == 7, "sector access");
  US_CHECK(disk.sector(36, 0) == nullptr && disk.sector(1, 21) == nullptr, "sector out of range");

  Bus bus;
  Mos6526 cia(bus, CiaLine::Nmi);
  Drive1541 drive(cia, 985248);
  drive.insert(&disk);
  US_CHECK_EQ_U(drive.gcr_track(1).size(), 7692u, "zone 3 track length");
  US_CHECK_EQ_U(drive.gcr_track(18).size(), 7142u, "zone 2 track length");
  US_CHECK_EQ_U(drive.gcr_track(25).size(), 6666u, "zone 1 track length");
  US_CHECK_EQ_U(drive.gcr_track(35).size(), 6250u, "zone 0 track length");
  US_CHECK(drive.gcr_track(0).empty() && drive.gcr_track(36).empty(), "no such track");

  /* Walk track 1: every sector has a header and a data block that decode with good checksums */
  const std::vector<uint8_t> & t = drive.gcr_track(1);
  int sectors = 0;
  bool header_ok = true, data_ok = true, found_sector0 = false;
  for (size_t i = 0; i + 15 < t.size();) {
    if (t[i] != 0xff) { i++; continue; }
    size_t s = i;
    while (s < t.size() && t[s] == 0xff) s++;
    if (s - i < 5 || s + 10 > t.size()) { i = s; continue; }
    uint8_t h[8];
    if (!gcr_decode(&t[s], h) || !gcr_decode(&t[s + 5], h + 4)) { i = s; continue; }
    if (h[0] == 0x08) {
      header_ok = header_ok && h[1] == static_cast<uint8_t>(h[2] ^ h[3] ^ h[4] ^ h[5]) && h[3] == 1 &&
                  h[4] == 'B' && h[5] == 'A' && h[6] == 0x0f && h[7] == 0x0f;
      /* Data block follows the header gap */
      size_t d = s + 10;
      while (d < t.size() && t[d] != 0xff) d++;
      while (d < t.size() && t[d] == 0xff) d++;
      if (d + 325 <= t.size()) {
        uint8_t blk[260];
        for (int g = 0; g < 65; g++) data_ok = data_ok && gcr_decode(&t[d + 5 * static_cast<size_t>(g)], blk + 4 * g);
        uint8_t sum = 0;
        for (int b = 1; b <= 256; b++) sum ^= blk[b];
        data_ok = data_ok && blk[0] == 0x07 && blk[257] == sum;
        if (h[2] == 0) {
          found_sector0 = true;
          for (int b = 0; b < 256; b++) data_ok = data_ok && blk[1 + b] == static_cast<uint8_t>(b);
        }
        sectors++;
        i = d + 325;
        continue;
      }
    }
    i = s;
  }
  US_CHECK_EQ_U(sectors, 21u, "21 sectors on track 1");
  US_CHECK(header_ok, "headers carry checksum, track, ID and 0f padding");
  US_CHECK(data_ok && found_sector0, "data blocks decode with checksum and contents");
}

/* Run a test ROM, fresh drive and CIA */
struct Rig {
  Bus bus;
  Mos6526 cia;
  Drive1541 drive;
  D64Image disk;
  std::vector<uint8_t> img;
  Rig(void) : cia(bus, CiaLine::Nmi), drive(cia, 1000000)
  {
    img = make_image();
    std::string why;
    disk.parse(img.data(), img.size(), why);
    drive.insert(&disk);
  }
  void load(const std::vector<uint8_t> & code)
  {
    const std::vector<uint8_t> rom = make_rom(code);
    drive.load_rom(rom.data(), rom.size());
  }
};

void test_read(void)
{
  Rig r;
  /* Motor on, read mode, wait for sync, then take 10 bytes with the byte ready flag */
  r.load({
    0xa9, 0x6f, 0x8d, 0x02, 0x1c,   /* LDA #$6F  STA $1C02 */
    0xa9, 0x64, 0x8d, 0x00, 0x1c,   /* LDA #$64  STA $1C00 */
    0xa9, 0xee, 0x8d, 0x0c, 0x1c,   /* LDA #$EE  STA $1C0C */
    0x2c, 0x00, 0x1c, 0x30, 0xfb,   /* L1: BIT $1C00  BMI L1 */
    0xad, 0x01, 0x1c, 0xb8,         /* LDA $1C01  CLV */
    0xa2, 0x00,                     /* LDX #0 */
    0x50, 0xfe, 0xb8,               /* L2: BVC L2  CLV */
    0xad, 0x01, 0x1c,               /* LDA $1C01 */
    0x9d, 0x00, 0x03,               /* STA $0300,X */
    0xe8, 0xe0, 0x0a, 0xd0, 0xf2,   /* INX  CPX #10  BNE L2 */
    0x4c, 0x28, 0xc0,               /* JMP * */
  });
  r.drive.warm_up(6000);
  const std::vector<uint8_t> & t = r.drive.gcr_track(18);
  US_CHECK(r.drive.motor(), "motor bit reaches the drive");
  US_CHECK_EQ_U(r.drive.half_track(), 34u, "head starts on track 18");
  bool same = true;
  for (int i = 0; i < 10; i++) same = same && r.drive.ram()[0x300 + i] == t[5 + static_cast<size_t>(i)];
  US_CHECK(same, "10 bytes after the sync mark are the first header");
  US_CHECK(!r.drive.cpu().jammed(), "drive CPU runs");
}

void test_step(void)
{
  Rig r;
  /* Phase 0 to 1 to 2 steps in 2 half tracks, 2 to 1 steps back one */
  r.load({
    0xa9, 0x6f, 0x8d, 0x02, 0x1c,
    0xa9, 0x01, 0x8d, 0x00, 0x1c,
    0xa9, 0x02, 0x8d, 0x00, 0x1c,
    0xa9, 0x01, 0x8d, 0x00, 0x1c,
    0x4c, 0x0f, 0xc0,
  });
  r.drive.warm_up(200);
  US_CHECK_EQ_U(r.drive.half_track(), 35u, "stepper phases move the head by half tracks");
}

void test_iec(void)
{
  Rig r;
  /* DATA out low, then copy port B to $0300 for ever */
  r.load({
    0xa9, 0x1a, 0x8d, 0x02, 0x18,
    0xa9, 0x02, 0x8d, 0x00, 0x18,
    0xad, 0x00, 0x18, 0x8d, 0x00, 0x03,
    0x4c, 0x0a, 0xc0,
  });
  r.drive.warm_up(100);
  US_CHECK((r.cia.port_a() & 0x80) == 0, "drive pulls DATA low, C64 reads bit 7 low");
  US_CHECK((r.cia.port_a() & 0x40) != 0, "CLK stays high");
  US_CHECK((r.drive.ram()[0x300] & 0x01) != 0, "drive reads its own DATA pull, inverted");
  US_CHECK((r.drive.ram()[0x300] & 0x80) == 0, "ATN not asserted");

  /* C64 asserts ATN: CIA2 port A bit 3 */
  r.cia.io_write(0x02, 0x3f);
  r.cia.io_write(0x00, 0x08);
  r.drive.warm_up(100);
  US_CHECK((r.drive.ram()[0x300] & 0x80) != 0, "ATN reaches the drive, port B bit 7");
  US_CHECK(!r.drive.atn_line(), "ATN line low");

  /* C64 pulls CLK low as well */
  r.cia.io_write(0x00, 0x18);
  r.drive.warm_up(100);
  US_CHECK((r.drive.ram()[0x300] & 0x04) != 0, "CLK from the C64 reaches the drive");
  r.cia.io_write(0x00, 0x00);
  r.drive.warm_up(100);
  US_CHECK((r.drive.ram()[0x300] & 0x84) == 0, "lines released");
}

void test_no_disk(void)
{
  Rig r;
  r.drive.insert(nullptr);
  US_CHECK(r.drive.gcr_track(18).empty(), "no disk, no track");
  r.drive.insert(&r.disk);
  r.drive.swap(&r.disk);
  US_CHECK(r.drive.gcr_track(18).empty(), "swap empties the drive first");
}

} /* namespace */

int us_test_drive1541(void)
{
  US_TEST_BEGIN("drive/1541");

  test_via();
  test_gcr();
  test_read();
  test_step();
  test_iec();
  test_no_disk();

  US_TEST_END("drive/1541");
}

US_TEST_MAIN(us_test_drive1541)

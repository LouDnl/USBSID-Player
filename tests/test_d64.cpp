/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_d64.cpp
 * D64 reader (src/file/d64.cpp) and its use through VirtualDrive and the real KERNAL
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
#include <string>
#include <vector>

#include "d64.h"
#include "machine_harness.h"
#include "test_common.h"
#include "tests.h"
#include "vdrive.h"

using namespace usbsid;

namespace {

constexpr size_t kSize35 = 174848;
constexpr addr_t kSentinel = 0xc000;
constexpr addr_t kNameBuf  = 0x0340;
constexpr addr_t kSETLFS = 0xffba, kSETNAM = 0xffbd, kOPEN = 0xffc0, kCLOSE = 0xffc3, kCHKIN = 0xffc6,
                 kCLRCHN = 0xffcc, kCHRIN = 0xffcf, kLOAD = 0xffd5;

/* Sector offset of 35 track images, tracks 1-17 hold 21 sectors, 18-24 19, 25-30 18, 31 up 17 */
size_t offset(int track, int sec)
{
  int n = 0;
  for (int t = 1; t < track; t++) n += t < 18 ? 21 : (t < 25 ? 19 : (t < 31 ? 18 : 17));
  return static_cast<size_t>(n + sec) * 256;
}

void put_name(uint8_t * at, const char * name, size_t len)
{
  memset(at, 0xa0, len);
  memcpy(at, name, strlen(name));
}

void entry(std::vector<uint8_t> & img, int slot, uint8_t type, const char * name, int track, int sec, int blocks)
{
  uint8_t * e = img.data() + offset(18, 1) + static_cast<size_t>(slot) * 32;
  e[2] = type;
  e[3] = static_cast<uint8_t>(track);
  e[4] = static_cast<uint8_t>(sec);
  put_name(e + 5, name, 16);
  e[30] = static_cast<uint8_t>(blocks & 0xff);
  e[31] = static_cast<uint8_t>(blocks >> 8);
}

/* Disk with a one sector PRG, a two sector PRG, a SEQ file, a looping chain, a deleted and an unclosed entry */
std::vector<uint8_t> make_image(const char * disk_name)
{
  std::vector<uint8_t> img(kSize35, 0);
  uint8_t * bam = img.data() + offset(18, 0);
  bam[0] = 18; bam[1] = 1;
  for (int t = 1; t <= 35; t++) bam[4 * t] = (t == 18) ? 0 : 21;
  put_name(bam + 0x90, disk_name, 16);
  bam[0xa2] = 'D'; bam[0xa3] = '1';
  img[offset(18, 1) + 0] = 0;
  img[offset(18, 1) + 1] = 0xff;

  entry(img, 0, 0x82, "HELLO", 1, 0, 1);
  uint8_t * s = img.data() + offset(1, 0);
  s[0] = 0; s[1] = 5;                       /* last used byte index 5: 4 data bytes */
  s[2] = 0x00; s[3] = 0x40; s[4] = 0xaa; s[5] = 0xbb;

  entry(img, 1, 0x82, "BIG", 2, 0, 2);
  s = img.data() + offset(2, 0);
  s[0] = 2; s[1] = 1;
  s[2] = 0x00; s[3] = 0x50;
  for (int i = 4; i < 256; i++) s[i] = static_cast<uint8_t>(i);
  s = img.data() + offset(2, 1);
  s[0] = 0; s[1] = 11;                      /* 10 more bytes */
  for (int i = 2; i <= 11; i++) s[i] = 0xe0;

  entry(img, 2, 0x80, "GONE", 5, 0, 1);     /* DEL */
  entry(img, 3, 0x02, "OPEN", 6, 0, 1);     /* not closed */
  entry(img, 4, 0x81, "NOTES", 3, 0, 1);    /* SEQ */
  s = img.data() + offset(3, 0);
  s[0] = 0; s[1] = 4; s[2] = 'H'; s[3] = 'I'; s[4] = '!';
  entry(img, 5, 0x82, "LOOP", 4, 0, 1);
  s = img.data() + offset(4, 0);
  s[0] = 4; s[1] = 0;                       /* points at itself */
  s[2] = 0x00; s[3] = 0x60;
  return img;
}

const VFile * find(const D64Image & d, const char * name)
{
  for (const VFile & f : d.files()) if (strcmp(f.name, name) == 0) return &f;
  return nullptr;
}

void test_parse(void)
{
  const std::vector<uint8_t> img = make_image("TEST DISK");
  D64Image d;
  std::string err;
  US_CHECK(d.parse(img.data(), img.size(), err), "image parses");
  US_CHECK(strcmp(d.name(), "TEST DISK") == 0, "disk name without padding");
  US_CHECK(strcmp(d.id(), "D1") == 0, "disk id");
  US_CHECK_EQ_U(d.free_blocks(), 34u * 21u, "free blocks skip track 18");
  US_CHECK_EQ_U(d.files().size(), 4u, "HELLO, BIG, NOTES, LOOP: DEL and unclosed are skipped");
  const VFile * hello = find(d, "HELLO");
  US_CHECK(hello != nullptr && hello->size == 4 && hello->data[2] == 0xaa && hello->type == 2, "one sector file");
  const VFile * big = find(d, "BIG");
  US_CHECK(big != nullptr && big->size == 254 + 10 && big->data[1] == 0x50 && big->data[263] == 0xe0, "two sector chain");
  US_CHECK_EQ_U(big != nullptr ? big->blocks : 0u, 2u, "block count from the directory");
  const VFile * notes = find(d, "NOTES");
  US_CHECK(notes != nullptr && notes->type == 1 && notes->size == 3, "SEQ file");
  const VFile * loop = find(d, "LOOP");
  US_CHECK(loop != nullptr && loop->size == 254, "looping chain stops after one sector");
  US_CHECK_EQ_U(d.bad_chains(), 1u, "loop counted");
  US_CHECK(d.first_program() == hello, "first program");
  US_CHECK(d.find_program("B*") == big, "wildcard finds BIG");
  US_CHECK(d.find_program("NOTES") == nullptr, "SEQ is not a program");
  US_CHECK(d.find_program("NOPE") == nullptr, "unknown name");

  /* Sizes */
  std::vector<uint8_t> bad(1000, 0);
  US_CHECK(!d.parse(bad.data(), bad.size(), err) && !err.empty(), "wrong size refused with a reason");
  US_CHECK(D64Image::size_ok(175531) && D64Image::size_ok(196608) && D64Image::size_ok(197376), "other sizes");
  US_CHECK(!D64Image::size_ok(174849), "odd size");

  /* 40 tracks: a file on track 36 */
  std::vector<uint8_t> big40(196608, 0);
  memcpy(big40.data(), img.data(), img.size());
  entry(big40, 0, 0x82, "FAR", 36, 0, 1);
  uint8_t * s = big40.data() + offset(36, 0);
  s[0] = 0; s[1] = 3; s[2] = 0x34; s[3] = 0x12;
  US_CHECK(d.parse(big40.data(), big40.size(), err), "40 track image parses");
  const VFile * far = find(d, "FAR");
  US_CHECK(far != nullptr && far->size == 2 && far->data[1] == 0x12, "track 36 on a 40 track image");
  /* Same bytes with 35 tracks cannot hold it */
  std::vector<uint8_t> big35(img);
  entry(big35, 0, 0x82, "FAR", 36, 0, 1);
  US_CHECK(d.parse(big35.data(), big35.size(), err), "35 track image parses");
  const VFile * none = find(d, "FAR");
  US_CHECK(none != nullptr && none->size == 0 && d.bad_chains() >= 1u, "track out of range ends the chain");

  /* Error bytes behind the sectors do not matter */
  std::vector<uint8_t> err_img(img);
  err_img.resize(175531, 0);
  US_CHECK(d.parse(err_img.data(), err_img.size(), err) && d.files().size() == 4u, "image with error bytes");
}

/* KERNAL calls from C++ as in test_vdrive */
struct Regs { data_t a = 0, x = 0, y = 0; bool carry = false; };

bool kcall(us_test::TestC64 & c, addr_t entry_addr, data_t a, data_t x, data_t y, Regs & out)
{
  Machine & m = c.machine;
  Mos6510 & cpu = m.cpu();
  c.sync_to_instruction();
  const addr_t ret = static_cast<addr_t>(kSentinel - 1);
  data_t sp = cpu.sp();
  m.ram().dma_write(static_cast<addr_t>(0x0100 + sp--), static_cast<data_t>(ret >> 8));
  m.ram().dma_write(static_cast<addr_t>(0x0100 + sp--), static_cast<data_t>(ret & 0xff));
  cpu.sp(sp);
  cpu.a(a); cpu.x(x); cpu.y(y);
  cpu.pc(entry_addr);
  for (int i = 0; i < 2000000; i++) {
    m.tick();
    if (cpu.instruction_done() && cpu.pc() == kSentinel) {
      out = Regs{ cpu.a(), cpu.x(), cpu.y(), (cpu.p() & 0x01) != 0 };
      return true;
    }
  }
  return false;
}

void setnam(us_test::TestC64 & c, const char * name, size_t n = 0)
{
  if (n == 0) n = strlen(name);
  for (size_t i = 0; i < n; i++) c.machine.ram().dma_write(static_cast<addr_t>(kNameBuf + i), static_cast<data_t>(name[i]));
  Regs r;
  kcall(c, kSETNAM, static_cast<data_t>(n), kNameBuf & 0xff, kNameBuf >> 8, r);
}

/* Command on channel 15 then read what the drive answers */
std::vector<uint8_t> command(us_test::TestC64 & c, const std::string & cmd, size_t reads)
{
  std::vector<uint8_t> out;
  Regs r;
  setnam(c, cmd.data(), cmd.size());
  kcall(c, kSETLFS, 15, 8, 15, r);
  kcall(c, kOPEN, 0, 0, 0, r);
  kcall(c, kCHKIN, 0, 15, 0, r);
  for (size_t i = 0; i < reads; i++) {
    kcall(c, kCHRIN, 0, 0, 0, r);
    out.push_back(r.a);
  }
  kcall(c, kCLOSE, 15, 0, 0, r);
  kcall(c, kCLRCHN, 0, 0, 0, r);
  return out;
}

std::vector<uint8_t> read_dir(us_test::TestC64 & c)
{
  std::vector<uint8_t> out;
  Regs r;
  setnam(c, "$");
  kcall(c, kSETLFS, 2, 8, 0, r);
  kcall(c, kOPEN, 0, 0, 0, r);
  kcall(c, kCHKIN, 0, 2, 0, r);
  for (int i = 0; i < 4096; i++) {
    kcall(c, kCHRIN, 0, 0, 0, r);
    const data_t st = c.machine.ram().dma_read(0x90);
    if ((st & 0x02) != 0) break;
    out.push_back(r.a);
    if ((st & 0x40) != 0) break;
  }
  kcall(c, kCLOSE, 2, 0, 0, r);
  kcall(c, kCLRCHN, 0, 0, 0, r);
  return out;
}

bool contains(const std::vector<uint8_t> & v, const char * s)
{
  const size_t n = strlen(s);
  for (size_t i = 0; i + n <= v.size(); i++) if (memcmp(&v[i], s, n) == 0) return true;
  return false;
}

void test_drive(void)
{
  us_test::TestC64 c;
  US_CHECK(c.boot(), "KERNAL boots to READY.");

  const std::vector<uint8_t> img1 = make_image("DISK ONE");
  const std::vector<uint8_t> img2 = make_image("DISK TWO");
  D64Image d1, d2;
  std::string err;
  US_CHECK(d1.parse(img1.data(), img1.size(), err) && d2.parse(img2.data(), img2.size(), err), "two disks parse");

  VirtualDrive drive(c.machine.ram(), nullptr, d1.files().data(), d1.files().size(), d1.name(), d1.id());
  drive.set_disk(d1.files().data(), d1.files().size(), d1.name(), d1.id(), static_cast<int>(d1.free_blocks()));
  c.machine.mmu().attach_io1(&drive);
  const addr_t rom_load = static_cast<addr_t>(c.machine.ram().dma_read(0x0330) | (c.machine.ram().dma_read(0x0331) << 8));
  drive.install();

  /* Directory shows header, types, block counts and free count from BAM */
  const std::vector<uint8_t> dir = read_dir(c);
  US_CHECK(contains(dir, "\"DISK ONE        \" D1 2A"), "directory header from the image");
  US_CHECK(contains(dir, "\"HELLO\"") && contains(dir, "\"BIG\"") && contains(dir, "\"NOTES\""), "directory lists files");
  US_CHECK(!contains(dir, "GONE") && !contains(dir, "OPEN"), "directory hides DEL and unclosed");
  US_CHECK(contains(dir, " SEQ  "), "SEQ type shown");
  US_CHECK(contains(dir, "BLOCKS FREE."), "directory footer");
  /* 714 free blocks: low byte 0xca, high byte 0x02 before the text */
  bool free_ok = false;
  for (size_t i = 0; i + 14 < dir.size(); i++) {
    if (dir[i] == 0xca && dir[i + 1] == 0x02 && memcmp(&dir[i + 2], "BLOCKS FREE.", 12) == 0) free_ok = true;
  }
  US_CHECK(free_ok, "BLOCKS FREE from the BAM");

  /* LOAD "B*",8,1 goes to the file's own address */
  Regs r;
  setnam(c, "B*");
  kcall(c, kSETLFS, 1, 8, 1, r);
  kcall(c, kLOAD, 0, 0, 0, r);
  US_CHECK(!r.carry && c.machine.ram().dma_read(0x5000) == 0x04 && c.machine.ram().dma_read(0x5000 + 261) == 0xe0,
           "LOAD from the multi sector file");
  US_CHECK_EQ_U(r.x | (r.y << 8), 0x5000 + 262, "end address");

  /* Drive RAM: M-W then M-R gives the bytes back, M-E is accepted and does nothing */
  const std::string wr("M-W\x10\x03\x02\xab\xcd", 8);
  command(c, wr, 0);
  const std::vector<uint8_t> rd = command(c, std::string("M-R\x10\x03\x02", 6), 2);
  US_CHECK(rd.size() == 2 && rd[0] == 0xab && rd[1] == 0xcd, "M-W then M-R");
  const std::vector<uint8_t> st = command(c, std::string("M-E\x00\x03", 5), 2);
  US_CHECK(st.size() == 2 && st[0] == '0' && st[1] == '0', "M-E answers 00, OK");

  /* Swap: the other disk answers */
  drive.set_disk(d2.files().data(), d2.files().size(), d2.name(), d2.id(), static_cast<int>(d2.free_blocks()));
  const std::vector<uint8_t> dir2 = read_dir(c);
  US_CHECK(contains(dir2, "\"DISK TWO        \" D1 2A") && !contains(dir2, "DISK ONE"), "directory after a disk swap");

  /* RESTOR copies the ROM vectors back, refresh hooks them again, a program's own vector stays */
  const addr_t stub_load = static_cast<addr_t>(0xde80 + 3 * 9);
  c.machine.ram().dma_write(0x0330, static_cast<data_t>(rom_load & 0xff));
  c.machine.ram().dma_write(0x0331, static_cast<data_t>(rom_load >> 8));
  drive.refresh();
  US_CHECK_EQ_U(c.machine.ram().dma_read(0x0330) | (c.machine.ram().dma_read(0x0331) << 8), stub_load, "vector hooked again");
  c.machine.ram().dma_write(0x0330, 0x34);
  c.machine.ram().dma_write(0x0331, 0x12);
  drive.refresh();
  US_CHECK_EQ_U(c.machine.ram().dma_read(0x0330) | (c.machine.ram().dma_read(0x0331) << 8), 0x1234u, "own vector stays");
}

} /* namespace */

int us_test_d64(void)
{
  US_NEEDS_STOCK_ROMS("file/d64");
  US_TEST_BEGIN("file/d64");

  test_parse();
  test_drive();

  US_TEST_END("file/d64");
}

US_TEST_MAIN(us_test_d64)

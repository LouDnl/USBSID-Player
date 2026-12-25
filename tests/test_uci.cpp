/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_uci.cpp
 * Command interface: registers, commands, folder rules, waiting for the host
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
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "machine.h"
#include "test_common.h"
#include "tests.h"

#include "cart/uci_files.h"

using namespace usbsid;
namespace fs = std::filesystem;

namespace {

using Bytes = std::vector<data_t>;
using Clock = std::chrono::steady_clock;

enum : data_t { kPush = 0x01, kAccept = 0x02, kAbort = 0x04, kClearError = 0x08, kIrq = 0x20, kHalt = 0x80 };
constexpr data_t kDos = 1, kControl = 4;

/* ---- host folder -------------------------------------------------------- */

/**
 * @brief Folder with contents and a secret beside it, in the folder for temporary files
 *
 * Removes single names it knows at the end, a name nobody expects stays and fails the test
 */
struct Sandbox {
  fs::path top;     /* Holds c64/ and what no command may reach */
  std::string dir;  /* What the interface gets */
  std::error_code ec;

  Sandbox(void)
  {
    const auto tag = Clock::now().time_since_epoch().count();
    top = fs::temp_directory_path(ec) / ("usplayer-uci-" + std::to_string(tag));
    US_CHECK(fs::create_directory(top, ec), "test folder");
    dir = (top / "c64").string();
    make("c64"); make("c64/Games"); make("c64/Games/Deep"); make("c64/empty"); make("c64-secret");
    put("secret.txt", "secret"); put("c64-secret/secret.txt", "secret");
    put("c64/hello.prg", "hello world"); put("c64/Games/One.d64", "one"); put("c64/.hidden", "hidden");
    put("c64/Games/Deep/x", "deep");
  }
  ~Sandbox(void)
  {
    for (const char * name : { "link", "linkdir", "linkup", "linkin", "loop", "pipe", "hard", "hard2" }) gone(std::string("c64/") + name);
    for (const char * name : {
           "c64/hello.prg", "c64/Games/One.d64", "c64/Games/hello.prg", "c64/.hidden", "c64/Games/Deep/x",
           "c64/new.bin", "c64/big.bin", "c64/ram.reu", "c64/ram.bu", "c64/moved", "c64/made", "c64/Games/Deep",
           "c64/Games", "c64/empty", "c64/other.txt", "c64", "secret.txt", "c64-secret/secret.txt", "c64-secret" }) gone(name);
    US_CHECK(fs::remove(top, ec), "nothing unknown left in the test folder");
  }

  void make(const std::string & name) { fs::create_directory(top / name, ec); }
  void gone(const std::string & name) { fs::remove(top / name, ec); }
  void put(const std::string & name, const std::string & text)
  {
    FILE * f = fopen((top / name).string().c_str(), "wb");
    US_CHECK(f != nullptr, "%s made", name.c_str());
    if (f == nullptr) return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
  }
  std::string get(const std::string & name)
  {
    std::string text;
    FILE * f = fopen((top / name).string().c_str(), "rb");
    if (f == nullptr) return "(none)";
    for (int c; (c = fgetc(f)) != EOF; ) text += static_cast<char>(c);
    fclose(f);
    return text;
  }
  bool there(const std::string & name) { return fs::symlink_status(top / name, ec).type() != fs::file_type::not_found; }
};

/* ---- machine ------------------------------------------------------------ */

struct Answer {
  std::string data;
  std::string status;  /* Of the last part */
  std::vector<std::string> parts;
  bool came = false;
};

/* C64 on a JMP to itself, screen off */
struct Rig {
  Machine m;

  explicit Rig(const std::string & dir = "", bool write = false, uint32_t reu = 0, uint32_t limit_ms = 5000)
  {
    UciConfig c;
    c.on = true;
    c.dir = dir;
    c.write = write;
    c.limit_ms = limit_ms;
    US_CHECK(m.set_uci(c), "fitted");
    US_CHECK(m.set_reu(reu), "REU fitted");
    m.power_on();
    m.run(100);
    m.mmu().write(0x0000, 0x2f);
    m.mmu().write(0x0001, 0x37);
    m.mmu().write(0xd011, 0x0b);
    poke(0xc000, 0x4c); poke(0xc001, 0x00); poke(0xc002, 0xc0);
    go(0xc000);
  }

  void go(addr_t pc)
  {
    while (!m.cpu().instruction_done()) m.tick();
    m.cpu().pc(pc);
  }
  data_t peek(addr_t a) { return m.ram().dma_read(a); }
  void poke(addr_t a, data_t v) { m.ram().dma_write(a, v); }
  data_t reg(uint8_t r) { return m.mmu().read(static_cast<addr_t>(0xdf1c + r)); }
  void reg(uint8_t r, data_t v) { m.mmu().write(static_cast<addr_t>(0xdf1c + r), v); }
  unsigned state(void) { return (reg(0) >> 4) & 3u; }

  /* Run until the interface leaves busy, a host that takes its time counts too */
  bool wait(unsigned ms = 4000)
  {
    const Clock::time_point end = Clock::now() + std::chrono::milliseconds(ms);
    while (state() == 1) {
      m.run(20);
      if (Clock::now() > end) return false;
    }
    return true;
  }

  void send(const Bytes & bytes, data_t push = kPush)
  {
    for (const data_t b : bytes) reg(1, b);
    reg(0, push);
  }

  Answer ask(const Bytes & bytes)
  {
    Answer a;
    send(bytes);
    for (;;) {
      if (!wait()) return a;
      std::string part;
      a.status.clear();
      while ((reg(0) & 0x80) != 0) part += static_cast<char>(reg(2));
      while ((reg(0) & 0x40) != 0) a.status += static_cast<char>(reg(3));
      a.data += part;
      a.parts.push_back(part);
      const bool more = state() == 3;
      reg(0, kAccept);
      if (!more) break;
    }
    a.came = state() == 0;
    return a;
  }

  Answer dos(data_t command, const std::string & rest = "", data_t target = kDos)
  {
    Bytes b = { target, command };
    b.insert(b.end(), rest.begin(), rest.end());
    return ask(b);
  }
  Answer open(data_t mode, const std::string & name, data_t target = kDos)
  {
    return dos(0x02, std::string(1, static_cast<char>(mode)) + name, target);
  }
  /* Status only */
  std::string st(data_t command, const std::string & rest = "") { return dos(command, rest).status; }
};

std::string words(std::initializer_list<uint32_t> list)
{
  std::string s;
  for (const uint32_t v : list) for (unsigned i = 0; i < 4; i++) s += static_cast<char>(v >> (8 * i));
  return s;
}

std::string zero(const std::string & a, const std::string & b) { return a + std::string(1, '\0') + b; }

void check(const Answer & a, const std::string & data, const char * status, const char * what)
{
  US_CHECK(a.came, "%s: reply came", what);
  US_CHECK(a.data == data, "%s: got \"%s\" want \"%s\"", what, a.data.c_str(), data.c_str());
  US_CHECK_EQ_STR(a.status.c_str(), status, what);
}

/* ---- registers ---------------------------------------------------------- */

int test_off(void)
{
  Machine m;
  m.power_on();
  m.run(1000);
  US_CHECK(m.uci() == nullptr && !m.uci_hidden(), "none by default");
  for (unsigned n = 0; n < 200; n++) {
    m.run(7);
    const data_t bus = m.mmu().read(0xdf30);
    for (addr_t a = 0xdf1c; a < 0xdf20; a++) US_CHECK_EQ_U(m.mmu().read(a), bus, "off: open bus");
  }
  m.mmu().write(0xdf1d, 0x01);
  m.mmu().write(0xdf1c, 0x01);
  m.run(500);
  US_CHECK_EQ_U(m.mmu().read(0xdf1c), m.mmu().read(0xdf30), "off: writes do nothing");

  Rig r;
  for (unsigned n = 0; n < 200; n++) {
    r.m.run(7);
    const data_t bus = r.m.mmu().read(0xdf30);
    for (const addr_t a : { 0xdf00, 0xdf17, 0xdf18, 0xdf1b, 0xdf20, 0xdfff }) {
      US_CHECK_EQ_U(r.m.mmu().read(a), bus, "on: neighbours are open bus");
    }
  }
  UciConfig bad;
  bad.on = true;
  bad.dir = "no such folder anywhere";
  US_CHECK(!r.m.set_uci(bad) && r.m.uci() == nullptr, "wrong folder is refused");
  US_CHECK(r.m.set_uci(UciConfig()) && r.m.uci() == nullptr, "taken out");
  return 0;
}

int test_registers(void)
{
  Rig r;
  US_CHECK_EQ_U(r.reg(0), 0x00u, "idle");
  US_CHECK_EQ_U(r.reg(1), 0xc9u, "identification");
  US_CHECK_EQ_U(r.reg(2), 0x00u, "no data");
  US_CHECK_EQ_U(r.reg(3), 0x00u, "no status");
  r.reg(0, kAccept);
  US_CHECK_EQ_U(r.reg(0), 0x00u, "nothing to accept");

  r.send({ kControl, 0x01 });
  US_CHECK_EQ_U(r.reg(0), 0x11u, "busy with a new command");
  US_CHECK_EQ_U(r.reg(2), 0x00u, "no data while busy");
  r.reg(0, kAccept);
  US_CHECK_EQ_U(r.reg(0), 0x11u, "no accept while busy");
  r.reg(0, kPush);
  US_CHECK_EQ_U(r.reg(0), 0x19u, "second push is an error");
  r.reg(0, kClearError);
  US_CHECK_EQ_U(r.reg(0), 0x11u, "error cleared");
  r.m.run(90);
  US_CHECK_EQ_U(r.reg(0), 0x11u, "still busy");
  r.m.run(20);
  US_CHECK_EQ_U(r.reg(0), 0xe0u, "last data and status");
  r.reg(0, kPush);
  US_CHECK_EQ_U(r.reg(0), 0xe8u, "push ahead of accept is an error");
  r.reg(0, kClearError);
  const std::string text = "CONTROL TARGET V1.1";
  for (const char c : text) {
    US_CHECK((r.reg(0) & 0x80) != 0, "data left");
    US_CHECK_EQ_U(r.reg(2), static_cast<data_t>(c), "data");
  }
  US_CHECK_EQ_U(r.reg(0), 0x60u, "status left");
  US_CHECK_EQ_U(r.reg(2), 0x00u, "past the end");
  for (const char c : std::string("00,OK")) US_CHECK_EQ_U(r.reg(3), static_cast<data_t>(c), "status");
  US_CHECK_EQ_U(r.reg(0), 0x20u, "all read, not accepted");
  r.reg(0, kAccept);
  US_CHECK_EQ_U(r.reg(0), 0x00u, "idle again");

  /* Unread data does not leak into the following reply */
  r.send({ kControl, 0x01 });
  r.m.run(110);
  US_CHECK_EQ_U(r.reg(2), 'C', "starts at the front");
  r.reg(0, kAccept);
  check(r.ask({ kControl, 0x28 }), "Ultimate II+", "00,OK", "following command");

  Answer a = r.ask({});
  US_CHECK(a.came && a.data.empty() && a.status.empty(), "empty command");

  /* Bit 7 of the target: no reply */
  r.send({ kControl | 0x80, 0x01 });
  US_CHECK_EQ_U(r.reg(0), 0x11u, "busy without reply");
  r.m.run(110);
  US_CHECK_EQ_U(r.reg(0), 0x00u, "no reply, idle");

  /* Buffer takes 895 bytes */
  Bytes b(1000);
  for (size_t i = 0; i < b.size(); i++) b[i] = static_cast<data_t>(i * 7);
  b[0] = kDos; b[1] = 0xf0;
  a = r.ask(b);
  US_CHECK_EQ_U(a.data.size(), 895u, "largest command");
  US_CHECK(memcmp(a.data.data(), b.data(), 895) == 0, "bytes behind it are dropped");
  b.resize(895);
  a = r.ask(b);
  US_CHECK(Bytes(a.data.begin(), a.data.end()) == b, "echo of 895 bytes");
  US_CHECK_EQ_STR(a.status.c_str(), "00,OK", "echo");
  return 0;
}

int test_abort(void)
{
  Sandbox box;
  Rig r(box.dir);
  r.reg(1, 0x55);
  r.reg(0, kAbort);
  US_CHECK_EQ_U(r.reg(0), 0x04u, "abort pending");
  r.m.run(20);
  US_CHECK_EQ_U(r.reg(0), 0x00u, "abort done");
  check(r.ask({ kControl, 0x01 }), "CONTROL TARGET V1.1", "00,OK", "abort drops command bytes");

  r.send({ kControl, 0x01 });
  r.reg(0, kAbort);
  US_CHECK_EQ_U(r.reg(0), 0x15u, "abort while busy");
  US_CHECK(r.wait(), "ends");
  US_CHECK_EQ_U(r.reg(0), 0x00u, "idle");

  r.send({ kControl, 0x01 });
  US_CHECK(r.wait(), "reply came");
  r.reg(0, kAbort);
  US_CHECK_EQ_U(r.reg(0), 0x24u, "abort hides the reply");
  US_CHECK_EQ_U(r.reg(2), 0x00u, "no data");
  r.m.run(20);
  US_CHECK_EQ_U(r.reg(0), 0x00u, "idle");

  /* In the middle of a file */
  box.put("c64/big.bin", std::string(1500, 'x'));
  check(r.open(1, "big.bin"), "", "00,OK", "open");
  r.send({ kDos, 0x04, 0xdc, 0x05 });
  US_CHECK(r.wait() && r.state() == 3, "more to come");
  US_CHECK_EQ_U(r.reg(0), 0xb0u, "data, no status");
  r.reg(0, kAccept);
  US_CHECK_EQ_U(r.reg(0), 0x12u, "accepted, busy");
  r.reg(0, kAbort);
  US_CHECK(r.wait(), "ends");
  US_CHECK_EQ_U(r.reg(0), 0x00u, "idle");
  check(r.dos(0x03), "", "00,OK", "file is still open");

  /* Reset line */
  check(r.open(1, "hello.prg"), "", "00,OK", "open");
  r.send({ kControl, 0x01 });
  r.reg(0, kPush);
  r.m.reset();
  US_CHECK(r.wait() && r.reg(0) == 0, "idle after reset: %02x", r.reg(0));
  r.m.mmu().write(0, 0x2f); r.m.mmu().write(1, 0x37);
  check(r.dos(0x03), "", "00,OK", "reset leaves a file open");
  check(r.open(1, "hello.prg"), "", "00,OK", "open");
  r.dos(0x11, "Games");
  r.m.power_on();
  r.m.run(10);
  r.m.mmu().write(0, 0x2f); r.m.mmu().write(1, 0x37);
  check(r.dos(0x03), "", "84,NO FILE TO CLOSE", "power on closes files");
  check(r.dos(0x12), "/", "00,OK", "power on goes to the top");
  return 0;
}

int test_irq_and_halt(void)
{
  Rig r;
  r.send({ kControl, 0x01 }, kPush | kIrq);
  US_CHECK(!r.m.bus().irq_asserted(), "no interrupt while busy");
  US_CHECK(r.m.bus().uci() != nullptr, "watched");
  r.m.run(110);
  US_CHECK(r.m.bus().irq_asserted(), "interrupt with the reply");
  US_CHECK(r.m.bus().uci() == nullptr, "no longer watched");
  US_CHECK_EQ_U(r.reg(1), 0x49u, "identification shows it");
  US_CHECK(r.m.bus().irq_asserted(), "reading that leaves it");
  r.reg(2);
  US_CHECK(!r.m.bus().irq_asserted(), "reading data releases it");
  US_CHECK_EQ_U(r.reg(1), 0xc9u, "identification");
  r.reg(0, kAccept);
  r.send({ kControl, 0x01 }, kPush | kIrq);
  r.m.run(110);
  US_CHECK(r.m.bus().irq_asserted(), "again");
  r.reg(0, kAccept);
  US_CHECK(!r.m.bus().irq_asserted(), "accept releases it");

  /* CPU stands still for the command: LDA #$81, STA $df1c, INC $c100 ... */
  const data_t code[] = { 0x8d, 0x1c, 0xdf, 0xee, 0x00, 0xc1, 0x4c, 0x03, 0xc1 };
  for (unsigned turbo = 0; turbo < 2; turbo++) {
    TurboConfig t;
    t.mode = turbo != 0 ? TurboMode::Manual : TurboMode::Off;
    t.mhz = turbo != 0 ? 64 : 1;
    r.m.set_turbo(t);
    for (addr_t i = 0; i < sizeof(code); i++) r.poke(static_cast<addr_t>(0xc103 + i), code[i]);
    r.poke(0xc10a, 0x06); r.poke(0xc100, 0);
    r.go(0xc103);
    r.m.cpu().a(kPush | kHalt);
    r.reg(1, kControl); r.reg(1, 0x01);
    r.m.run(60);
    US_CHECK_EQ_U(r.peek(0xc100), 0u, "halted");
    r.m.run(80);
    US_CHECK(r.peek(0xc100) != 0, "goes on");
    US_CHECK_EQ_U(r.reg(0), 0xe0u, "with the reply there");
    r.reg(0, kAccept);
    r.go(0xc000);
  }
  return 0;
}

int test_targets(void)
{
  Rig r;
  for (const data_t t : { 0, 3, 5, 6, 7, 8, 15 }) {
    check(r.ask({ t, 0x01 }), "NO TARGET", "00,OK", "absent target");
    check(r.ask({ t, 0x02, 0x00 }), "", "21,UNKNOWN COMMAND", "absent target");
  }
  for (const data_t t : { 1, 2 }) check(r.ask({ t, 0x01 }), "ULTIMATE-II DOS V1.2", "00,OK", "DOS");
  check(r.ask({ 0x11, 0x01 }), "ULTIMATE-II DOS V1.2", "00,OK", "bits 4 to 6 do not count");
  for (const data_t c : { 0x23, 0x24, 0x25, 0x15, 0x41, 0x42 }) {
    check(r.ask({ kDos, c, 0x08 }), "", "99,FUNCTION NOT IMPLEMENTED", "no disks");
  }
  check(r.ask({ kDos, 0x99 }), "", "21,UNKNOWN COMMAND", "DOS");
  check(r.ask({ kDos }), "", "21,UNKNOWN COMMAND", "DOS without a command");

  /* Control: read RTC, freeze, reboot and others */
  for (const data_t c : { 0x02, 0x05, 0x06, 0x0f, 0x11, 0x20, 0x29, 0x30, 0x99 }) {
    check(r.ask({ kControl, c }), "", "21,UNKNOWN COMMAND", "control");
  }
  check(r.ask({ kControl, 0x28, 0x00 }), "Ultimate II+", "00,OK", "name");
  check(r.ask({ kControl, 0x28, 0x02 }), "", "81,INVALID PARAMS", "no such hardware info");
  SidConfig & sids = r.m.sid().config();
  sids.count = 2;
  sids.base[1] = 0xd420;
  Answer a = r.ask({ kControl, 0x28, 0x01 });
  const data_t frames[] = { 2, 0x00, 0xd4, 0, 0, 1, 0x20, 0xd4, 0, 0, 1 };
  US_CHECK(a.data == std::string(frames, frames + sizeof(frames)), "SID list, %u bytes", static_cast<unsigned>(a.data.size()));
  TurboConfig t;
  t.mode = TurboMode::Registers;
  r.m.set_turbo(t);
  check(r.ask({ kControl, 0x28 }), "Ultimate 64-II", "00,OK", "name with turbo");
  return 0;
}

/* ---- DOS ---------------------------------------------------------------- */

int test_time(void)
{
  Rig r;
  Answer a = r.dos(0x26);
  int v[6];
  US_CHECK(a.data.size() == 19 && sscanf(a.data.c_str(), "%4d/%2d/%2d %2d:%2d:%2d", v, v + 1, v + 2, v + 3, v + 4, v + 5) == 6,
           "time: %s", a.data.c_str());
  a = r.dos(0x26, std::string(1, '\1'));
  US_CHECK(a.data.size() == 23 && a.data[3] == ' ', "with day: %s", a.data.c_str());
  check(r.dos(0x26, "\2"), "", "21,UNKNOWN COMMAND", "other format");
  check(r.dos(0x27, "\x7e\1\1\1\1\1"), "", "98,FUNCTION PROHIBITED", "set time");
  return 0;
}

int test_no_folder(void)
{
  Rig r("", false, 128);
  check(r.dos(0x12), "/", "00,OK", "path");
  check(r.dos(0x13), "", "01,DIRECTORY EMPTY", "open dir");
  check(r.dos(0x14), "", "87,INTERNAL ERROR", "read dir");
  check(r.dos(0x11, "x"), "", "83,NO SUCH DIRECTORY", "change dir");
  check(r.dos(0x11, "/"), "", "00,OK", "change to top");
  check(r.open(1, "x"), "", "FILE DOESN'T EXIST", "open");
  check(r.open(1, "/etc/passwd"), "", "PATH DOESN'T EXIST", "open");
  check(r.open(6, "x"), "", "NO FILESYSTEM", "create");
  check(r.dos(0x08, "x"), "", "82,FILE NOT FOUND", "stat");
  check(r.dos(0x09, "x"), "", "FILE DOESN'T EXIST", "delete");
  check(r.dos(0x16, "x"), "", "NO FILESYSTEM", "create dir");
  check(r.dos(0x03), "", "84,NO FILE TO CLOSE", "close");
  for (const data_t c : { 0x04, 0x05, 0x06, 0x07, 0x21, 0x22 }) check(r.dos(c, words({ 0, 0 })), "", "85,NO FILE OPEN", "no file");
  Answer a = r.dos(0x08, "xxx", kControl);
  US_CHECK(a.status == "85,REU FILE CANNOT BE OPENED", "REU load: %s", a.status.c_str());
  a = r.dos(0x09, "xxx", kControl);
  US_CHECK(a.status == "85,REU FILE CANNOT BE OPENED", "REU save: %s", a.status.c_str());
  return 0;
}

int test_read(void)
{
  Sandbox box;
  Rig r(box.dir);
  check(r.open(1, "hello.prg"), "", "00,OK", "open");
  check(r.dos(0x04, std::string("\5\0", 2)), "hello", "", "read 5");
  check(r.dos(0x04, std::string("\0\1", 2)), " world", "", "rest");
  check(r.dos(0x04, std::string("\0\1", 2)), "", "", "at the end");
  check(r.dos(0x06, words({ 6 })), "", "00,OK", "seek");
  check(r.dos(0x04, std::string("\3\0", 2)), "wor", "", "read behind seek");
  check(r.dos(0x06, words({ 500 })), "", "00,OK", "seek past the end");
  check(r.dos(0x04, std::string("\3\0", 2)), "", "", "nothing there");
  Answer a = r.dos(0x07);
  US_CHECK(a.data.size() == 12 + 9 && a.status == "00,OK", "file info");
  US_CHECK(a.data.substr(0, 4) == words({ 11 }) && a.data.substr(8, 3) == "prg" && a.data.substr(12) == "hello.prg", "size and name");
  US_CHECK((a.data[11] & 0x10) == 0, "no folder");
  check(r.dos(0x05, "..xx"), "", "ACCESS DENIED", "write to a file open for reading");
  check(r.dos(0x03), "", "00,OK", "close");
  check(r.dos(0x03), "", "84,NO FILE TO CLOSE", "close again");
  check(r.open(1, "none"), "", "FILE DOESN'T EXIST", "no file");
  check(r.open(1, "none/x"), "", "PATH DOESN'T EXIST", "no folder");
  check(r.open(1, "Games"), "", "FILE DOESN'T EXIST", "a folder");

  /* In 512 byte parts */
  std::string big;
  for (unsigned i = 0; i < 70000; i++) big += static_cast<char>(i * 31 >> 3);
  box.put("c64/big.bin", big);
  check(r.open(1, "BIG.BIN"), "", "00,OK", "any case");
  a = r.dos(0x04, std::string("\x00\x04", 2));
  US_CHECK(a.parts.size() == 2 && a.parts[0].size() == 512 && a.data == big.substr(0, 1024), "two parts");
  a = r.dos(0x04, std::string("\x01\x02", 2));
  US_CHECK(a.parts.size() == 2 && a.parts[1].size() == 1 && a.data == big.substr(1024, 513), "513 bytes");
  r.dos(0x06, words({ 0 }));
  a = r.dos(0x04, "\xff\xff");
  US_CHECK(a.data == big.substr(0, 65535), "largest read, %u", static_cast<unsigned>(a.data.size()));

  /* A file of its own per DOS target */
  check(r.open(1, "hello.prg", 2), "", "00,OK", "second DOS");
  check(r.dos(0x04, std::string("\5\0", 2), 2), "hello", "", "its data");
  a = r.dos(0x04, std::string("\5\0", 2));
  US_CHECK(a.data == big.substr(65535, 5), "first DOS goes on");
  check(r.dos(0x11, "Games", 2), "", "00,OK", "its folder");
  check(r.dos(0x12), "/", "00,OK", "first stays");
  check(r.dos(0x12, "", 2), "/Games/", "00,OK", "second went");
  return 0;
}

int test_folders(void)
{
  Sandbox box;
  Rig r(box.dir);
  check(r.dos(0x12), "/", "00,OK", "top");
  check(r.dos(0x13), "", "00,OK", "open dir");
  Answer a = r.dos(0x14);
  const std::vector<std::string> want = { "\x10" "empty", "\x10" "Games", " hello.prg" };
  US_CHECK(a.parts == want, "folders first, sorted, nothing hidden: %u", static_cast<unsigned>(a.parts.size()));
  US_CHECK_EQ_STR(a.status.c_str(), "00,OK", "read dir");
  a = r.dos(0x14);
  US_CHECK(a.parts == want, "again");

  check(r.dos(0x11, "games"), "", "00,OK", "change dir");
  check(r.dos(0x11, "deep"), "", "00,OK", "deeper");
  a = r.dos(0x12);
  US_CHECK(a.data == "/games/deep/", "path: %s", a.data.c_str());
  check(r.dos(0x11, ".."), "", "00,OK", "up");
  check(r.dos(0x11, "none"), "", "83,NO SUCH DIRECTORY", "none there");
  check(r.dos(0x11, "One.d64"), "", "83,NO SUCH DIRECTORY", "a file");
  a = r.dos(0x12);
  US_CHECK(a.data == "/games/", "stays: %s", a.data.c_str());
  a = r.dos(0x08, "one.D64");
  US_CHECK(a.data.size() == 12 + 7 && a.data.substr(12) == "One.d64", "stat gives the real name");
  a = r.dos(0x08, "/GAMES");
  US_CHECK(a.data.size() == 12 + 5 && (a.data[11] & 0x10) != 0, "stat of a folder");
  check(r.dos(0x08, "none"), "", "82,FILE NOT FOUND", "stat");
  check(r.dos(0x17), "/", "00,OK", "home");
  check(r.dos(0x11, "/empty"), "", "00,OK", "from the top");
  check(r.dos(0x13), "", "01,DIRECTORY EMPTY", "empty");
  return 0;
}

int test_write(void)
{
  Sandbox box;
  Rig r(box.dir, true);
  check(r.open(2 | 4, "new.bin"), "", "00,OK", "create");
  check(r.dos(0x05, "..first"), "", "00,OK", "write");
  check(r.dos(0x05, ".. second"), "", "00,OK", "write on");
  check(r.dos(0x04, std::string("\5\0", 2)), "", "ACCESS DENIED", "read from a file open for writing");
  check(r.dos(0x03), "", "00,OK", "close");
  US_CHECK_EQ_STR(box.get("c64/new.bin").c_str(), "first second", "contents");
  check(r.open(2 | 4, "NEW.bin"), "", "FILE EXISTS", "never over a file");
  check(r.open(1 | 2, "new.bin"), "", "00,OK", "change");
  check(r.dos(0x06, words({ 6 })), "", "00,OK", "seek");
  check(r.dos(0x05, "..SEC"), "", "00,OK", "write");
  check(r.dos(0x04, std::string("\5\0", 2)), "ond", "", "read on");
  r.dos(0x03);
  US_CHECK_EQ_STR(box.get("c64/new.bin").c_str(), "first SECond", "contents");
  check(r.open(2 | 8, "new.bin"), "", "00,OK", "start over");
  r.dos(0x05, "..x");
  check(r.dos(0x06, words({ 65u << 20 })), "", "DISK IS FULL", "no huge files");
  r.dos(0x03);
  US_CHECK_EQ_STR(box.get("c64/new.bin").c_str(), "x", "cut");
  check(r.open(3 | 16, "other.txt"), "", "00,OK", "open or create");
  r.dos(0x03);

  check(r.dos(0x16, "made"), "", "00,OK", "create dir");
  check(r.dos(0x16, "MADE"), "", "FILE EXISTS", "there is one");
  check(r.dos(0x16, "none/made"), "", "PATH DOESN'T EXIST", "no parent");
  check(r.dos(0x0b, zero("new.bin", "made")), "", "00,OK", "copy");
  US_CHECK_EQ_STR(box.get("c64/made/new.bin").c_str(), "x", "copied");
  check(r.dos(0x0b, zero("new.bin", "made")), "", "FILE EXISTS", "copy never writes over a file");
  check(r.dos(0x0b, zero("new.bin", "/")), "", "00,OK", "copy onto itself");
  US_CHECK_EQ_STR(box.get("c64/new.bin").c_str(), "x", "still there");
  check(r.dos(0x0b, zero("new.bin", "none")), "", "PATH DOESN'T EXIST", "copy to nowhere");
  check(r.dos(0x0b, zero("none", "made")), "", "FILE DOESN'T EXIST", "copy of nothing");
  check(r.dos(0x0b, zero("Games", "made")), "", "ACCESS DENIED", "copy of a folder");
  check(r.dos(0x09, "made"), "", "DIRECTORY NOT EMPTY", "delete a folder with contents");
  US_CHECK(box.there("c64/made/new.bin"), "contents still there");
  check(r.dos(0x09, "Games"), "", "DIRECTORY NOT EMPTY", "delete a folder with contents");
  check(r.dos(0x09, "made/new.bin"), "", "00,OK", "delete a file");
  check(r.dos(0x09, "made"), "", "00,OK", "delete an empty folder");
  US_CHECK(!box.there("c64/made"), "gone");
  check(r.dos(0x09, "made"), "", "FILE DOESN'T EXIST", "delete nothing");
  check(r.dos(0x09, "/"), "", "INVALID NAME", "never the top folder");
  check(r.dos(0x09, ""), "", "INVALID NAME", "never the top folder");

  check(r.dos(0x0a, zero("new.bin", "moved")), "", "00,OK", "rename");
  US_CHECK(box.there("c64/moved") && !box.there("c64/new.bin"), "renamed");
  check(r.dos(0x0a, zero("moved", "hello.prg")), "", "FILE EXISTS", "never over a file");
  US_CHECK_EQ_STR(box.get("c64/hello.prg").c_str(), "hello world", "untouched");
  check(r.dos(0x0a, zero("none", "x")), "", "FILE DOESN'T EXIST", "rename nothing");
  check(r.dos(0x0a, zero("Games", "Games/Deep/in")), "", "ACCESS DENIED", "folder into itself");
  check(r.dos(0x0a, "moved"), "", "INVALID NAME", "no new name");
  return 0;
}

int test_read_only(void)
{
  Sandbox box;
  Rig r(box.dir, false, 128);
  for (const data_t mode : { 2, 3, 6, 10, 18, 4, 8, 9, 16 }) {
    check(r.open(mode, "hello.prg"), "", "WRITE PROTECTED", "open for writing");
    check(r.open(mode, "new.bin"), "", "WRITE PROTECTED", "create");
  }
  check(r.dos(0x09, "hello.prg"), "", "WRITE PROTECTED", "delete");
  check(r.dos(0x09, "empty"), "", "WRITE PROTECTED", "delete a folder");
  check(r.dos(0x0a, zero("hello.prg", "x")), "", "WRITE PROTECTED", "rename");
  check(r.dos(0x0b, zero("hello.prg", "Games")), "", "WRITE PROTECTED", "copy");
  check(r.dos(0x16, "made"), "", "WRITE PROTECTED", "create dir");
  check(r.dos(0x27, "\x7e\1\1\1\1\1"), "", "98,FUNCTION PROHIBITED", "set time");
  check(r.open(1, "hello.prg"), "", "00,OK", "open");
  check(r.dos(0x05, "..x"), "", "ACCESS DENIED", "write");
  check(r.dos(0x22, words({ 0, 16 })), "$000000 BYTES SAVED FROM REU $000000", "WRITE PROTECTED", "save REU");
  Answer a = r.dos(0x09, "ram.reu", kControl);
  US_CHECK(a.status == "85,REU FILE CANNOT BE OPENED" && a.data.find("WRITE PROTECTED") != std::string::npos, "save REU: %s", a.status.c_str());
  US_CHECK_EQ_STR(box.get("c64/hello.prg").c_str(), "hello world", "untouched");
  US_CHECK(!box.there("c64/new.bin") && !box.there("c64/made") && !box.there("c64/ram.reu") && box.there("c64/empty") &&
           !box.there("c64/Games/hello.prg"), "nothing made or gone");
  return 0;
}

/* ---- expansion RAM ------------------------------------------------------ */

int test_reu(void)
{
  Sandbox box;
  Rig r(box.dir, true, 128);
  data_t * ram = r.m.reu()->ram();
  const uint32_t all = 128u << 10;
  for (uint32_t i = 0; i < all; i++) ram[i] = static_cast<data_t>(i ^ (i >> 8));

  check(r.open(2 | 4, "big.bin"), "", "00,OK", "create");
  check(r.dos(0x22, words({ 0x100, 0x1000 })), "$001000 BYTES SAVED FROM REU $000100", "00,OK", "save");
  check(r.dos(0x22, words({ all - 2, 16 })), "$000002 BYTES SAVED FROM REU $01FFFE", "02,REQUEST TRUNCATED", "save past the end");
  check(r.dos(0x22, words({ 0x500000, 16 })), "$000000 BYTES SAVED FROM REU $500000", "02,REQUEST TRUNCATED", "save from nowhere");
  r.dos(0x03);
  const std::string saved = box.get("c64/big.bin");
  US_CHECK(saved.size() == 0x1002 && memcmp(saved.data(), ram + 0x100, 0x1000) == 0, "file has it");

  memset(ram, 0, all);
  check(r.open(1, "big.bin"), "", "00,OK", "open");
  check(r.dos(0x21, words({ 0x2000, 0x800 })), "$000800 BYTES LOADED TO REU $002000", "00,OK", "load");
  US_CHECK(memcmp(ram + 0x2000, saved.data(), 0x800) == 0 && ram[0x1fff] == 0 && ram[0x2800] == 0, "in place");
  check(r.dos(0x21, words({ 0x10000, 0x01ffffff })), "$000802 BYTES LOADED TO REU $010000", "02,REQUEST TRUNCATED", "rest of the file");
  US_CHECK(memcmp(ram + 0x10000, saved.data() + 0x800, 0x802) == 0, "rest of it");
  r.dos(0x06, words({ 0 }));
  check(r.dos(0x21, words({ all - 4, 16 })), "$000004 BYTES LOADED TO REU $01FFFC", "02,REQUEST TRUNCATED", "clipped");
  US_CHECK(memcmp(ram + all - 4, saved.data(), 4) == 0, "last bytes");

  /* Visible to the REU registers */
  Mmu & mmu = r.m.mmu();
  const data_t setup[] = { 0x00, 0x20, 0x00, 0x20, 0x00, 0x10, 0x00 };
  for (addr_t i = 0; i < 7; i++) mmu.write(static_cast<addr_t>(0xdf02 + i), setup[i]);
  mmu.write(0xdf01, 0x91);
  r.m.run(40);
  US_CHECK_EQ_U(r.peek(0x2001), static_cast<data_t>(saved[1]), "a transfer finds it");

  /* Control target: all of it, by name */
  Answer a = r.dos(0x09, "ram.reu", kControl);
  US_CHECK(a.data == words({ all }) + "REU SAVE: SAVED 131072 BYTES FROM $000000 TO /RAM.REU", "save all: %s", a.data.c_str() + 4);
  US_CHECK_EQ_STR(a.status.c_str(), "00,OK", "save all");
  US_CHECK(box.get("c64/ram.reu") == std::string(ram, ram + all), "file has all");
  ram[5] ^= 0xff;
  US_CHECK(r.dos(0x09, "ram.reu", kControl).status == "00,OK" && box.there("c64/ram.bu"), "backup kept");
  US_CHECK(box.get("c64/ram.reu") == std::string(ram, ram + all), "written over");
  US_CHECK(r.dos(0x09, "ram.reu", kControl).status == "00,OK", "third time");
  const Bytes before(ram, ram + all);
  memset(ram, 0, all);
  a = r.dos(0x08, "ram.reu", kControl);
  US_CHECK(a.data == words({ all }) + "REU LOAD: LOADED 131072 BYTES TO $000000 FROM /RAM.REU", "load all: %s", a.data.c_str() + 4);
  US_CHECK(Bytes(ram, ram + all) == before, "all back");
  a = r.dos(0x08, "none", kControl);
  US_CHECK(a.data.substr(0, 4) == words({ 0xffffffffu }) && a.status == "85,REU FILE CANNOT BE OPENED", "no file");
  check(r.dos(0x08, "", kControl), "", "81,INVALID PARAMS", "no name");

  /* None fitted */
  Rig n(box.dir, true);
  check(n.open(1, "hello.prg"), "", "00,OK", "open");
  check(n.dos(0x21, words({ 0, 5 })), "$000000 BYTES LOADED TO REU $000000", "02,REQUEST TRUNCATED", "load without REU");
  a = n.dos(0x08, "ram.reu", kControl);
  US_CHECK(a.data == words({ 0xfffffffeu }) && a.status == "84,REU NOT ENABLED", "load without REU");
  a = n.dos(0x09, "ram.reu", kControl);
  US_CHECK(a.data == words({ 0xfffffffeu }) && a.status == "84,REU NOT ENABLED", "save without REU");
  return 0;
}

/* ---- ways out of the folder --------------------------------------------- */

int test_names(void)
{
  for (const char * name : { "a", "A b", "x.prg", "con1", "console", "COM", "COM10", "LPT.TXT", "a..b", "nul_", "\xc3\xa9.prg" }) {
    US_CHECK(uci_name_ok(name), "%s is fine", name);
  }
  for (const char * name : { "", ".", "..", "...", ".hidden", "a.", "a ", "a/b", "a\\b", "c:", "c:x", "x:$DATA", "x::$DATA", "a*", "a?",
                             "a|b", "a<b", "a>b", "a\"b", "a\x01", "a\x7f", "a\n", "con", "CON", "Con.txt", "nul", "NUL.x.y", "aux", "prn",
                             "com1", "COM9.prg", "lpt0", "CONIN$", "conout$", "clock$", "nul .txt", "com\xc2\xb9" }) {
    US_CHECK(!uci_name_ok(name), "'%s' is refused", name);
  }
  US_CHECK(uci_name_ok(std::string(255, 'a')) && !uci_name_ok(std::string(256, 'a')), "length of a name");

  UciPath p = { "a", "b" };
  US_CHECK(uci_path_follow(p, "../../../../c") && uci_path_text(p) == "/c", "stops at the top: %s", uci_path_text(p).c_str());
  US_CHECK(uci_path_follow(p, "\\x/./y//z\\") && uci_path_text(p) == "/x/y/z", "separators: %s", uci_path_text(p).c_str());
  US_CHECK(!uci_path_follow(p, "ok/con/../..") && uci_path_text(p) == "/x/y/z", "refused name changes nothing");
  std::string deep;
  for (unsigned i = 0; i < 33; i++) deep += "/a";
  US_CHECK(!uci_path_follow(p, deep) && uci_path_follow(p, deep.substr(2)), "depth");
  US_CHECK(!uci_path_follow(p, "/" + std::string(250, 'a') + "/" + std::string(250, 'b')), "length of a path");
  return 0;
}

int test_escapes(void)
{
  Sandbox box;
  const std::string abs = (box.top / "secret.txt").string();
#if !defined(_WIN32)
  const std::string c64 = box.dir + "/";
  US_CHECK(symlink("../secret.txt", (c64 + "link").c_str()) == 0, "link to a file");
  US_CHECK(symlink(box.top.string().c_str(), (c64 + "linkdir").c_str()) == 0, "link to a folder");
  US_CHECK(symlink("..", (c64 + "linkup").c_str()) == 0, "link up");
  US_CHECK(symlink("hello.prg", (c64 + "linkin").c_str()) == 0, "link inside");
  US_CHECK(symlink("loop", (c64 + "loop").c_str()) == 0, "link to itself");
  US_CHECK(mkfifo((c64 + "pipe").c_str(), 0600) == 0, "pipe");
  US_CHECK(link(abs.c_str(), (c64 + "hard").c_str()) == 0, "hard link");
#endif
  /* .. ends at the top folder: these mean secret.txt inside it */
  const std::vector<std::string> inside = {
    "../secret.txt", "..\\secret.txt", "/../secret.txt", "Games/../../secret.txt", "Games/Deep/../../../secret.txt",
    "./../secret.txt", "..//secret.txt", "../c64/../secret.txt", "hello.prg/../../secret.txt",
  };
  const std::vector<std::string> ways = {
    ".../secret.txt", ".. /secret.txt", "../c64-secret/secret.txt",
    "../../../../../../../../etc/passwd", "/etc/passwd", "//etc/passwd", "\\\\server\\share\\x", "\\\\?\\C:\\x", "\\\\.\\NUL",
    "C:\\x", "C:x", "file:///etc/passwd", "~/x", "/dev/zero", "/dev/null", "/dev/stdin", "/proc/self/environ",
    "hello.prg:stream", "hello.prg::$DATA", "Games:$I30", "CON", "nul", "NUL.txt", "com1", "aux.prg", "hello.prg.", "hello.prg ",
    ".hidden", abs, "%2e%2e/secret.txt", "..%2fsecret.txt",
    "\xc0\xae\xc0\xae/secret.txt", "\xe2\x80\xa5/secret.txt",
#if !defined(_WIN32)
    "link", "LINK", "linkdir", "linkdir/secret.txt", "LinkDir/secret.txt", "linkup/secret.txt", "linkup/c64/hello.prg", "linkin",
    "loop", "loop/x", "pipe", "PIPE",
#endif
  };
  for (unsigned write = 0; write < 2; write++) {
    Rig r(box.dir, write != 0, 128);
    memset(r.m.reu()->ram(), 'R', 128u << 10);
    for (const std::string & way : inside) {
      const char * w = way.c_str();
      check(r.open(1, way), "", "FILE DOESN'T EXIST", w);
      check(r.dos(0x08, way), "", "82,FILE NOT FOUND", w);
      check(r.dos(0x09, way), "", write != 0 ? "FILE DOESN'T EXIST" : "WRITE PROTECTED", w);
      if (write == 0) continue;
      check(r.open(6, way), "", "00,OK", w);
      r.dos(0x05, "..mine");
      r.dos(0x03);
      US_CHECK_EQ_STR(box.get("c64/secret.txt").c_str(), "mine", w);
      check(r.dos(0x09, way), "", "00,OK", w);
      US_CHECK(!box.there("c64/secret.txt"), "'%s' gone", w);
      US_CHECK_EQ_STR(box.get("secret.txt").c_str(), "secret", w);
    }
    for (const std::string & way : ways) {
      const char * w = way.c_str();
      Answer a = r.open(1, way);
      US_CHECK(a.came && a.status != "00,OK", "open '%s': %s", w, a.status.c_str());
      a = r.dos(0x04, std::string("\x40\0", 2));
      US_CHECK(a.data.empty(), "'%s' reads nothing", w);
      a = r.dos(0x08, way);
      US_CHECK(a.status == "82,FILE NOT FOUND", "stat '%s': %s", w, a.status.c_str());
      a = r.dos(0x08, way, kControl);
      US_CHECK(a.status != "00,OK", "load REU from '%s'", w);
      for (const data_t mode : { 2, 6, 10, 18 }) US_CHECK(r.open(mode, way).status != "00,OK", "open '%s' for writing", w);
      US_CHECK(r.dos(0x0a, zero("hello.prg", way)).status != "00,OK", "rename to '%s'", w);
      US_CHECK(r.dos(0x16, way).status != "00,OK", "create dir '%s'", w);
      US_CHECK(r.dos(0x09, way).status != "00,OK", "delete '%s'", w);
      US_CHECK(r.dos(0x0a, zero(way, "moved")).status != "00,OK", "rename '%s'", w);
      US_CHECK(r.dos(0x0b, zero(way, "Games")).status != "00,OK", "copy '%s'", w);
    }
    for (const char * to : { "linkdir", "linkup", "/dev", "C:\\", "hello.prg/../../x" }) {
      US_CHECK(r.dos(0x0b, zero("hello.prg", to)).status != "00,OK", "copy into '%s'", to);
      const Answer a = r.dos(0x11, to);
      US_CHECK_EQ_STR(a.status.c_str(), "83,NO SUCH DIRECTORY", to);
    }
    check(r.dos(0x11, "../.."), "", "00,OK", "above the top is the top");
    check(r.dos(0x12), "/", "00,OK", "path");
    r.dos(0x13);
    Answer a = r.dos(0x14);
    for (const char * name : { "link", "loop", "pipe", "secret", "hidden" }) {
      US_CHECK(a.data.find(name) == std::string::npos, "%s is not listed", name);
    }
#if !defined(_WIN32)
    check(r.open(2, "hard"), "", write != 0 ? "ACCESS DENIED" : "WRITE PROTECTED", "write through a hard link");
    check(r.open(2 | 8, "hard"), "", write != 0 ? "ACCESS DENIED" : "WRITE PROTECTED", "cut through a hard link");
#endif
  }
  US_CHECK_EQ_STR(box.get("secret.txt").c_str(), "secret", "secret untouched");
  US_CHECK_EQ_STR(box.get("c64-secret/secret.txt").c_str(), "secret", "its neighbour too");
  US_CHECK_EQ_STR(box.get("c64/hello.prg").c_str(), "hello world", "file untouched");

#if !defined(_WIN32)
  /* Folder on the path swapped for a link after change dir */
  {
    Rig r(box.dir, true);
    check(r.dos(0x11, "empty"), "", "00,OK", "change dir");
    box.gone("c64/empty");
    US_CHECK(symlink(box.top.string().c_str(), (c64 + "empty").c_str()) == 0, "swapped");
    US_CHECK(r.open(1, "secret.txt").status == "PATH DOESN'T EXIST", "open through the swap");
    US_CHECK(r.open(6, "new.bin").status == "PATH DOESN'T EXIST" && !box.there("new.bin"), "create through the swap");
    US_CHECK(r.dos(0x09, "secret.txt").status == "PATH DOESN'T EXIST" && box.there("secret.txt"), "delete through the swap");
    check(r.dos(0x13), "", "86,CAN'T READ DIRECTORY", "list through the swap");
  }
  /* Chosen folder may be a link itself */
  Rig r(box.dir + "/linkdir/c64");
  check(r.open(1, "hello.prg"), "", "00,OK", "folder behind a link");
#endif
  return 0;
}

/* ---- waiting for the host ----------------------------------------------- */

int test_slow_host(void)
{
  Sandbox box;
  Rig r(box.dir, false, 0, 100);
  const auto ms = [](Clock::time_point from) {
    return static_cast<unsigned>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count());
  };
  r.m.uci()->slow_down(300);
  for (const data_t bits : { 0, +kHalt, +kIrq }) {
    r.send({ kDos, 0x13 }, static_cast<data_t>(kPush | bits));
    const Clock::time_point start = Clock::now();
    r.m.run(98525);
    US_CHECK(r.state() == 1, "0.1 s of the C64: still busy");
    US_CHECK(ms(start) < 200, "emulation goes on: %u ms", ms(start));
    US_CHECK(r.wait(), "reply comes");
    US_CHECK(ms(start) >= 290, "later: %u ms", ms(start));
    r.reg(0, kAccept);
  }

  /* Abort waits for the command like an Ultimate, a C64 runs on */
  r.send({ kDos, 0x13 });
  r.m.run(200);
  r.reg(0, kAbort);
  r.m.run(200);
  US_CHECK_EQ_U(r.reg(0), 0x15u, "abort pending");
  US_CHECK(r.wait() && r.reg(0) == 0, "aborted");

  /* A host that hangs */
  r.m.uci()->slow_down(1600);
  r.send({ kDos, 0x13 });
  const Clock::time_point start = Clock::now();
  US_CHECK(r.wait(), "gives up");
  US_CHECK(ms(start) >= 1000, "not too soon: %u ms", ms(start));
  std::string status;
  while ((r.reg(0) & 0x40) != 0) status += static_cast<char>(r.reg(3));
  US_CHECK_EQ_STR(status.c_str(), "I/O TIMEOUT", "says it");
  r.reg(0, kAccept);
  r.m.uci()->slow_down(0);
  check(r.dos(0x12), "/", "00,OK", "works again");

  /* Limit of a transfer */
  box.put("c64/big.bin", std::string(1000, 'x'));
  Rig t(box.dir, false, 128, 0);
  check(t.open(1, "big.bin"), "", "00,OK", "open");
  check(t.dos(0x21, words({ 0, 1000 })), "$000000 BYTES LOADED TO REU $000000", "I/O TIMEOUT", "no time to load");
  return 0;
}

/* ---- programs ----------------------------------------------------------- */

/* Sends count bytes from $c200, polls and stores data at $c300 and status at $c400 */
void put_program(Rig & r, const Bytes & command)
{
  const data_t code[] = {
    0x78,                         /* c100 sei */
    0xa2, 0x00,                   /* c101 ldx #0 */
    0xbd, 0x00, 0xc2,             /* c103 lda $c200,x */
    0x8d, 0x1d, 0xdf,             /* c106 sta $df1d */
    0xe8,                         /* c109 inx */
    0xe0, static_cast<data_t>(command.size()), /* c10a cpx #n */
    0xd0, 0xf5,                   /* c10c bne $c103 */
    0xa9, 0x01, 0x8d, 0x1c, 0xdf, /* c10e push */
    0xad, 0x1c, 0xdf,             /* c113 lda $df1c */
    0x29, 0x30, 0xc9, 0x10,       /* c116 and #$30, cmp #$10 */
    0xf0, 0xf7,                   /* c11a beq $c113 */
    0xa2, 0x00,                   /* c11c ldx #0 */
    0x2c, 0x1c, 0xdf,             /* c11e bit $df1c */
    0x10, 0x09,                   /* c121 bpl $c12c */
    0xad, 0x1e, 0xdf,             /* c123 lda $df1e */
    0x9d, 0x00, 0xc3,             /* c126 sta $c300,x */
    0xe8, 0xd0, 0xf2,             /* c129 inx, bne $c11e */
    0xa2, 0x00,                   /* c12c ldx #0 */
    0x2c, 0x1c, 0xdf,             /* c12e bit $df1c */
    0x50, 0x09,                   /* c131 bvc $c13c */
    0xad, 0x1f, 0xdf,             /* c133 lda $df1f */
    0x9d, 0x00, 0xc4,             /* c136 sta $c400,x */
    0xe8, 0xd0, 0xf2,             /* c139 inx, bne $c12e */
    0xa9, 0x02, 0x8d, 0x1c, 0xdf, /* c13c accept */
    0xee, 0x00, 0xc5,             /* c141 inc $c500 */
    0x4c, 0x44, 0xc1,             /* c144 jmp * */
  };
  for (addr_t i = 0; i < sizeof(code); i++) r.poke(static_cast<addr_t>(0xc100 + i), code[i]);
  for (size_t i = 0; i < command.size(); i++) r.poke(static_cast<addr_t>(0xc200 + i), command[i]);
  for (addr_t i = 0xc300; i < 0xc501; i++) r.poke(i, 0);
  r.go(0xc100);
}

int test_turbo(void)
{
  Sandbox box;
  for (const unsigned mhz : { 1, 64 }) {
    for (const bool badlines : { true, false }) {
      Rig r(box.dir);
      TurboConfig t;
      t.mode = mhz > 1 ? TurboMode::Manual : TurboMode::Off;
      t.mhz = static_cast<uint8_t>(mhz);
      t.badlines = badlines;
      US_CHECK(r.m.set_turbo(t), "%u MHz", mhz);
      r.m.mmu().write(0xd011, 0x1b);
      const auto text = [&](addr_t a) { std::string s; while (r.peek(a) != 0) s += static_cast<char>(r.peek(a++)); return s; };
      put_program(r, { kDos, 0x01 });
      for (unsigned i = 0; i < 1000 && r.peek(0xc500) == 0; i++) r.m.run(3000);
      US_CHECK_EQ_U(r.peek(0xc500), 1u, "ran through");
      US_CHECK_EQ_STR(text(0xc300).c_str(), "ULTIMATE-II DOS V1.2", "data");
      US_CHECK_EQ_STR(text(0xc400).c_str(), "00,OK", "status");
      /* File work, host in time or not */
      check(r.open(1, "hello.prg"), "", "00,OK", "open");
      r.m.uci()->slow_down(50);
      put_program(r, { kDos, 0x04, 0x40, 0x00 });
      for (unsigned i = 0; i < 1000 && r.peek(0xc500) == 0; i++) r.m.run(20000);
      US_CHECK_EQ_U(r.peek(0xc500), 1u, "ran through");
      US_CHECK_EQ_STR(text(0xc300).c_str(), "hello world", "file");
      US_CHECK_EQ_U(r.reg(0), 0x00u, "idle");
    }
  }
  return 0;
}

/* ---- neighbours --------------------------------------------------------- */

int test_neighbours(void)
{
  Rig r("", false, 512);
  US_CHECK_EQ_U(r.m.mmu().read(0xdf00), 0x10u, "REU status");
  r.m.mmu().write(0xdf02, 0x5a);
  US_CHECK_EQ_U(r.m.mmu().read(0xdf02), 0x5au, "REU register");
  US_CHECK_EQ_U(r.reg(0), 0x00u, "did not reach the interface");
  check(r.ask({ kControl, 0x01 }), "CONTROL TARGET V1.1", "00,OK", "beside a REU");
  US_CHECK_EQ_U(r.m.mmu().read(0xdf02), 0x5au, "REU register stays");

  SidConfig & c = r.m.sid().config();
  c.count = 2;
  c.base[1] = 0xdf40;
  US_CHECK(!r.m.uci_hidden(), "a chip at $df40 is no neighbour");
  check(r.ask({ kControl, 0x01 }), "CONTROL TARGET V1.1", "00,OK", "beside a chip at $df40");
  c.base[1] = 0xdf00;
  US_CHECK(r.m.uci_hidden() && r.m.reu_hidden(), "SID at $df00 hides both");
  r.reg(1, kControl); r.reg(1, 0x01); r.reg(0, kPush);
  r.m.run(200);
  US_CHECK(r.reg(1) != 0xc9, "SID answers");
  c.base[1] = 0xd420;
  US_CHECK(!r.m.uci_hidden(), "back");
  US_CHECK_EQ_U(r.reg(0), 0x00u, "nothing got through");
  US_CHECK_EQ_U(r.reg(1), 0xc9u, "identification");
  return 0;
}

} /* namespace */

int us_test_uci(void)
{
  US_TEST_BEGIN("cart/uci");
  test_off();
  test_registers();
  test_abort();
  test_irq_and_halt();
  test_targets();
  test_time();
  test_no_folder();
  test_read();
  test_folders();
  test_write();
  test_read_only();
  test_reu();
  test_names();
  test_escapes();
  test_slow_host();
  test_turbo();
  test_neighbours();
  US_TEST_END("cart/uci");
}

US_TEST_MAIN(us_test_uci)

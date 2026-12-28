/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_c64_view.cpp
 * C64 screen view: --type unescape and chunking, --expect hit and miss, BASIC program,
 * live view helpers (line diff, footer, redraw limit, pacing decision)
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
#include <cstring>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <thread>
#endif

#include "c64_view.h"
#include "machine_harness.h"
#include "player.h"
#include "sid_backend.h"
#include "test_common.h"
#include "tests.h"
#include "vic_render.h"

using namespace usbsid;
using namespace us_test;

namespace {

void test_unescape(void)
{
  US_CHECK_EQ_STR(type_unescape("list\\n").c_str(), "list\r", "\\n gives RETURN");
  US_CHECK_EQ_STR(type_unescape("a\\rb").c_str(), "a\rb", "\\r gives RETURN");
  US_CHECK_EQ_STR(type_unescape("a\\\\b").c_str(), "a\\b", "\\\\ gives backslash");
  US_CHECK_EQ_STR(type_unescape("a\\tb").c_str(), "a\\tb", "unknown escape kept");
  US_CHECK_EQ_STR(type_unescape("end\\").c_str(), "end\\", "trailing backslash kept");
  US_CHECK_EQ_STR(type_unescape(nullptr).c_str(), "", "nullptr gives empty");
}

/* Fill 32 entry queue, keep rest for later frames */
void test_feeder_chunks(void)
{
  TestC64 c64;
  Keyboard & keys = c64.machine.keyboard();
  const std::string text(40, 'a');
  TypeFeeder feeder(text);

  US_CHECK_EQ_U(feeder.feed(keys), 32u, "first call fills queue");
  US_CHECK_EQ_U(keys.queued(), 32u, "queue full");
  US_CHECK(!feeder.done(), "8 keys left");
  US_CHECK_EQ_U(feeder.stalls(), 1u, "full queue counted");

  size_t total = 32;
  int frames = 0;
  while (!feeder.done() && frames < 400) {
    keys.tick_frame();
    total += feeder.feed(keys);
    ++frames;
  }
  US_CHECK(feeder.done(), "all keys queued after %d frames", frames);
  US_CHECK_EQ_U(total, 40u, "every key queued once");
  US_CHECK_EQ_U(feeder.skipped(), 0u, "nothing skipped");

  TypeFeeder odd(std::string("a\x01" "b"));
  keys.reset();
  US_CHECK_EQ_U(odd.feed(keys), 2u, "two keys queued");
  US_CHECK_EQ_U(odd.skipped(), 1u, "control char skipped");
  US_CHECK(odd.done(), "done after skip");
}

void test_split_lines(void)
{
  const std::vector<std::string> l = split_lines("a\nbb\n\nc");
  US_CHECK_EQ_U(l.size(), 4u, "four lines");
  US_CHECK_EQ_STR(l[1].c_str(), "bb", "second line");
  US_CHECK_EQ_STR(l[2].c_str(), "", "empty line kept");
  US_CHECK_EQ_U(split_lines("x\ny\n").size(), 2u, "no empty last line");
  US_CHECK_EQ_U(split_lines("").size(), 0u, "empty text no lines");
}

void test_frame_diff(void)
{
  const std::vector<std::string> a = { "one", "two", "three" };
  US_CHECK_EQ_STR(frame_diff({}, a).c_str(),
                  "\x1b[1;1Hone\x1b[K\x1b[2;1Htwo\x1b[K\x1b[3;1Hthree\x1b[K",
                  "first draw writes every row");
  US_CHECK_EQ_STR(frame_diff(a, a).c_str(), "", "same frame writes nothing");

  const std::vector<std::string> b = { "one", "TWO", "three" };
  US_CHECK_EQ_STR(frame_diff(a, b).c_str(), "\x1b[2;1HTWO\x1b[K", "changed row only");

  const std::vector<std::string> c = { "one" };
  US_CHECK_EQ_STR(frame_diff(a, c).c_str(), "\x1b[2;1H\x1b[K\x1b[3;1H\x1b[K",
                  "rows beyond next erased");

  const std::vector<std::string> d = { "one", "two", "three", "four" };
  US_CHECK_EQ_STR(frame_diff(a, d).c_str(), "\x1b[4;1Hfour\x1b[K", "added row written");
}

void test_redraw_gate(void)
{
  RedrawGate gate(20);
  US_CHECK_EQ_U(gate.period_us(), 50000u, "20 fps is 50 ms");
  US_CHECK(gate.due(1000000), "first call due");
  US_CHECK(!gate.due(1010000), "10 ms later not due");
  US_CHECK(!gate.due(1049999), "1 us before period not due");
  US_CHECK(gate.due(1050000), "full period later due");
  /* Frame boundaries rarely hit slot: late call keeps cadence, 20 fps stays 20 fps */
  US_CHECK(gate.due(1110000), "slot met 10 ms late");
  US_CHECK(gate.due(1150000), "next slot on cadence, not 50 ms after late call");
  /* Stall: one redraw, no burst */
  US_CHECK(gate.due(2000000), "due after stall");
  US_CHECK(!gate.due(2000001), "no catch up burst");
  gate.force();
  US_CHECK(gate.due(2000002), "forced call due");

  RedrawGate zero(0);
  US_CHECK_EQ_U(zero.period_us(), 1000000u, "0 fps counts as 1");
  US_CHECK_EQ_U(RedrawGate().period_us(), 1000000u / kDisplayFpsDefault, "default limit");
}

void test_pacer_decision(void)
{
  /* live, device_paced, audio_clock */
  US_CHECK(display_pacer_on(true, false, false), "-n --display paced");
  US_CHECK(!display_pacer_on(true, true, false), "board paces already");
  US_CHECK(!display_pacer_on(true, false, true), "-o audio: ring is clock");
  US_CHECK(!display_pacer_on(false, false, false), "-n without view unpaced");
  US_CHECK(!display_pacer_on(false, false, true), "-o audio without view");
  US_CHECK(!display_pacer_on(false, true, false), "board without view: not view pacer");
}

void test_footer(void)
{
  TestC64 c64;
  Machine & m = c64.machine;
  m.cpu().pc(0xe5cd);
  m.cpu().a(0x12);
  m.cpu().x(0x34);
  m.cpu().y(0x56);
  m.cpu().sp(0xf3);
  m.cpu().p(0xa5); /* N, I, C set; U always shown as '-' */

  ViewInfo info;
  info.frame = 1234;
  info.state = "||";
  info.late = 7;
  const std::vector<std::string> lines = split_lines(view_footer(m, info, "audio : stereo"));
  US_CHECK_EQ_U(lines.size(), 4u, "four footer lines");
  if (lines.size() != 4) return;

  US_CHECK_EQ_STR(lines[0].c_str(), "frame 1234  ||  late 7  keys player", "line 1");
  char want[160];
  snprintf(want, sizeof(want), "PC $e5cd  A $12  X $34  Y $56  SP $f3  P Nv-bdIzC  $01 $%02x",
           m.mmu().port_read());
  US_CHECK_EQ_STR(lines[1].c_str(), want, "line 2");
  const unsigned d018 = m.vic().peek(0x18);
  const unsigned bank = m.mmu().vic_bank() & 3u;
  snprintf(want, sizeof(want),
           "$d011 $%02x  $d016 $%02x  $d018 $%02x  $d020 $%02x  $d021 $%02x  bank %u  screen $%04x",
           m.vic().peek(0x11), m.vic().peek(0x16), d018, m.vic().peek(0x20), m.vic().peek(0x21),
           bank, (bank << 14) | (((d018 >> 4) & 0x0fu) << 10));
  US_CHECK_EQ_STR(lines[2].c_str(), want, "line 3");
  US_CHECK_EQ_STR(lines[3].c_str(), "audio : stereo", "line 4 message");

  US_CHECK_EQ_U(split_lines(view_footer(m, info, "")).size(), 3u,
                "empty message adds no line, live view pads it");

  info.keys = "c64";
  US_CHECK_EQ_STR(split_lines(view_footer(m, info, ""))[0].c_str(),
                  "frame 1234  ||  late 7  keys c64", "line 1 in C64 key mode");

  info.keys_queued = 150;
  std::vector<std::string> pasted = split_lines(view_footer(m, info, "audio : stereo"));
  US_CHECK_EQ_U(pasted.size(), 4u, "four lines with backlog");
  if (pasted.size() == 4) US_CHECK_EQ_STR(pasted[3].c_str(), "keys : 150 queued", "backlog replaces message");
  info.keys_dropped = 12;
  pasted = split_lines(view_footer(m, info, ""));
  if (pasted.size() == 4) US_CHECK_EQ_STR(pasted[3].c_str(), "keys : 150 queued, 12 dropped", "dropped only if cap hit");
  info.keys_queued = 0;
  US_CHECK_EQ_U(split_lines(view_footer(m, info, "")).size(), 3u, "empty backlog shows message again");

  /* A VIC mode note uses the message row: four lines, same as with a message */
  m.vic().io_write(0x11, 0x3b);
  const std::vector<std::string> noted = split_lines(view_footer(m, info, ""));
  US_CHECK_EQ_U(noted.size(), kFooterRows, "mode note keeps the footer height");
  if (noted.size() == kFooterRows) US_CHECK(noted[3].compare(0, 7, "mode : ") == 0, "mode note text");
  US_CHECK_EQ_U(split_lines(view_footer(m, info, "audio : stereo")).size(), kFooterRows,
                "message row has same height");
}

/* Expected event: kind plus matrix place for C64 keys */
struct WantKey {
  TermKey::Kind kind;
  uint8_t row;
  uint8_t col;
  bool shift;
};

constexpr WantKey key(KeyPos p, bool shift = false)
{
  return WantKey{ TermKey::C64, p.row, p.col, shift };
}
constexpr WantKey kToggle = { TermKey::Toggle, 0, 0, false };
constexpr WantKey kQuit   = { TermKey::Quit, 0, 0, false };

struct KeyCase {
  const char * name;
  const char * bytes;   /* fed as one burst, then flush() */
  size_t len;           /* 0: strlen */
  bool conio;
  std::vector<WantKey> want;
};

void check_keys(const KeyCase & c)
{
  KeyDecoder dec(c.conio);
  std::vector<TermKey> got;
  const size_t len = c.len != 0 ? c.len : strlen(c.bytes);
  for (size_t i = 0; i < len; i++) dec.feed(static_cast<uint8_t>(c.bytes[i]), got);
  dec.flush(got);

  bool same = got.size() == c.want.size();
  for (size_t i = 0; same && i < got.size(); i++) {
    const WantKey & w = c.want[i];
    same = got[i].kind == w.kind;
    if (same && w.kind == TermKey::C64) {
      same = got[i].pos.row == w.row && got[i].pos.col == w.col && got[i].pos.shift == w.shift;
    }
  }
  US_CHECK(same, "keys: %s (got %zu events, want %zu)", c.name, got.size(), c.want.size());
}

#if defined(US_KITTY) && US_KITTY
void test_picture_width(void)
{
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(500, 0)), 320u, "wide terminal caps at 320");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(159, 0)), 144u, "steps of 16");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(79, 0)), 64u, "narrow width is still a width");
  /* 100 picture rows and 4 footer rows fit 104, fewer rows shrink the picture */
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(400, 104)), 320u, "rows for full size");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(400, 103)), 304u, "one row short");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(400, 54)), 160u, "50 rows give half size");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(400, 3)), 0u, "no room under the footer");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(400, 100, 0)), 320u, "hidden footer frees rows");
  US_CHECK_EQ_U(static_cast<unsigned>(picture_width(400, 50, 0)), 160u, "50 rows without footer");
  US_CHECK_EQ_U(static_cast<unsigned>(kPictureMinCols), 48u, "smallest picture");
  US_CHECK_EQ_U(static_cast<unsigned>(kPictureMaxCols), 320u, "largest picture");
}
#endif

void test_key_decoder(void)
{
  KeyPos a, h, q, z, one, excl, colon;
  key_for_char('a', a);
  key_for_char('z', z);
  key_for_char('h', h);
  key_for_char('q', q);
  key_for_char('1', one);
  key_for_char('!', excl);
  key_for_char(':', colon);

  const KeyPos up = kKeyCrsrDown, left = kKeyCrsrRight;
  const std::vector<KeyCase> cases = {
    /* Plain bytes */
    { "a plain, A shifted", "aA", 0, false, { key(a), key(a, true) } },
    { "Z shifted, z plain", "Zz", 0, false, { key(z, true), key(z) } },
    { "uppercase same in conio mode", "aA", 0, true, { key(a), key(a, true) } },
    { "Esc then uppercase", "\x1bQ", 0, false, { key(kKeyRunStop), key(q, true) } },
    { "digit, shifted symbol", "1!:", 0, false, { key(one), key(excl, true), key(colon) } },
    { "CR and LF give RETURN", "\r\n", 0, false, { key(kKeyReturn), key(kKeyReturn) } },
    { "DEL and BS give DEL", "\x7f\b", 0, false, { key(kKeyDelete), key(kKeyDelete) } },
    { "space", " ", 0, false, { key(kKeySpace) } },
    { "Tab toggles", "\t", 0, false, { kToggle } },
    { "Ctrl-C quits", "\x03", 0, false, { kQuit } },
    { "other control and high bytes dropped", "\x01\x80\xc3\xa9", 0, false, {} },
    /* Esc */
    { "lone Esc on flush is RUN/STOP", "\x1b", 0, false, { key(kKeyRunStop) } },
    { "Esc then letter", "\x1bq", 0, false, { key(kKeyRunStop), key(q) } },
    { "Esc Esc", "\x1b\x1b", 0, false, { key(kKeyRunStop), key(kKeyRunStop) } },
    { "Esc then Tab", "\x1b\t", 0, false, { key(kKeyRunStop), kToggle } },
    /* Arrows, CSI and SS3 */
    { "CSI up", "\x1b[A", 0, false, { key(up, true) } },
    { "CSI down", "\x1b[B", 0, false, { key(kKeyCrsrDown) } },
    { "CSI right", "\x1b[C", 0, false, { key(kKeyCrsrRight) } },
    { "CSI left", "\x1b[D", 0, false, { key(left, true) } },
    { "SS3 up", "\x1bOA", 0, false, { key(up, true) } },
    { "SS3 down", "\x1bOB", 0, false, { key(kKeyCrsrDown) } },
    { "SS3 right", "\x1bOC", 0, false, { key(kKeyCrsrRight) } },
    { "SS3 left", "\x1bOD", 0, false, { key(left, true) } },
    { "modified arrow keeps base key", "\x1b[1;5C", 0, false, { key(kKeyCrsrRight) } },
    /* Home */
    { "CSI H", "\x1b[H", 0, false, { key(kKeyHome) } },
    { "SS3 H", "\x1bOH", 0, false, { key(kKeyHome) } },
    { "CSI 1~", "\x1b[1~", 0, false, { key(kKeyHome) } },
    { "CSI 7~", "\x1b[7~", 0, false, { key(kKeyHome) } },
    /* Insert, Delete */
    { "Insert is INST", "\x1b[2~", 0, false, { key(kKeyDelete, true) } },
    { "Delete is DEL", "\x1b[3~", 0, false, { key(kKeyDelete) } },
    /* F1-F8 */
    { "SS3 F1-F4", "\x1bOP\x1bOQ\x1bOR\x1bOS", 0, false,
      { key(kKeyF1), key(kKeyF1, true), key(kKeyF3), key(kKeyF3, true) } },
    { "CSI 11~-14~ F1-F4", "\x1b[11~\x1b[12~\x1b[13~\x1b[14~", 0, false,
      { key(kKeyF1), key(kKeyF1, true), key(kKeyF3), key(kKeyF3, true) } },
    { "CSI 15~-19~ F5-F8", "\x1b[15~\x1b[17~\x1b[18~\x1b[19~", 0, false,
      { key(kKeyF5), key(kKeyF5, true), key(kKeyF7), key(kKeyF7, true) } },
    { "Linux console F1-F5", "\x1b[[A\x1b[[B\x1b[[C\x1b[[D\x1b[[E", 0, false,
      { key(kKeyF1), key(kKeyF1, true), key(kKeyF3), key(kKeyF3, true), key(kKeyF5) } },
    { "modified F1 keeps base key", "\x1b[1;2P", 0, false, { key(kKeyF1) } },
    /* Unknown sequences give nothing, text after them is kept */
    { "unknown CSI swallowed", "\x1b[5~\x1b[24~\x1b[1;5F\x1b[?1;2cA", 0, false, { key(a, true) } },
    { "unknown SS3 swallowed", "\x1bOxa", 0, false, { key(a) } },
    { "partial CSI dropped on flush", "\x1b[1", 0, false, {} },
    /* Windows conio: prefix 0 or 224 plus scan code */
    { "conio arrows", "\xe0H\xe0P\xe0M\xe0K", 0, true,
      { key(up, true), key(kKeyCrsrDown), key(kKeyCrsrRight), key(left, true) } },
    { "conio Home Insert Delete", "\xe0G\xe0R\xe0S", 0, true,
      { key(kKeyHome), key(kKeyDelete, true), key(kKeyDelete) } },
    { "conio F1-F8", "\0;\0<\0=\0>\0?\0@\0A\0B", 16, true,
      { key(kKeyF1), key(kKeyF1, true), key(kKeyF3), key(kKeyF3, true),
        key(kKeyF5), key(kKeyF5, true), key(kKeyF7), key(kKeyF7, true) } },
    { "conio Enter Backspace Esc", "\r\b\x1b", 0, true,
      { key(kKeyReturn), key(kKeyDelete), key(kKeyRunStop) } },
    { "conio unknown scan code", "\0Da", 3, true, { key(a) } },
    { "VT mode: 224 is not prefix", "\xe0H", 0, false, { key(h, true) } },
  };
  for (const KeyCase & c : cases) check_keys(c);

  /* Sequence split over two feeds without flush in between */
  KeyDecoder dec(false);
  std::vector<TermKey> got;
  dec.feed(0x1b, got);
  US_CHECK(got.empty() && dec.pending(), "keys: Esc alone waits");
  dec.feed('[', got);
  dec.feed('C', got);
  US_CHECK(got.size() == 1 && got[0].pos.row == kKeyCrsrRight.row &&
           got[0].pos.col == kKeyCrsrRight.col && !got[0].pos.shift && !dec.pending(),
           "keys: split CSI right");
}

/* Matrix places held down in this frame, scanned like the KERNAL does */
std::vector<KeyPos> held_keys(Machine & m)
{
  std::vector<KeyPos> held;
  Mos6526 & cia = m.cia1();
  cia.io_write(2, 0xff);
  cia.io_write(3, 0x00);
  for (uint8_t r = 0; r < 8; r++) {
    cia.io_write(0, static_cast<data_t>(~(1u << r)));
    const data_t cols = static_cast<data_t>(~cia.io_read(1));
    for (uint8_t c = 0; c < 8; c++) {
      if (cols & (1u << c)) held.push_back(KeyPos{ r, c, false });
    }
  }
  return held;
}

/* Paste of 200 keys: nothing lost, order kept, queue never above 32, cap counted */
void test_key_backlog(void)
{
  TestC64 c64;
  Keyboard & keys = c64.machine.keyboard();
  KeyBacklog backlog;

  const std::string text = "abcdefghijklmnopqrstuvwxyz0123456789";
  std::vector<KeyPos> want;
  for (size_t i = 0; i < 200; i++) {
    KeyPos k;
    key_for_char(text[i % text.size()], k);
    want.push_back(k);
    US_CHECK(backlog.push(k), "push %zu accepted", i);
    backlog.pump(keys);
  }
  US_CHECK_EQ_U(keys.queued(), 32u, "keyboard queue full");
  US_CHECK_EQ_U(backlog.size(), 168u, "rest waits in backlog");
  US_CHECK_EQ_U(backlog.dropped(), 0u, "nothing dropped");

  size_t seen = 0;
  bool order_ok = true;
  bool queue_ok = true;
  for (int frame = 0; frame < 5000 && (keys.busy() || backlog.size() > 0); frame++) {
    keys.tick_frame();
    backlog.pump(keys);
    if (keys.queued() > 32) queue_ok = false;
    const std::vector<KeyPos> held = held_keys(c64.machine);
    if (held.empty()) continue;
    if (held.size() != 1 || seen >= want.size() ||
        held[0].row != want[seen].row || held[0].col != want[seen].col) {
      order_ok = false;
      break;
    }
    ++seen;
    /* Key stays down for several frames: wait for it to be released */
    while (!held_keys(c64.machine).empty()) keys.tick_frame(), backlog.pump(keys);
  }
  US_CHECK(order_ok, "backlog keys reach keyboard in order (seen %zu)", seen);
  US_CHECK(queue_ok, "queue stays within 32 entries");
  US_CHECK_EQ_U(seen, 200u, "all 200 keys typed");
  US_CHECK_EQ_U(backlog.size(), 0u, "backlog empty");

  /* Cap */
  keys.reset();
  KeyBacklog full;
  KeyPos k;
  key_for_char('a', k);
  for (size_t i = 0; i < 32 + KeyBacklog::kCap + 5; i++) {
    full.push(k);
    full.pump(keys);
  }
  US_CHECK_EQ_U(full.size(), KeyBacklog::kCap, "backlog capped at 4096");
  US_CHECK_EQ_U(full.dropped(), 5u, "keys beyond cap counted");
  US_CHECK(!full.push(k), "full backlog refuses");
  US_CHECK_EQ_U(full.dropped(), 6u, "refusal counted");
}

#if US_EMBED_ROMS
/* Build 10 PRINT "text" at $0801 */
std::vector<data_t> basic_print(const char * text)
{
  std::vector<data_t> line = { 0x0a, 0x00, 0x99, 0x20, 0x22 };
  for (const char * c = text; *c != '\0'; c++) line.push_back(static_cast<data_t>(*c));
  line.push_back(0x22);
  line.push_back(0x00);

  const unsigned next = 0x0801u + 2u + static_cast<unsigned>(line.size());
  std::vector<data_t> prg = { 0x01, 0x08 };
  prg.push_back(static_cast<data_t>(next & 0xff));
  prg.push_back(static_cast<data_t>(next >> 8));
  prg.insert(prg.end(), line.begin(), line.end());
  prg.push_back(0x00);
  prg.push_back(0x00);
  return prg;
}

void test_basic_expect_and_type(void)
{
  TestC64 c64;
  NullSidBackend backend;
  c64.machine.set_sid_backend(backend);
  Player player(c64.machine);

  const std::vector<data_t> prg = basic_print("HELLO WORLD");
  US_CHECK(player.load_prg(prg.data(), prg.size()), "BASIC program loads");
  US_CHECK(player.prg().is_basic(), "loads at BASIC start");
  US_CHECK(player.init_prg(), "program starts");
  player.run_frames(60);

  US_CHECK(screen_contains(c64.machine, "HELLO WORLD"), "expect hit: printed text");
  US_CHECK(screen_contains(c64.machine, "READY."), "expect hit: READY.");
  US_CHECK(!screen_contains(c64.machine, "GOODBYE"), "expect miss: text not printed");
  US_CHECK(!screen_contains(c64.machine, "hello world"), "expect miss: case sensitive");
  US_CHECK(!screen_contains(c64.machine, ""), "empty text never matches");

  /* Type line longer than 32 entry queue */
  TypeFeeder feeder(type_unescape("print \"abcdefghijklmnopqrstuvwxyz0123456789\"\\n"));
  int frames = 0;
  while ((!feeder.done() || player.typing()) && frames < 600) {
    player.run_frame();
    feeder.feed(c64.machine.keyboard());
    ++frames;
  }
  player.run_frames(30);

  US_CHECK(feeder.done() && !player.typing(), "typing done after %d frames", frames);
  US_CHECK(feeder.stalls() > 0, "queue was full at least once");
  /* Match whole string: echo wraps at 40 columns, PRINT output does not */
  US_CHECK(screen_contains(c64.machine, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"),
           "typed PRINT ran");
  US_CHECK(!screen_contains(c64.machine, "?SYNTAX"), "no syntax error");
}
#endif

#if !defined(_WIN32)
/* Run call with stdout on a pseudo terminal of 100 x 40, returns bytes it got */
template <typename F> std::string on_terminal(F call)
{
  std::string out;
  const int master = posix_openpt(O_RDWR | O_NOCTTY);
  const bool ready = master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0;
  const int slave = ready ? open(ptsname(master), O_RDWR | O_NOCTTY) : -1;
  US_CHECK(slave >= 0, "pseudo terminal opens");
  if (slave < 0) {
    if (master >= 0) close(master);
    return out;
  }
  struct winsize ws = {};
  ws.ws_col = 100;
  ws.ws_row = 40;
  US_CHECK(ioctl(slave, TIOCSWINSZ, &ws) == 0, "terminal size set");
  fflush(stdout);
  const int keep = dup(STDOUT_FILENO);
  dup2(slave, STDOUT_FILENO);
  close(slave);
  /* Drain while call writes, a picture is larger than the terminal buffer */
  std::thread drain([&]() {
    char buf[4096];
    ssize_t n;
    while ((n = read(master, buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
  });
  call();
  fflush(stdout);
  tcdrain(STDOUT_FILENO);
  dup2(keep, STDOUT_FILENO); /* last user of terminal side gone, read ends */
  drain.join();
  close(keep);
  close(master);
  return out;
}

void vic_frames(Machine & m, unsigned count)
{
  const uint64_t end = m.vic().frames() + count;
  while (m.vic().frames() < end) m.vic().tick();
}

/* Read collision registers, expect both collisions and IRQ, acknowledge */
void check_collisions(Machine & m, const char * when)
{
  US_CHECK((m.vic().irq_flags() & 0x06) == 0x06, "%s: collision IRQ flags", when);
  US_CHECK(m.bus().irq_asserted(), "%s: IRQ line", when);
  US_CHECK(m.vic().io_read(0x1e) == 3, "%s: $d01e", when);
  US_CHECK(m.vic().io_read(0x1f) == 1, "%s: $d01f", when);
  m.vic().io_write(0x19, 0x0f);
}

/* View only reads: text screen and picture leave capture and collisions alone */
void test_view_keeps_collisions(void)
{
  Machine m;
  for (addr_t a = 0x0400; a < 0x0800; a++) m.ram().dma_write(a, 0);
  for (addr_t a = 0x2000; a < 0x4000; a++) m.ram().dma_write(a, 0);
  /* Glyph 1 top left, sprites 0 and 1 over it and over each other */
  m.ram().dma_write(0x0400, 1);
  for (addr_t a = 0x2008; a < 0x2010; a++) m.ram().dma_write(a, 0xff);
  for (addr_t a = 0x3000; a < 0x3080; a++) m.ram().dma_write(a, 0xff);
  m.ram().dma_write(0x07f8, 0xc0);
  m.ram().dma_write(0x07f9, 0xc1);
  const uint8_t regs[][2] = {
    { 0x11, 0x1b }, { 0x16, 0xc8 }, { 0x18, 0x18 }, { 0x00, 24 }, { 0x01, 50 }, { 0x02, 40 },
    { 0x03, 55 }, { 0x27, 7 }, { 0x28, 7 }, { 0x1a, 0x06 }, { 0x15, 0x03 },
  };
  for (const auto & r : regs) m.vic().io_write(r[0], r[1]);
  vic_line_capture(m, true); /* as main does before the program runs */

  LiveView view;
  const ViewInfo info{};
  on_terminal([&]() { view.open(); view.draw(m, info); });
  US_CHECK(view.active(), "view opens");
  vic_frames(m, 3);
  check_collisions(m, "text screen");

#if defined(US_KITTY) && US_KITTY
  /* Inline pixels: shared memory objects would stay behind without a terminal to unlink them */
  setenv("USBSID_KITTY_SHM", "0", 1);
  const char * image = "\x1b_Ga=T";
  /* Without kitty graphics g and a picture start keep text */
  US_CHECK(!view.toggle_pixels(), "g keeps text without kitty graphics");
  view.set_pixels(true);
  std::string out = on_terminal([&]() { view.draw(m, info); });
  US_CHECK(out.find(image) == std::string::npos, "no image without kitty graphics");
  view.set_pixels(false);
  view.set_kitty(true);

  for (int round = 0; round < 2; round++) {
    const bool picture = view.toggle_pixels();
    out = on_terminal([&]() { view.draw(m, info); });
    US_CHECK((out.find(image) != std::string::npos) == picture, "image with the picture only");
    US_CHECK(m.vic().line_capture(), "capture stays on");
    vic_frames(m, 1);
    check_collisions(m, picture ? "picture" : "text again");
  }

  /* Picture is there as soon as g shows it again */
  view.toggle_pixels();
  out = on_terminal([&]() { view.draw(m, info); });
  US_CHECK(out.find(image) != std::string::npos, "image shows again");
  const std::vector<uint8_t> frame = vic_render(m);
  US_CHECK(m.vic().line_frame() != nullptr, "a captured frame exists");
  bool sprite = false;
  for (uint8_t c : frame) sprite = sprite || (c == 7);
  US_CHECK(sprite, "sprite in the picture");
  unsetenv("USBSID_KITTY_SHM");
#endif
  on_terminal([&]() { view.close(); });
}
#endif

} /* namespace */

int us_test_c64_view(void)
{
  US_TEST_BEGIN("host/c64_view");

  test_unescape();
  test_feeder_chunks();
  test_split_lines();
  test_frame_diff();
  test_redraw_gate();
  test_pacer_decision();
  test_footer();
#if defined(US_KITTY) && US_KITTY
  test_picture_width();
#endif
  test_key_decoder();
  test_key_backlog();
#if !defined(_WIN32)
  test_view_keeps_collisions();
#endif
#if US_EMBED_ROMS
  test_basic_expect_and_type();
#else
  printf("  skipped BASIC program, no ROMs in this build\n");
#endif

  US_TEST_END("host/c64_view");
}

US_TEST_MAIN(us_test_c64_view)

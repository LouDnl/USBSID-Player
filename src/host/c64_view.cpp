/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * c64_view.cpp
 * C64 screen view for command line player: typed input, expected text, screen dump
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

#include "c64_view.h"

#include <chrono>
#include <csignal>
#include <cstdio>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <io.h>
  #include <windows.h>
  #ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
    #define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
  #endif
#else
  #include <unistd.h>
#endif

#include "mos6510.h"
#include "screen_text.h"

namespace usbsid {

std::string type_unescape(const char * text)
{
  std::string out;
  if (text == nullptr) return out;

  for (const char * p = text; *p != '\0'; p++) {
    if (*p != '\\' || p[1] == '\0') { out += *p; continue; }
    const char e = *++p;
    if (e == 'n' || e == 'r') out += '\r';
    else if (e == '\\') out += '\\';
    else { out += '\\'; out += e; }
  }
  return out;
}

size_t TypeFeeder::feed(Keyboard & keys)
{
  size_t queued = 0;
  while (pos_ < text_.size()) {
    KeyPos key;
    if (!key_for_char(text_[pos_], key)) { ++skipped_; ++pos_; continue; }
    if (!keys.tap(key)) { ++stalls_; break; }
    ++queued;
    ++pos_;
  }
  return queued;
}

bool KeyBacklog::push(KeyPos key)
{
  if (q_.size() >= kCap) { ++dropped_; return false; }
  q_.push_back(key);
  return true;
}

size_t KeyBacklog::pump(Keyboard & keys)
{
  size_t queued = 0;
  while (!q_.empty() && keys.tap(q_.front())) {
    q_.pop_front();
    ++queued;
  }
  return queued;
}

bool screen_contains(Machine & machine, const std::string & text)
{
  if (text.empty()) return false;
  return screen_grab(machine, false).find(text) != std::string::npos;
}

bool display_dump(Machine & machine, const char * path, bool ansi)
{
  const std::string screen = screen_grab(machine, ansi);
  const bool to_stdout = path[0] == '-' && path[1] == '\0';
  FILE * out = to_stdout ? stdout : fopen(path, "w");
  if (out == nullptr) return false;
  const bool ok = fwrite(screen.data(), 1, screen.size(), out) == screen.size();
  if (to_stdout) { fflush(out); return ok; }
  return (fclose(out) == 0) && ok;
}

bool display_pacer_on(bool live, bool device_paced, bool audio_clock)
{
  return live && !device_paced && !audio_clock;
}

bool RedrawGate::due(uint64_t now_us)
{
  if (armed_ && now_us < next_us_) return false;
  /* Keep cadence when slot is met late by less than a period, restart after stall */
  next_us_ = (armed_ && now_us - next_us_ < period_us_) ? next_us_ + period_us_
                                                        : now_us + period_us_;
  armed_ = true;
  return true;
}

std::vector<std::string> split_lines(const std::string & text)
{
  std::vector<std::string> lines;
  size_t at = 0;
  while (at < text.size()) {
    const size_t end = text.find('\n', at);
    if (end == std::string::npos) { lines.push_back(text.substr(at)); break; }
    lines.push_back(text.substr(at, end - at));
    at = end + 1;
  }
  return lines;
}

std::string frame_diff(const std::vector<std::string> & prev,
                       const std::vector<std::string> & next)
{
  std::string out;
  char pos[40];
  for (size_t i = 0; i < next.size(); i++) {
    if (i < prev.size() && prev[i] == next[i]) continue;
    snprintf(pos, sizeof(pos), "\x1b[%zu;1H", i + 1);
    out += pos;
    out += next[i];
    out += "\x1b[K";
  }
  for (size_t i = next.size(); i < prev.size(); i++) {
    snprintf(pos, sizeof(pos), "\x1b[%zu;1H\x1b[K", i + 1);
    out += pos;
  }
  return out;
}

std::string view_footer(Machine & machine, const ViewInfo & info, const std::string & message)
{
  Mos6510 & cpu = machine.cpu();
  Mos6569 & vic = machine.vic();
  const data_t p = cpu.p();
  static const char kFlagNames[] = "NV-BDIZC";
  char flags[9];
  for (int b = 0; b < 8; b++) {
    const bool set = (p & (0x80 >> b)) != 0;
    const char c = kFlagNames[b];
    flags[b] = (c == '-') ? '-' : (set ? c : static_cast<char>(c - 'A' + 'a'));
  }
  flags[8] = '\0';

  const data_t memptr = vic.peek(0x18);
  const unsigned bank = machine.mmu().vic_bank() & 3u;
  const unsigned screen = (bank << 14) | (((memptr >> 4) & 0x0fu) << 10);

  char buf[320];
  snprintf(buf, sizeof(buf),
           "frame %llu  %s  late %llu  keys %s\n"
           "PC $%04x  A $%02x  X $%02x  Y $%02x  SP $%02x  P %s  $01 $%02x\n"
           "$d011 $%02x  $d016 $%02x  $d018 $%02x  $d020 $%02x  $d021 $%02x  bank %u  screen $%04x\n",
           static_cast<unsigned long long>(info.frame), info.state,
           static_cast<unsigned long long>(info.late), info.keys,
           cpu.pc(), cpu.a(), cpu.x(), cpu.y(), cpu.sp(), flags, machine.mmu().port_read(),
           vic.peek(0x11), vic.peek(0x16), memptr, vic.peek(0x20), vic.peek(0x21),
           bank, screen);
  if (info.keys_queued > 0) {
    std::string pasted = "keys : " + std::to_string(info.keys_queued) + " queued";
    if (info.keys_dropped > 0) pasted += ", " + std::to_string(info.keys_dropped) + " dropped";
    return std::string(buf) + pasted;
  }
  return std::string(buf) + message;
}

namespace {

TermKey c64_key(KeyPos pos, bool shift = false)
{
  TermKey key;
  key.kind = TermKey::C64;
  key.pos = pos;
  if (shift) key.pos.shift = true;
  return key;
}

TermKey control_key(TermKey::Kind kind)
{
  TermKey key;
  key.kind = kind;
  return key;
}

/* F1-F8: odd keys plain, even keys shifted */
void function_key(unsigned n, std::vector<TermKey> & out)
{
  static const KeyPos kKeys[4] = { kKeyF1, kKeyF3, kKeyF5, kKeyF7 };
  if (n < 1 || n > 8) return;
  out.push_back(c64_key(kKeys[(n - 1) / 2], (n % 2) == 0));
}

/* Final letter shared by CSI and SS3: arrows, Home, F1-F4 */
void letter_key(uint8_t byte, std::vector<TermKey> & out)
{
  switch (byte) {
    case 'A': out.push_back(c64_key(kKeyCrsrDown, true)); break;   /* up */
    case 'B': out.push_back(c64_key(kKeyCrsrDown)); break;
    case 'C': out.push_back(c64_key(kKeyCrsrRight)); break;
    case 'D': out.push_back(c64_key(kKeyCrsrRight, true)); break;  /* left */
    case 'H': out.push_back(c64_key(kKeyHome)); break;
    case 'P': case 'Q': case 'R': case 'S':
      function_key(static_cast<unsigned>(byte - 'P') + 1u, out);
      break;
    default: break;
  }
}

/* Windows conio scan codes after prefix 0 or 224 */
void conio_key(uint8_t code, std::vector<TermKey> & out)
{
  switch (code) {
    case 72: out.push_back(c64_key(kKeyCrsrDown, true)); break;    /* up */
    case 80: out.push_back(c64_key(kKeyCrsrDown)); break;
    case 77: out.push_back(c64_key(kKeyCrsrRight)); break;
    case 75: out.push_back(c64_key(kKeyCrsrRight, true)); break;   /* left */
    case 71: out.push_back(c64_key(kKeyHome)); break;
    case 82: out.push_back(c64_key(kKeyDelete, true)); break;      /* Insert */
    case 83: out.push_back(c64_key(kKeyDelete)); break;
    default:
      if (code >= 59 && code <= 66) function_key(code - 58u, out);
      break;
  }
}

} /* namespace */

void KeyDecoder::idle(uint8_t byte, std::vector<TermKey> & out)
{
  switch (byte) {
    case 9:   out.push_back(control_key(TermKey::Toggle)); return;
    case 3:   out.push_back(control_key(TermKey::Quit)); return;
    case 27:  state_ = Esc; return;
    case 8: case 127: out.push_back(c64_key(kKeyDelete)); return;
    case '\r': case '\n': out.push_back(c64_key(kKeyReturn)); return;
    default: break;
  }
  if (conio_ && (byte == 0 || byte == 224)) { state_ = Conio; return; }
  if (byte < 0x20 || byte > 0x7e) return;
  KeyPos pos;
  if (!key_for_char(static_cast<char>(byte), pos)) return;
  /* Terminal uppercase (Shift, CapsLock) is shifted letter, lowercase plain */
  out.push_back(c64_key(pos, byte >= 'A' && byte <= 'Z'));
}

void KeyDecoder::csi_final(uint8_t byte, std::vector<TermKey> & out)
{
  if (byte != '~') { letter_key(byte, out); return; }
  switch (param_) {
    case 1: case 7: out.push_back(c64_key(kKeyHome)); break;
    case 2: out.push_back(c64_key(kKeyDelete, true)); break;      /* Insert */
    case 3: out.push_back(c64_key(kKeyDelete)); break;
    case 11: case 12: case 13: case 14: case 15:
      function_key(param_ - 10u, out);
      break;
    case 17: case 18: case 19:
      function_key(param_ - 11u, out);
      break;
    default: break;
  }
}

void KeyDecoder::feed(uint8_t byte, std::vector<TermKey> & out)
{
  switch (state_) {
    case Idle:
      idle(byte, out);
      return;
    case Esc:
      if (byte == '[') { state_ = Csi; param_ = 0; param_done_ = false; return; }
      if (byte == 'O') { state_ = Ss3; return; }
      /* Lone Esc, byte starts over */
      out.push_back(c64_key(kKeyRunStop));
      state_ = Idle;
      idle(byte, out);
      return;
    case Csi:
      if (byte == '[' && param_ == 0 && !param_done_) { state_ = CsiBracket; return; }
      if (byte >= '0' && byte <= '9') {
        if (!param_done_ && param_ < 1000u) param_ = param_ * 10u + (byte - '0');
        return;
      }
      if (byte >= 0x20 && byte <= 0x3f) { param_done_ = true; return; }  /* ; ? and others */
      state_ = Idle;
      if (byte >= 0x40 && byte <= 0x7e) csi_final(byte, out);
      else idle(byte, out);  /* broken sequence, byte starts over */
      return;
    case CsiBracket:
      /* Linux console F1-F5: ESC [ [ A-E */
      state_ = Idle;
      if (byte >= 'A' && byte <= 'E') function_key(static_cast<unsigned>(byte - 'A') + 1u, out);
      return;
    case Ss3:
      state_ = Idle;
      letter_key(byte, out);
      return;
    case Conio:
      state_ = Idle;
      conio_key(byte, out);
      return;
  }
}

void KeyDecoder::flush(std::vector<TermKey> & out)
{
  if (state_ == Esc) out.push_back(c64_key(kKeyRunStop));
  reset();
}

namespace {

/* Signal handler reads and clears, no destructor can run there */
volatile sig_atomic_t g_live_active = 0;

const char kEnterSeq[] = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
const char kLeaveSeq[] = "\x1b[0m\x1b[?25h\x1b[?1049l";

#if defined(_WIN32)
DWORD g_saved_mode = 0;
bool g_mode_saved = false;
#endif

/* Raw write, stop at error, EINTR or signal restore: rest of frame never reaches main screen */
bool write_all(const char * data, size_t size, bool check_active)
{
  while (size > 0) {
    if (check_active && !g_live_active) return false;
#if defined(_WIN32)
    const int n = _write(1, data, static_cast<unsigned>(size));
#else
    const ssize_t n = write(STDOUT_FILENO, data, size);
#endif
    if (n <= 0) return false;
    data += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}

} /* namespace */

bool LiveView::terminal_ok(void)
{
#if defined(_WIN32)
  return _isatty(_fileno(stdin)) != 0 && _isatty(_fileno(stdout)) != 0;
#else
  return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
#endif
}

bool LiveView::open(void)
{
  if (g_live_active) return true;
  /* Earlier printf output belongs on main screen */
  fflush(stdout);
#if defined(_WIN32)
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  DWORD mode = 0;
  if (out != INVALID_HANDLE_VALUE && GetConsoleMode(out, &mode)) {
    g_saved_mode = mode;
    g_mode_saved = true;
    SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
  }
#endif
  shown_.clear();
  gate_.force();
  g_live_active = 1;
  if (!write_all(kEnterSeq, sizeof(kEnterSeq) - 1, true)) { close(); return false; }
  return true;
}

void LiveView::close(void)
{
  if (g_live_active) {
    g_live_active = 0;
    write_all(kLeaveSeq, sizeof(kLeaveSeq) - 1, false);
  }
#if defined(_WIN32)
  if (g_mode_saved) {
    SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), g_saved_mode);
    g_mode_saved = false;
  }
#endif
  shown_.clear();
}

bool LiveView::active(void) const
{
  return g_live_active != 0;
}

bool LiveView::draw(Machine & machine, const ViewInfo & info)
{
  if (!g_live_active) return false;
  /* Gate first: seek and unpaced runs skip grab on most frames */
  const uint64_t now_us = static_cast<uint64_t>(
    std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
  if (!gate_.due(now_us)) return false;

  std::vector<std::string> next = split_lines(screen_grab(machine, true));
  for (std::string & line : split_lines(view_footer(machine, info, message_)))
    next.push_back(std::move(line));
  /* Empty message line still counts as row, keeps footer height fixed */
  if (message_.empty()) next.push_back(std::string());

  const std::string bytes = frame_diff(shown_, next);
  if (bytes.empty()) return false;
  const bool ok = write_all(bytes.data(), bytes.size(), true);
  /* Partial write: force full redraw next time */
  if (ok) shown_ = std::move(next); else shown_.clear();
  return ok;
}

void live_view_signal_restore(void)
{
  if (!g_live_active) return;
  g_live_active = 0;
  write_all(kLeaveSeq, sizeof(kLeaveSeq) - 1, false);
}

} /* namespace usbsid */

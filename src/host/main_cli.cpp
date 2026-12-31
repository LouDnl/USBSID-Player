/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * main_cli.cpp
 * The desktop front end.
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

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <thread>
#include <vector>
#include <sys/stat.h>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#include "machine.h"
#include "pacing.h"
#include "util/logging.h"
#include "player.h"
#include "d64.h"
#include "prgfile.h"
#include "sid_trace.h"
#include "sid_usbsid.h"
#if US_HAVE_NETDEVICE
#include "sid_netdevice.h"
#endif
#if US_HAVE_RTMIDI
#include "sid_asid.h"
#endif
#include "sidfile.h"
#include "vdrive.h"
#include "drive1541.h"
#include "console.h"
#include "onboard_cli.h"
#include "audio_out.h"
#include "sid_residfp.h"
#include "wav_write.h"
#include "songlengths.h"
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
#include "sidemu_update.h"
#endif
#if defined(US_SCOPE) && US_SCOPE
#include <memory>
#include "scope_view.h"
#include "session_tee.h"
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#include <memory>
#include "c64_view.h"
#include "screen_text.h"
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY && US_HAVE_RTMIDI
#include <memory>
#include "cart/MC68B50.h"
#include "midi_in.h"
#endif
#include "cli_help.h"
#include "vic_option.h"
#include "reu_option.h"
#include "turbo_option.h"

#include <cstdarg>

namespace {
/* Lines the player printed since its banner: --scope without --display covers as many rows */
unsigned g_player_lines = 0;

/* Visible columns kept for printed text while the scope overlay draws beside it, 0 is off */
unsigned g_text_cut_cols = 0;

/* Column state of the line being printed, kept across printf calls: lines are often built
 * from several pieces. Lines past cols visible columns end in "...", whole UTF-8 characters.
 * Lines holding an escape or carriage return (status line, messages) are left alone */
struct LineCut {
  unsigned col = 0;          /* visible characters written on this line */
  bool plain = true;         /* no escape or CR seen on this line */
  bool dropping = false;     /* "..." written, rest of line dropped */
  std::string held;          /* last 3 columns, written once the line ends or is cut */
  unsigned held_chars = 0;
  unsigned back_col = 0;     /* visible characters written since a carriage return */
};
LineCut g_line_cut;

std::string cut_stream(const std::string & text, unsigned cols)
{
  LineCut & st = g_line_cut;
  std::string out;
  size_t i = 0;
  while (i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '\n') {
      out += st.held;
      out += '\n';
      st = LineCut();
      i++;
      continue;
    }
    if (c == 0x1b || c == '\r') {
      st.plain = false;
      out += st.held;
      st.held.clear();
      st.held_chars = 0;
    }
    if (c == '\r') st.back_col = 0;
    /* Clear to end of line would wipe a scope row until its following redraw: stop at cols */
    if (text.compare(i, 3, "\033[K") == 0) {
      if (st.back_col < cols) out += "\033[" + std::to_string(cols - st.back_col) + "X";
      i += 3;
      continue;
    }
    /* One whole character */
    size_t len = 1;
    if (c >= 0xf0) len = 4; else if (c >= 0xe0) len = 3; else if (c >= 0xc0) len = 2;
    len = std::min(len, text.size() - i);
    const std::string ch = text.substr(i, len);
    i += len;
    if (!st.plain) {
      out += ch;
      if (c >= 0x20) st.back_col++;
      continue;
    }
    if (st.dropping) continue;
    if (st.col < cols - 3) { out += ch; st.col++; continue; }
    /* Last 3 columns wait: more text turns them into dots */
    if (st.col < cols) { st.held += ch; st.held_chars++; st.col++; continue; }
    out += "...";
    st.held.clear();
    st.held_chars = 0;
    st.dropping = true;
  }
  return out;
}

#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
int counted_printf(const char * fmt, ...)
{
  va_list ap, copy;
  va_start(ap, fmt);
  va_copy(copy, ap);
  char small[512];
  const int n = vsnprintf(small, sizeof(small), fmt, copy);
  va_end(copy);
  if (n > 0) {
    std::string text(small);
    if (static_cast<size_t>(n) >= sizeof(small)) {
      text.resize(static_cast<size_t>(n) + 1);
      va_list again;
      va_copy(again, ap);
      vsnprintf(&text[0], text.size(), fmt, again);
      va_end(again);
      text.resize(static_cast<size_t>(n));
    }
    for (const char c : text) if (c == '\n') g_player_lines++;
    if (g_text_cut_cols > 0) text = cut_stream(text, g_text_cut_cols);
    fwrite(text.data(), 1, text.size(), stdout);
  }
  va_end(ap);
  return n;
}
} /* namespace */
#define printf counted_printf

/* Set by CMakeLists.txt from .version */
#ifndef US_PLAYER_VERSION
#define US_PLAYER_VERSION "unknown"
#endif
#define US_PLAYER_BANNER "USBSID-Player v" US_PLAYER_VERSION "\n"

using namespace usbsid;

namespace {

volatile sig_atomic_t g_stop = 0;
void on_signal(int)
{
  /* Restore the terminal first, destructors do not run in a handler */
  console_restore();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  live_view_signal_restore();
#endif
#if defined(US_SCOPE) && US_SCOPE
  scope_overlay_signal_restore();
#endif
  g_stop = 1;
}

/**
 * @brief Read a --mute/--solo list into a bit per voice per chip, return true if all parsed
 *
 * 1:3,2 is voice three of the first chip and all of the second.
 * A chip on its own means its three voices.
 * Chips and voices count from one, chips up to kMaxSids (15).
 *
 * @param spec  the argument as given
 * @param mask  out, kMaxSids bytes, bits 0 to 2 per chip
 */
bool parse_voice_spec(const char * spec, uint8_t mask[kMaxSids])
{
  for (uint8_t i = 0; i < kMaxSids; i++) mask[i] = 0;
  if (spec == nullptr || *spec == '\0') return false;
  const char * p = spec;
  while (*p != '\0') {
    if (*p < '0' || *p > '9') return false;
    long chip = 0;
    while (*p >= '0' && *p <= '9') {
      chip = chip * 10 + (*p++ - '0');
      if (chip > kMaxSids) return false;
    }
    if (chip < 1) return false;
    int voices = 0x7;
    if (*p == ':') {
      p++;
      if (*p < '1' || *p > '3') return false;
      voices = 1 << (*p++ - '1');
    }
    mask[chip - 1] = static_cast<uint8_t>(mask[chip - 1] | voices);
    if (*p == ',') { p++; continue; }
    if (*p != '\0') return false;
  }
  return true;
}

/** @brief Print what was silenced */
void print_voice_mask(const char * label, const uint8_t mask[kMaxSids])
{
  printf("  %-9s: ", label);
  bool first = true;
  for (int c = 0; c < kMaxSids; c++) {
    for (int v = 0; v < 3; v++) {
      if ((mask[c] & (1 << v)) == 0) continue;
      printf("%schip %d voice %d", first ? "" : ", ", c + 1, v + 1);
      first = false;
    }
  }
  printf("%s\n", first ? "nothing" : "");
}

/** @brief Print one line on --mirror: on, or off with reason */
void print_mirror(MirrorState state, const SidConfig & config, uint8_t tune_sids)
{
  const char * why = nullptr;
  switch (state) {
    case MirrorState::NotAsked:
      return;
    case MirrorState::Ok:
      printf("  mirror   : on, %s\n", config.force_socket_two
             ? "socket two (-f) also plays on socket one"
             : "socket one also plays on socket two");
      return;
    case MirrorState::TooManySids:
      printf("  mirror   : off, tune uses %u SID%s, each socket needs as many "
             "(board has %u + %u)\n", tune_sids, tune_sids == 1 ? "" : "s",
             config.sids_socket_one, config.sids_socket_two);
      return;
    case MirrorState::NoBoard:       why = "needs board playback with --output=usbsid, without -n"; break;
    case MirrorState::ManyBoards:    why = "works with one board only"; break;
    case MirrorState::ForcedAddress: why = "not usable with -fa"; break;
    case MirrorState::SelectSids:    why = "not usable with --select-sids"; break;
    case MirrorState::NoSocketTwo:   why = "socket two holds no SID"; break;
    case MirrorState::SocketPreset:  why = "not usable with quad mixed and flipped socket preset"; break;
    case MirrorState::FmOpl:         why = "board FM/OPL occupies SID needed for mirroring"; break;
  }
  printf("  mirror   : off, %s\n", why);
}

/**
 * @brief Read a --select-sids list into a slot indexed array of tune SID numbers, return true if all parsed
 *
 * Entries are SID or SID:SLOT, counting from 1.
 * 3,4,5 fills slots one, two, three. 3:1,5:4 puts SID 3 in slot one and SID 5 in slot four.
 * A bare entry takes the lowest slot not claimed by an explicit one.
 * fm or fm:SLOT (at most once) is the tune's FM/OPL, stored as kSelectFmOpl.
 *
 * @param spec   the argument as given
 * @param out    out, kMaxSids entries, slot indexed, 0 for unused
 * @param count  out, one past the highest slot any entry claimed
 */
bool parse_sid_select(const char * spec, uint8_t out[kMaxSids], uint8_t & count)
{
  for (uint8_t i = 0; i < kMaxSids; i++) out[i] = 0;
  count = 0;
  if (spec == nullptr || *spec == '\0') return false;

  uint8_t sid_tok[kMaxSids];
  int16_t slot_tok[kMaxSids]; /* -1 = no explicit slot, else 0 based */
  uint8_t n_tok = 0;

  bool have_fm = false;
  const char * p = spec;
  while (*p != '\0') {
    long sid = 0;
    if ((p[0] == 'f' || p[0] == 'F') && (p[1] == 'm' || p[1] == 'M')) {
      if (have_fm) return false;
      have_fm = true;
      sid = kSelectFmOpl;
      p += 2;
    } else {
      if (*p < '0' || *p > '9') return false;
      while (*p >= '0' && *p <= '9') {
        sid = sid * 10 + (*p++ - '0');
        if (sid > kMaxSids) return false;
      }
    }
    if (sid < 1 || n_tok >= kMaxSids) return false;

    long slot = -1;
    if (*p == ':') {
      p++;
      slot = 0;
      if (*p < '0' || *p > '9') return false;
      while (*p >= '0' && *p <= '9') {
        slot = slot * 10 + (*p++ - '0');
        if (slot > kMaxSids) return false;
      }
      if (slot < 1) return false;
      slot--; /* 0 based */
    }

    sid_tok[n_tok] = static_cast<uint8_t>(sid);
    slot_tok[n_tok] = static_cast<int16_t>(slot);
    n_tok++;

    if (*p == ',') { p++; continue; }
    if (*p != '\0') return false;
  }
  if (n_tok == 0) return false;

  /* Explicit slots first, bare entries fill the rest */
  for (uint8_t i = 0; i < n_tok; i++) {
    if (slot_tok[i] < 0) continue;
    out[slot_tok[i]] = sid_tok[i];
    if (static_cast<uint8_t>(slot_tok[i] + 1) > count) {
      count = static_cast<uint8_t>(slot_tok[i] + 1);
    }
  }
  uint8_t cursor = 0;
  for (uint8_t i = 0; i < n_tok; i++) {
    if (slot_tok[i] >= 0) continue;
    while (cursor < kMaxSids && out[cursor] != 0) cursor++;
    if (cursor >= kMaxSids) return false;
    out[cursor] = sid_tok[i];
    if (static_cast<uint8_t>(cursor + 1) > count) count = static_cast<uint8_t>(cursor + 1);
    cursor++;
  }
  return true;
}

/**
 * @brief Read a --boards list into serial numbers, return true if all parsed
 *
 * Comma separated, a board is named by its serial number (see --list-boards).
 * Passed to USBSID_Manager::OpenAll(), a board that is not attached is skipped.
 *
 * @param spec  the argument as given
 * @param out   out, one entry per serial
 */
bool parse_board_order(const char * spec, std::vector<std::string> & out)
{
  out.clear();
  if (spec == nullptr || *spec == '\0') return false;
  const char * p = spec;
  while (*p != '\0') {
    const char * start = p;
    while (*p != '\0' && *p != ',') p++;
    if (p == start) return false;
#ifdef USBSID_HARDSID
    /* Socket list of a 4U holds commas too: hardsid:4u:2,3 */
    if (p - start == 1 && *start >= '1' && *start <= '4' && !out.empty() &&
        out.back().compare(0, 11, "hardsid:4u:") == 0) {
      out.back() += ',';
      out.back() += *start;
    } else
#endif
    out.emplace_back(start, static_cast<size_t>(p - start));
    if (*p == ',') p++;
  }
  return !out.empty();
}

void usage(const char * argv0)
{
  cli_usage(argv0);
}

bool read_file(const char * path, std::vector<data_t> & out)
{
  /* fopen opens a directory on Linux, reject it before ftell gives a bogus size */
  struct stat st;
  if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;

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

/* 1541 DOS ROM: the given file or folder, else the usual VICE data folders */
static bool load_drive_rom(const char * option, std::vector<data_t> & rom, std::string & found)
{
  static const char * const kName = "dos1541-325302-01+901229-05.bin";
  std::vector<std::string> tries;
  if (option != nullptr) {
    tries.push_back(option);
    tries.push_back(std::string(option) + "/" + kName);
    tries.push_back(std::string(option) + "/DRIVES/" + kName);
  } else {
    static const char * const kDirs[] = {
      "/usr/share/vice", "/usr/local/share/vice", "/usr/lib/vice", "/usr/local/lib/vice",
      "/opt/homebrew/share/vice", "/Applications/VICE.app/Contents/Resources/share/vice",
    };
    for (const char * dir : kDirs) tries.push_back(std::string(dir) + "/DRIVES/" + kName);
    const char * home = getenv("HOME");
    if (home != nullptr) tries.push_back(std::string(home) + "/.local/share/vice/DRIVES/" + kName);
  }
  for (const std::string & path : tries) {
    rom.clear();
    if (read_file(path.c_str(), rom) && rom.size() == Drive1541::kRomSize) { found = path; return true; }
  }
  return false;
}

/** @brief Read all of stdin as binary, true when something was read */
bool read_stdin(std::vector<data_t> & out)
{
#if defined(_WIN32)
  _setmode(_fileno(stdin), _O_BINARY);
#endif
  out.clear();
  data_t buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), stdin)) > 0) out.insert(out.end(), buf, buf + n);
  return !out.empty() && !ferror(stdin);
}

/**
 * @brief Frames as mm:ss.t for the status line
 *
 * Returns a static buffer, one caller per frame
 */
const char * play_time(uint64_t frames, double rate)
{
  static char buf[24];
  const double secs = (rate > 0.0) ? (static_cast<double>(frames) / rate) : 0.0;
  const unsigned total = static_cast<unsigned>(secs);
  const unsigned tenths = static_cast<unsigned>((secs - total) * 10.0);
  snprintf(buf, sizeof(buf), "%u:%02u.%u", total / 60, total % 60, tenths);
  return buf;
}

/* Print a label/value line wrapped at width columns, continuation lines start under the value.
 * indent is the label width including its colon and space */
void print_wrapped(const std::string & line, size_t indent, size_t width)
{
  std::string cur = line.substr(0, std::min(indent, line.size()));
  size_t pos = cur.size();
  bool empty_line = true;
  while (pos < line.size()) {
    while (pos < line.size() && line[pos] == ' ') pos++;
    size_t end = line.find(' ', pos);
    if (end == std::string::npos) end = line.size();
    if (end == pos) break;
    const std::string word = line.substr(pos, end - pos);
    if (!empty_line && cur.size() + 1 + word.size() > width) {
      printf("%s\n", cur.c_str());
      cur.assign(indent, ' ');
      empty_line = true;
    }
    if (!empty_line) cur += ' ';
    cur += word;
    empty_line = false;
    pos = end;
  }
  printf("%s\n", cur.c_str());
}

void print_tune(const SidFile & t, bool stereo)
{
  char text[kUtf8FieldSize];
  printf("  title    : %s\n", win1252_to_utf8(t.name, text, sizeof(text)));
  printf("  author   : %s\n", win1252_to_utf8(t.author, text, sizeof(text)));
  printf("  released : %s\n", win1252_to_utf8(t.released, text, sizeof(text)));
  printf("  format   : %s v%u, %u song%s, default %u\n",
         t.is_rsid ? "RSID" : "PSID", t.version, t.songs,
         t.songs == 1 ? "" : "s", t.start_song);
  printf("  memory   : load $%04x-$%04x, init $%04x, play $%04x\n",
         t.load_addr, t.load_last_addr, t.init_addr, t.play_addr);
  printf("  video    : %s\n",
         t.video_known ? vic_timing(t.video_model).name : "unspecified");
  /* Long lines wrap under the value, a scope overlay sits right of column 82 */
  char piece[96];
  std::string sids_line;
  snprintf(piece, sizeof(piece), "  sids     : %u", t.sid_count);
  sids_line = piece;
  for (uint8_t i = 0; i < t.sid_count; i++) {
    snprintf(piece, sizeof(piece), " $%04x", t.sid_addr[i]);
    sids_line += piece;
  }
  /* Output is not decided yet, warn for both
   * Boards (usbsid/webusb) have 4 sockets, audio/nsd go up to kMaxSids (15) */
  if (t.sid_count > 4) {
    snprintf(piece, sizeof(piece), " (a real board plays the first 4; --output=audio or "
             "--output=nsd plays all %u)", t.sid_count);
    sids_line += piece;
  }
  print_wrapped(sids_line, 13, 80);

  if (t.version == 5) {
    if (t.sid_count > 1) {
      const char * layout = "standard";
      switch (t.pan_layout) {
        case SidPanLayout::LCR:           layout = "L/C/R";           break;
        case SidPanLayout::CenterFirst:   layout = "center first";    break;
        case SidPanLayout::FullyCentered: layout = "fully centered";  break;
        default: break;
      }
      const char * mode = "direct";
      switch (t.pan_mode) {
        case SidPanMode::Reverse: mode = "reverse"; break;
        case SidPanMode::Group:   mode = "group";   break;
        case SidPanMode::Spread:  mode = "spread";  break;
        default: break;
      }
      /* Only honoured with --stereo on audio/wav, a board ignores it */
      std::string pan_line = std::string("  panning  : ") + layout + "/" + mode + ", " +
        (stereo ? "honoured on --output=audio/wav (--stereo)"
                : "hint only, this player mixes to one channel") + ":";
      /* t.sid_pan[] is kMaxSids sized, same as t.sid_count */
      for (uint8_t i = 0; i < t.sid_count; i++) {
        pan_line += ' ';
        pan_line += t.sid_pan[i] == SidPan::Left ? 'L' : t.sid_pan[i] == SidPan::Right ? 'R' : 'C';
      }
      print_wrapped(pan_line, 13, 80);
    }
    if (t.has_fm_opl) printf("  FM/OPL   : yes, SFX Sound Expander / FM YAM compatible\n");
    if (t.has_embedded_song_lengths) {
      printf("  lengths  : embedded in the file (%u song%s)\n",
             t.song_length_table_count, t.song_length_table_count == 1 ? "" : "s");
    }
  }

  /* Chip model the tune was written for, decides the filter sound */
  const char * model = "unspecified";
  switch (t.sid_model) {
    case SidModel::Mos6581: model = "6581"; break;
    case SidModel::Mos8580: model = "8580"; break;
    case SidModel::Any:     model = "6581 or 8580"; break;
    default: break;
  }
  printf("  model    : %s\n", model);

  /* Raster or CIA per song, a CIA song called once a frame plays at the wrong speed */
  printf("  speed    : ");
  if (t.songs == 1) {
    printf("%s\n", t.song_uses_cia(1) ? "CIA timer" : "raster");
  } else {
    unsigned cia = 0;
    for (uint16_t n = 1; n <= t.songs && n <= 32; n++) {
      if (t.song_uses_cia(n)) cia++;
    }
    if (cia == 0)              printf("raster, every song\n");
    else if (cia == t.songs)   printf("CIA timer, every song\n");
    else {
      printf("mixed, CIA for song");
      for (uint16_t n = 1; n <= t.songs && n <= 32; n++) {
        if (t.song_uses_cia(n)) printf(" %u", n);
      }
      printf("\n");
    }
  }

  /* Where the file says the driver may go */
  if (t.start_page == 0) {
    printf("  freepages: none declared, the player picks\n");
  } else if (t.start_page == 0xff) {
    printf("  freepages: none at all, the file declares it\n");
  } else {
    printf("  freepages: $%02x00-$%02x%s, %u page%s\n", t.start_page,
           static_cast<uint8_t>(t.start_page + t.max_pages - 1), "ff",
           t.max_pages, t.max_pages == 1 ? "" : "s");
  }

  printf("  data     : %zu bytes at offset $%04x\n", t.data_size, t.data_offset);
  if (t.is_basic) printf("  basic    : yes, an RSID holding a BASIC program\n");
  if (t.is_mus_player) {
    printf("  format   : Compute!'s Sidplayer MUS data - this player has no MUS\n"
           "             decoder, it cannot be played\n");
  }
}

/**
 * @brief Where the sound comes out
 *
 * USBSID is tried first, falls back to Audio with no board.
 * NetDevice falls back to Audio when the server cannot be reached.
 */
enum class OutputMode { USBSID, Audio, Wav, NetDevice, ASID };

} /* namespace */

/* Default song length when the database has no entry: 5 minutes, 0 (--no-songlengths) plays until stopped */
constexpr uint32_t kDefaultSongMs = 5u * 60u * 1000u;

/* Songlengths.md5 database first, then the v5 embedded table (bit 10 of flags)
 * Neither known: kDefaultSongMs */
static uint32_t song_length_ms(const usbsid::SongLengths & lengths, const SidFile & tune,
                               uint16_t song, bool use_songlengths)
{
  if (!use_songlengths) return 0;
  uint32_t ms = lengths.valid ? lengths.for_song(song) : 0;
  if (ms == 0 && tune.has_embedded_song_lengths) ms = tune.embedded_song_length_ms(song);
  return (ms > 0) ? ms : kDefaultSongMs;
}

/**
 * @brief Look the tune up in the Songlengths database and print what was found
 *
 * Key is the MD5 of the whole file, a v5 tune can embed its own table.
 *
 * @param bytes             the whole file
 * @param is_sid            false for a program, prints nothing
 * @param tune              parsed SID file
 * @param song              song to report the length of, counting from 1
 * @param use_songlengths   false for --no-songlengths, prints nothing
 * @param songlengths_path  --songlengths or nullptr
 * @return the database entry, not valid when none was found
 */
static SongLengths load_songlengths(const std::vector<data_t> & bytes, bool is_sid, const SidFile & tune,
                                    uint16_t song, bool use_songlengths, const char * songlengths_path)
{
  SongLengths lengths;
  char db_path[1024] = { 0 };
  /* A v5 tune can embed its length table (see print_tune())
   * song_length_ms() prefers it, same as the external database
   * Warn only when nothing knows the length */
  const uint32_t embedded_ms = (is_sid && tune.has_embedded_song_lengths)
    ? tune.embedded_song_length_ms(song) : 0;
  if (is_sid && use_songlengths &&
      songlengths_find_file(songlengths_path, db_path, sizeof(db_path))) {
    std::vector<char> db;
    FILE * dbf = fopen(db_path, "rb");
    if (dbf != nullptr) {
      fseek(dbf, 0, SEEK_END);
      const long dbn = ftell(dbf);
      fseek(dbf, 0, SEEK_SET);
      if (dbn > 0) {
        db.resize(static_cast<size_t>(dbn));
        if (fread(db.data(), 1, db.size(), dbf) != db.size()) db.clear();
      }
      fclose(dbf);
    }
    char key[33];
    songlengths_key(bytes.data(), bytes.size(), key);
    if (!db.empty()) lengths = songlengths_lookup(db.data(), db.size(), key);
    if (lengths.valid) {
      const uint32_t ms = lengths.for_song(song);
      printf("  length   : %u:%02u.%03u for this song, %u in the database\n",
             ms / 60000u, (ms / 1000u) % 60u, ms % 1000u, lengths.count);
    } else if (embedded_ms > 0) {
      printf("  length   : %u:%02u for this song, from the file's own v5 song length table\n",
             embedded_ms / 60000u, (embedded_ms / 1000u) % 60u);
    } else {
      printf("  length   : not in %s, using %u:%02u\n", db_path,
             kDefaultSongMs / 60000u, (kDefaultSongMs / 1000u) % 60u);
    }
  } else if (is_sid && use_songlengths) {
    if (embedded_ms > 0) {
      printf("  length   : %u:%02u for this song, from the file's own v5 song length table\n",
             embedded_ms / 60000u, (embedded_ms / 1000u) % 60u);
    } else if (songlengths_path != nullptr) {
      /* A path given on the command line that is not there is a mistake */
      printf("  length   : cannot read %s\n", songlengths_path);
    } else {
      printf("  length   : no Songlengths database found. Point --songlengths at "
             "one, or set $SONGLENGTHS or $HVSCROOT\n");
    }
  }
  return lengths;
}

int main(int argc, char ** argv)
{
  const char * path = nullptr;
  const char * trace_path = nullptr;
  const char * mute_spec = nullptr;
  const char * solo_spec = nullptr;
  const char * mute_solo_spec = nullptr;
  const char * select_sids_spec = nullptr;
  uint16_t song = 0;
  int seconds = 0;
  bool info_only = false;
  bool no_device = false;
  bool no_roms = false;
  bool single = false;
  bool real_reads = false;
  bool mirror_sockets = false;
  bool force_socket_two = false;
  bool force_address = false;
  data_t forced_address = 0;
  int overhead = 1;
  bool overhead_given = false;
  const char * songlengths_path = nullptr;
  bool use_songlengths = true;
  VideoModel forced_model = VideoModel::Count; /* means "not forced" */
  const char * vic_name = nullptr;             /* --vic MODEL, nullptr: standard chip */
  bool vsp_bug = false;                        /* --vsp-bug[=SEED] */
  uint32_t vsp_seed = 1;
  uint32_t reu_kb = 0;                         /* --reu SIZE, 0 for none */
  const char * reu_image_path = nullptr;       /* --reu-image FILE */
  TurboConfig turbo;                           /* --turbo MODE, --turbo-no-badlines */
  UciConfig uci;                               /* --uci, --uci-dir DIR, --uci-write */

  /* Output mode, usbsid is tried first and falls back to audio with no board */
  OutputMode output = OutputMode::USBSID;
  const char * wav_path = nullptr;
  unsigned soft_rate = 44100;
  SoftSidQuality soft_quality = SoftSidQuality::Good;
  /* Opt in, off unless asked for */
  bool soft_stereo = false;
  /* Percent, 0 and up (negative becomes 0), ResidFpSidBackend/OplChip start at 100/50, cli at 100/100 */
  int soft_sid_volume = 100;
  int soft_fm_volume = 100;

#if US_HAVE_NETDEVICE
  /* --output=nsd server, defaults match network_sid_device_v4.html and sid-device */
  const char * net_host = "127.0.0.1";
  int net_port = 6581;
  int net_sids = 0; /* 0 means "use the tune's own SID count" */
  int prg_sids = 0; /* -sc, 0 means not given, programs only */
  std::vector<const char *> extra_disks; /* --disk FILE, more D64 images */
  const char * d64_file = nullptr;       /* --d64-file NAME */
  bool drive_1541 = false;               /* --drive-1541: real 1541 instead of the KERNAL level drive */
  const char * drive_rom = nullptr;      /* --drive-rom FILE */
  int nsd_batch = 45000; /* Set by --nsd-batch, clamped by backend */
  int nsd_packet = 1020; /* Set by --nsd-packet, clamped by backend */
#endif

  const char * boards_spec = nullptr;
#ifdef USBSID_HARDSID
  int hardsid_buffer = 0;      /* ms, 0 for driver default */
#endif
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
  const char * sidemu_dir = nullptr;  /* --sidemu-update DIR, hidden */
  bool sidemu_trace = false;          /* --sidemu-trace, hidden */
  int sidemu_settle = 5;              /* --sidemu-settle MS, hidden */
  std::string sidemu_files;           /* --sidemu-files LIST, hidden: comma separated PRG names */
  bool sidemu_sync = false;           /* --sidemu-sync, hidden: blocking cycled writes, no ring */
#endif
#if defined(US_SCOPE) && US_SCOPE
  bool scope_on = false;                    /* --scope */
#endif
#if defined(US_SCOPE) && US_SCOPE && !(defined(US_C64_DISPLAY) && US_C64_DISPLAY)
  const bool display_live = false;          /* no screen view in this build */
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  const char * display_dump_path = nullptr; /* --display-dump FILE, - for stdout */
  long long display_at = 0;                 /* --display-at N, 0: dump at exit */
  bool display_ansi = false;                /* --display-ansi */
  bool display_ascii = false;               /* --display-ascii */
  const char * type_text = nullptr;         /* --type TEXT */
  const char * expect_text = nullptr;       /* --expect TEXT */
  bool display_live = false;                /* --display */
  long display_fps = 0;                     /* --display-fps N, 0: default */
  bool palette_given = false;               /* --palette NAME */
  bool palette_chip = false;
#if US_HAVE_RTMIDI
  const char * midi_in_spec = nullptr;      /* --midi-in PORT or list */
#endif
#endif
  bool list_boards = false;
  bool onboard_out = false;     /* -o onboard */
  bool onboard_detach = false;
  unsigned board_cmds = 0;      /* --board-stop etc, OnboardOneShot bits */
#if US_HAVE_RTMIDI
  bool list_midi = false;
  int asid_midi_port = 0;
#endif

  for (int i = 1; i < argc; i++) {
    const char * a = argv[i];
    if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
      /* An item name after it picks one help section */
      const char * item = (i + 1 < argc && argv[i + 1][0] != '-') ? argv[i + 1] : nullptr;
      return cli_help(argv[0], item);
    }
    else if (!strcmp(a, "-i") || !strcmp(a, "--info")) info_only = true;
    else if (!strcmp(a, "-n") || !strcmp(a, "--no-device")) no_device = true;
    else if (!strcmp(a, "--no-roms")) no_roms = true;
    else if (!strcmp(a, "-P") || !strcmp(a, "--pal")) forced_model = VideoModel::Pal6569;
    else if (!strcmp(a, "-N") || !strcmp(a, "--ntsc")) forced_model = VideoModel::Ntsc6567R8;
    else if (!strcmp(a, "--vic") && i + 1 < argc) vic_name = argv[++i];
    else if (!strcmp(a, "--vsp-bug")) vsp_bug = true;
    else if (!strncmp(a, "--vsp-bug=", 10)) {
      vsp_bug = true;
      if (!vsp_seed_parse(a + 10, vsp_seed)) {
        printf("--vsp-bug SEED is a number from 0 to 4294967295, not %s\n", a + 10);
        return 2;
      }
    }
    else if (!strcmp(a, "--reu") && i + 1 < argc) {
      if (!reu_size_parse(argv[++i], reu_kb)) {
        printf("--reu SIZE is 128, 256, 512, 1m, 2m, 4m, 8m or 16m, not %s\n", argv[i]);
        return 2;
      }
    }
    else if (!strcmp(a, "--reu-image") && i + 1 < argc) reu_image_path = argv[++i];
    else if (!strcmp(a, "--turbo") && i + 1 < argc) {
      if (!turbo_parse(argv[++i], turbo)) {
        printf("--turbo MODE is regs, bit, regs:MHZ, bit:MHZ or a speed: 1, 2, 3, 4, 6, 8, 10, 12, 14, 16, "
               "20, 24, 32, 40, 48 or 64, not %s\n", argv[i]);
        return 2;
      }
    }
    else if (!strcmp(a, "--turbo-no-badlines")) turbo.badlines = false;
    else if (!strcmp(a, "--uci")) uci.on = true;
    else if (!strcmp(a, "--uci-dir") && i + 1 < argc) {
      uci.dir = argv[++i];
      if (uci.dir.empty()) { printf("--uci-dir DIR is a folder, not an empty name\n"); return 2; }
    }
    else if (!strcmp(a, "--uci-write")) uci.write = true;
    else if (!strcmp(a, "-1") || !strcmp(a, "--single")) single = true;
    else if ((!strcmp(a, "-s") || !strcmp(a, "--song")) && i + 1 < argc)
      song = static_cast<uint16_t>(atoi(argv[++i]));
    else if ((!strcmp(a, "-t") || !strcmp(a, "--seconds")) && i + 1 < argc)
      seconds = atoi(argv[++i]);
    else if ((!strcmp(a, "-T") || !strcmp(a, "--trace")) && i + 1 < argc)
      trace_path = argv[++i];
    else if ((!strcmp(a, "-m") || !strcmp(a, "--mute")) && i + 1 < argc) mute_spec = argv[++i];
    else if ((!strcmp(a, "-S") || !strcmp(a, "--solo")) && i + 1 < argc) solo_spec = argv[++i];
    else if ((!strcmp(a, "-ms") || !strcmp(a, "--mute-solo")) && i + 1 < argc) mute_solo_spec = argv[++i];
    else if ((!strcmp(a, "-ss") || !strcmp(a, "--select-sids")) && i + 1 < argc)
      select_sids_spec = argv[++i];
    else if ((!strcmp(a, "-sc") || !strcmp(a, "--sid-count")) && i + 1 < argc) {
      prg_sids = atoi(argv[++i]);
      if (prg_sids < 1 || prg_sids > kMaxSids) {
        printf("-sc needs a SID count from 1 to %d\n", kMaxSids);
        return 1;
      }
    }
    else if (!strcmp(a, "--disk") && i + 1 < argc) extra_disks.push_back(argv[++i]);
    else if (!strcmp(a, "--d64-file") && i + 1 < argc) d64_file = argv[++i];
    else if (!strcmp(a, "--drive-1541")) drive_1541 = true;
    else if (!strcmp(a, "--drive-rom") && i + 1 < argc) drive_rom = argv[++i];
    else if (!strcmp(a, "-lb") || !strcmp(a, "--list-boards")) list_boards = true;
    else if (!strcmp(a, "--detach")) onboard_detach = true;
    else if (!strcmp(a, "--board-stop")) board_cmds |= kOnboardStop;
    else if (!strcmp(a, "--board-pause")) board_cmds |= kOnboardPause;
    else if (!strcmp(a, "--board-next")) board_cmds |= kOnboardNext;
    else if (!strcmp(a, "--board-prev")) board_cmds |= kOnboardPrev;
    else if ((!strcmp(a, "-b") || !strcmp(a, "--boards")) && i + 1 < argc)
      boards_spec = argv[++i];
#ifdef USBSID_HARDSID
    else if (!strcmp(a, "--hardsid-buffer") && i + 1 < argc) {
      hardsid_buffer = atoi(argv[++i]);
      if (hardsid_buffer < 20 || hardsid_buffer > 500) {
        printf("--hardsid-buffer needs a time from 20 to 500 ms\n");
        return 1;
      }
    }
#endif
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
    else if (!strcmp(a, "--sidemu-update") && i + 1 < argc) sidemu_dir = argv[++i];
    else if (!strcmp(a, "--sidemu-sync")) sidemu_sync = true;
    else if (!strcmp(a, "--sidemu-files") && i + 1 < argc) sidemu_files = argv[++i];
    else if (!strcmp(a, "--sidemu-trace")) sidemu_trace = true;
    else if (!strcmp(a, "--sidemu-settle") && i + 1 < argc) sidemu_settle = atoi(argv[++i]);
#endif
#if defined(US_SCOPE) && US_SCOPE
    else if (!strcmp(a, "--scope")) scope_on = true;
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    else if (!strcmp(a, "--display-dump") && i + 1 < argc) display_dump_path = argv[++i];
    else if (!strcmp(a, "--display-at") && i + 1 < argc) {
      display_at = atoll(argv[++i]);
      if (display_at < 1) { printf("--display-at needs frame number 1 or above\n"); return 2; }
    }
    else if (!strcmp(a, "--display-ansi")) display_ansi = true;
    else if (!strcmp(a, "--palette") && i + 1 < argc) {
      palette_given = true;
      if (!palette_parse(argv[++i], palette_chip)) {
        printf("--palette NAME is pepto or chip, not %s\n", argv[i]);
        return 2;
      }
    }
    else if (!strcmp(a, "--display-ascii")) display_ascii = true;
    else if (!strcmp(a, "--type") && i + 1 < argc) type_text = argv[++i];
    else if (!strcmp(a, "--expect") && i + 1 < argc) expect_text = argv[++i];
    else if (!strcmp(a, "--display")) display_live = true;
    else if (!strcmp(a, "--display-fps") && i + 1 < argc) {
      display_fps = atol(argv[++i]);
      if (display_fps < 1 || display_fps > 1000) {
        printf("--display-fps needs value from 1 to 1000\n");
        return 2;
      }
    }
#if US_HAVE_RTMIDI
    else if (!strcmp(a, "--midi-in") && i + 1 < argc) midi_in_spec = argv[++i];
#endif
#endif
    else if (!strcmp(a, "-rr")) real_reads = true;
    else if (!strcmp(a, "--mirror")) mirror_sockets = true;
    else if (!strcmp(a, "-f")) force_socket_two = true;
    else if (!strcmp(a, "-fa") && i + 1 < argc) {
      force_address = true;
      forced_address = static_cast<data_t>(strtol(argv[++i], nullptr, 16));
    }
    else if ((!strcmp(a, "-oh") || !strcmp(a, "--overhead")) && i + 1 < argc)
    { overhead = atoi(argv[++i]); overhead_given = true; }
    else if (!strcmp(a, "-o") || !strncmp(a, "--output", 8)) {
      /* Both --output=wav and --output wav, -o takes the space form only */
      const char * v = nullptr;
      if (!strcmp(a, "-o")) { if (i + 1 < argc) v = argv[++i]; }
      else if (a[8] == '=') v = a + 9;
      else if (a[8] == '\0' && i + 1 < argc) v = argv[++i];
      if (v == nullptr) { printf("-o/--output needs usbsid, audio, wav or onboard\n"); return 2; }
      onboard_out = !strcmp(v, "onboard");
      if (onboard_out) output = OutputMode::USBSID; /* not played by a backend, see run_onboard() */
      else if (!strcmp(v, "usbsid")) output = OutputMode::USBSID;
      else if (!strcmp(v, "audio")) output = OutputMode::Audio;
      else if (!strcmp(v, "wav")) output = OutputMode::Wav;
      else if (!strcmp(v, "asid")) {
#if US_HAVE_RTMIDI
        output = OutputMode::ASID;
#else
        /* Build without RtMidi, see US_HAVE_RTMIDI */
        printf("--output=asid: not available in this build\n");
        return 2;
#endif
      }
      else if (!strcmp(v, "nsd")) {
#if US_HAVE_NETDEVICE
        output = OutputMode::NetDevice;
#else
        /* Build without network backend, see US_HAVE_NETDEVICE */
        printf("--output=nsd: not available in this build\n");
        return 2;
#endif
      }
      else {
        printf("unknown output '%s': use usbsid, audio, onboard"
#if US_HAVE_RTMIDI
                ", asid"
#endif
#if US_HAVE_NETDEVICE
                ", nsd"
#endif
                " or wav\n", v);
        return 2;
      }
    }
    else if ((!strcmp(a, "-w") || !strcmp(a, "--wav")) && i + 1 < argc) {
      wav_path = argv[++i];
      output = OutputMode::Wav;   /* naming a file is asking for it */
    }
#if US_HAVE_RTMIDI
    else if ((!strcmp(a, "-lm") || !strcmp(a, "--list-midi")))  list_midi = true;
    else if ((!strcmp(a, "-a") || !strcmp(a, "--asid")) && i + 1 < argc) {
      asid_midi_port = atoi(argv[++i]);
    }
#endif
#if US_HAVE_NETDEVICE
    else if ((!strcmp(a, "-nh") || !strcmp(a, "--net-host")) && i + 1 < argc)
      net_host = argv[++i];
    else if ((!strcmp(a, "-np") || !strcmp(a, "--net-port")) && i + 1 < argc)
      net_port = atoi(argv[++i]);
    else if ((!strcmp(a, "-ns") || !strcmp(a, "--net-sids")) && i + 1 < argc)
      net_sids = atoi(argv[++i]);
    else if ((!strcmp(a, "-nk") || !strcmp(a, "--nsd-packet")) && i + 1 < argc)
      nsd_packet = atoi(argv[++i]);
    else if ((!strcmp(a, "-nb") || !strcmp(a, "--nsd-batch")) && i + 1 < argc)
      nsd_batch = atoi(argv[++i]);
#endif
    else if ((!strcmp(a, "-ra") || !strcmp(a, "--rate")) && i + 1 < argc)
      soft_rate = static_cast<unsigned>(atoi(argv[++i]));
    else if ((!strcmp(a, "-q") || !strcmp(a, "--quality")) && i + 1 < argc) {
      const char * v = argv[++i];
      if (!strcmp(v, "fast")) soft_quality = SoftSidQuality::Fast;
      else if (!strcmp(v, "good")) soft_quality = SoftSidQuality::Good;
      else { printf("unknown quality '%s': use fast or good\n", v); return 2; }
    }
    else if (!strcmp(a, "-st") || !strcmp(a, "--stereo")) soft_stereo = true;
    else if ((!strcmp(a, "-rv") || !strcmp(a, "--resid-volume")) && i + 1 < argc)
      soft_sid_volume = atoi(argv[++i]);
    else if ((!strcmp(a, "-fv") || !strcmp(a, "--fmopl-volume")) && i + 1 < argc)
      soft_fm_volume = atoi(argv[++i]);
    else if ((!strcmp(a, "-sl") || !strcmp(a, "--songlengths")) && i + 1 < argc)
      songlengths_path = argv[++i];
    else if (!strcmp(a, "-nsl") || !strcmp(a, "--no-songlengths")) use_songlengths = false;
    else if (!strcmp(a, "-srw")) us_log.sid_rw = true;
    else if (!strcmp(a, "-sidr")) us_log.sid_r = true;
    else if (!strcmp(a, "-sidw")) us_log.sid_w = true;
    else if (!strcmp(a, "-c1rw")) us_log.cia1_rw = true;
    else if (!strcmp(a, "-c2rw")) us_log.cia2_rw = true;
    else if (!strcmp(a, "-vrw")) us_log.vic_rw = true;
    else if (!strcmp(a, "-vrrw")) us_log.vic_reg_reads = true;
    else if (!strcmp(a, "-lrw")) us_log.read_writes = true;
    else if (!strcmp(a, "-llrw")) us_log.rom_rw = true;
    else if (!strcmp(a, "-pla")) us_log.pla = true;
    else if (!strcmp(a, "-ins")) us_log.instructions = true;
    else if (!strcmp(a, "-tim")) us_log.timers = true;
    else if (!strcmp(a, "-lmem")) us_log.memstate = true;
    else if (a[0] != '-' || !strcmp(a, "-")) path = a;
    else { printf("unknown option %s\n", a); usage(argv[0]); return 2; }
  }

  /* --vic names a chip of the standard -P or -N force, without them it forces its own */
  if (vic_name != nullptr) {
    VideoModel chip = VideoModel::Count;
    if (!vic_chip_parse(vic_name, chip)) {
      printf("--vic MODEL is ");
      for (const VicChipName & known : kVicChipNames) printf("%s%s", &known == kVicChipNames ? "" : ", ", known.name);
      printf(", not %s\n", vic_name);
      return 2;
    }
    if (!vic_chip_fits(chip, forced_model)) {
      printf("--vic %s is %s chip, %s\n", vic_name, vic_is_pal(chip) ? "a PAL" : "an NTSC",
             vic_is_pal(chip) ? "-N asks for NTSC" : "-P asks for PAL");
      return 2;
    }
    forced_model = chip;
  }

  if (list_boards) {
    auto found = USBSID_Manager::Enumerate();
#ifdef USBSID_HARDSID
    using HardSID_NS::HardSID_Class;
    const int hs_4u = HardSID_Class::Count(HardSID_NS::HS_4U);
    const int hs_uplay = HardSID_Class::Count(HardSID_NS::HS_UPLAY);
    const bool other_device = hs_4u > 0 || hs_uplay > 0;
#else
    const bool other_device = false;
#endif
    if (found.empty()) {
      if (!other_device) printf("no USBSID-Pico boards found\n");
    } else {
      for (size_t b = 0; b < found.size(); b++) {
        printf("  board %zu: serial %s\n", b + 1,
               found[b].serial.empty() ? "<unknown>" : found[b].serial.c_str());
      }
      printf("use --boards SERIAL,SERIAL,... to choose which of these "
             "to open, and in what order\n");
    }
#ifdef USBSID_HARDSID
    if (hs_4u > 0) {
      printf("  %d HardSID 4U: open with --boards hardsid:4u, or hardsid:4u:2,3 "
             "for sockets 2 and 3 only\n", hs_4u);
    }
    if (hs_uplay > 0) {
      printf("  %d HardSID UPlay: open with --boards hardsid:uplay, or hardsid:uplay:2 "
             "for socket 2\n", hs_uplay);
    }
#endif
    return 0;
  }

#if US_HAVE_RTMIDI
  if (list_midi) {
    ASIDBackend l_asid;
    l_asid.list_ports();
    return 0;
  }
#endif

  std::vector<std::string> board_order;
  if (boards_spec != nullptr) {
    if (!parse_board_order(boards_spec, board_order)) {
      printf("  cannot read --boards %s, expected a comma separated list of "
             "board serial numbers, for example AB12,CD34 - see "
             "--list-boards\n", boards_spec);
      return 2;
    }
  }
#ifdef USBSID_HARDSID
  for (const std::string & board : board_order) {
    if (!UsbSidBackend::is_hardsid(board)) continue;
    const char * refused = real_reads ? "-rr" : nullptr;
    if (onboard_out || board_cmds != 0) refused = "onboard playback";
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
    if (sidemu_dir != nullptr) refused = "--sidemu-update";
#endif
    if (refused != nullptr) {
      printf("%s does not work on a HardSID\n", refused);
      return 2;
    }
  }
#endif
  if (reu_image_path != nullptr && reu_kb == 0) {
    printf("--reu-image needs --reu SIZE\n");
    return 2;
  }
  if (!turbo.badlines && turbo.mode == TurboMode::Off) {
    printf("--turbo-no-badlines needs --turbo MODE\n");
    return 2;
  }
  if (!uci.on && !uci.dir.empty()) {
    printf("--uci-dir needs --uci\n");
    return 2;
  }
  if (uci.write && (!uci.on || uci.dir.empty())) {
    printf("--uci-write needs --uci and --uci-dir DIR\n");
    return 2;
  }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  /* Require playback loop machine for screen options */
  if ((display_at > 0 || display_ansi) && display_dump_path == nullptr) {
    printf("--display-at and --display-ansi need --display-dump\n");
    return 2;
  }
  if (display_dump_path != nullptr && display_dump_is_ppm(display_dump_path) &&
      (display_ansi || display_ascii)) {
    printf("A .ppm --display-dump is a picture, --display-ansi and --display-ascii do not apply\n");
    return 2;
  }
  if (display_ascii && !display_live && !display_ansi) {
    printf("--display-ascii needs --display or --display-ansi\n");
    return 2;
  }
  if (palette_given && !display_live && !display_ansi &&
      !(display_dump_path != nullptr && display_dump_is_ppm(display_dump_path))) {
    printf("--palette needs --display, --display-ansi or a .ppm --display-dump\n");
    return 2;
  }
  if (display_dump_path != nullptr || type_text != nullptr || expect_text != nullptr ||
      display_live) {
    const char * refused = nullptr;
    if (onboard_out) refused = "-o onboard";
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
    else if (sidemu_dir != nullptr) refused = "--sidemu-update";
#endif
    if (refused != nullptr) {
      printf("%s cannot be used with --display, --display-dump, --type or --expect\n", refused);
      return 2;
    }
  }
  if (display_fps > 0 && !display_live) {
    printf("--display-fps needs --display\n");
    return 2;
  }
#if US_HAVE_RTMIDI
  /* Port picked before tune load, opened right before playback loop */
  int midi_in_port = -1;
  if (midi_in_spec != nullptr) {
    if (!strcmp(midi_in_spec, "list")) { MidiIn::list_ports(); return 0; }
    const char * refused = nullptr;
    if (onboard_out) refused = "-o onboard";
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
    else if (sidemu_dir != nullptr) refused = "--sidemu-update";
#endif
    if (refused != nullptr) {
      printf("%s cannot be used with --midi-in\n", refused);
      return 2;
    }
    midi_in_port = midi_port_match(MidiIn::port_names(), midi_in_spec);
    if (midi_in_port < 0) {
      printf("--midi-in %s: no such MIDI input port, see --midi-in list\n", midi_in_spec);
      return 2;
    }
  }
#endif
  if (display_live) {
    /* Log lines and mid run stdout dump would land on alternate screen */
    if (us_log.any()) {
      printf("logging switches cannot be used with --display\n");
      return 2;
    }
    if (display_at > 0 && !strcmp(display_dump_path, "-")) {
      printf("--display-at with --display-dump - cannot be used with --display\n");
      return 2;
    }
    if (!LiveView::terminal_ok()) {
      printf("--display needs terminal on stdin and stdout\n");
      return 2;
    }
  }
#endif
#if defined(US_SCOPE) && US_SCOPE
  if (scope_on && onboard_out) {
    printf("-o onboard cannot be used with --scope: the board plays by itself, use -o usbsid\n");
    return 2;
  }
  if (scope_on && !display_live && !ScopeOverlay::terminal_ok()) {
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    printf("--scope needs --display or a terminal on stdin and stdout\n");
#else
    printf("--scope needs a terminal on stdin and stdout\n");
#endif
    return 2;
  }
  /* Overlay sits from column 83: keep printed lines clear of it */
  if (scope_on && !display_live && ScopeOverlay::wide_enough()) g_text_cut_cols = kScopeOverlayLeftCols + kScopeGapCols;
#endif
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
  /* Run hidden SIDEmu firmware update PRGs against real board, then exit
   * Self contained: leave normal playback below untouched */
  if (sidemu_dir != nullptr) {
    const char * refused = nullptr;
    if (output != OutputMode::USBSID || onboard_out) refused = "-o/--output other than usbsid";
    else if (no_device) refused = "-n/--no-device";
    else if (wav_path != nullptr) refused = "-w";
    else if (onboard_detach) refused = "--detach";
    else if (board_cmds != 0) refused = "--board-*";
    else if (trace_path != nullptr) refused = "-T";
    else if (solo_spec != nullptr) refused = "-S";
    else if (mute_solo_spec != nullptr) refused = "-ms";
    else if (mute_spec != nullptr) refused = "-m";
    else if (select_sids_spec != nullptr) refused = "-ss";
    else if (reu_kb != 0) refused = "--reu";
    else if (turbo.mode != TurboMode::Off) refused = "--turbo";
    else if (uci.on) refused = "--uci";
    if (refused != nullptr) {
      printf("%s cannot be used with --sidemu-update\n", refused);
      return 2;
    }
    if (mirror_sockets) printf("  mirror   : off, not used with --sidemu-update\n");

    fputs(US_PLAYER_BANNER, stdout);
    Machine machine;
    if (forced_model != VideoModel::Count) machine.set_video_model(forced_model);
    static RomStore sidemu_no_roms;
    if (no_roms) machine.mmu().roms = sidemu_no_roms.roms();
    /* Require ROMs: PRGs start by typing RUN at BASIC prompt */
    if (!machine.mmu().roms.complete()) {
      printf("  roms     : BASIC and KERNAL ROMs are required for update, not available%s\n",
             no_roms ? " with --no-roms" : " in this build");
      return 1;
    }

    /* Check PRG files before touching board */
    Player player(machine);
    player.keep_video_model(forced_model != VideoModel::Count);
#if defined(_WIN32)
    const bool ansi = _isatty(_fileno(stdout)) != 0;
#else
    const bool ansi = isatty(STDOUT_FILENO) != 0;
#endif
    SidemuUpdate update(machine, player, sidemu_dir,
                        [](const std::string & text) { fputs(text.c_str(), stdout); fflush(stdout); },
                        ansi);
    std::string update_error;
    if (!sidemu_files.empty()) {
      std::vector<std::string> names;
      size_t from = 0;
      while (from <= sidemu_files.size()) {
        size_t comma = sidemu_files.find(',', from);
        if (comma == std::string::npos) comma = sidemu_files.size();
        if (comma > from) names.push_back(sidemu_files.substr(from, comma - from));
        from = comma + 1;
      }
      if (names.empty()) {
        printf("  update   : --sidemu-files names no file\n");
        return 2;
      }
      update.set_files(names);
    }
    if (!update.prepare(update_error)) {
      printf("  update   : %s\n", update_error.c_str());
      return 1;
    }

    UsbSidBackend usb;
    const bool opened = sidemu_sync ? usb.open_sync(board_order) : usb.open(board_order);
    usb.set_sync_reset(false);  /* update sends program writes only */
    if (!opened) {
      printf("  device   : no USBSID-Pico board could be opened\n");
      return 1;
    }
    usb.set_pause_reads(!sidemu_sync);
    usb.set_read_settle_ms(sidemu_settle);
    usb.set_read_trace(sidemu_trace);
    update.set_realtime(!sidemu_sync);
    printf("  mode     : %s\n", sidemu_sync ? "blocking cycled writes" : "ring writes, paused reads");
    machine.set_sid_backend(usb);
    printf("  device   : %d board%s, %d SID%s\n", usb.num_boards(),
           usb.num_boards() == 1 ? "" : "s", usb.num_sids(), usb.num_sids() == 1 ? "" : "s");

    /* Send reads to board for signature check */
    SidConfig & cfg = machine.sid().config();
    cfg.real_reads = true;
    cfg.force_socket_two = force_socket_two;
    cfg.force_address = force_address;
    cfg.forced_address = forced_address;
    cfg.access_overhead = static_cast<uint8_t>(overhead);
    cfg.sids_socket_one = usb.sids_socket_one();
    cfg.sids_socket_two = usb.sids_socket_two();
    cfg.fmopl_sid = -1;
    usb.set_clock_rate(machine.vic().timing().clock_hz);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    update.set_cancel([&usb]() { return g_stop != 0 || usb.read_failed(); });
    const SidemuResult result = update.run();
    if (usb.read_failed()) printf("  device   : register read could not drain write ring\n");
    usb.close();
    /* Return exit code only: runner prints SUCCESS or FAIL line */
    return result.ok ? 0 : 1;
  }
#endif

  /* The onboard player runs on exactly one board */
  if ((onboard_out || board_cmds != 0) && board_order.size() > 1) {
    printf("  onboard uses exactly one board, --boards names %zu\n", board_order.size());
    return 2;
  }
  OnboardOptions onboard;
  onboard.board = board_order.empty() ? nullptr : board_order[0].c_str();

  /* One-shot board commands need no file */
  if (board_cmds != 0) {
    onboard.one_shots = board_cmds;
    return onboard_command(onboard);
  }

  if (onboard_out) {
    const char * refused = nullptr;
    if (trace_path != nullptr) refused = "-T";
    else if (solo_spec != nullptr) refused = "-S";
    else if (mute_solo_spec != nullptr) refused = "-ms";
    else if (select_sids_spec != nullptr) refused = "-ss";
    else if (force_address) refused = "-fa";
    else if (vic_name != nullptr) refused = "--vic";
    else if (vsp_bug) refused = "--vsp-bug";
    else if (reu_kb != 0) refused = "--reu";
    else if (turbo.mode != TurboMode::Off) refused = "--turbo";
    else if (uci.on) refused = "--uci";
    else if (wav_path != nullptr) refused = "-w";
    if (refused != nullptr) {
      printf("%s cannot be used with --output=onboard\n", refused);
      return 2;
    }
  } else if (onboard_detach) {
    printf("--detach needs --output=onboard\n");
    return 2;
  }

  if (path == nullptr) { usage(argv[0]); return 2; }

  std::vector<data_t> bytes;
  const bool from_stdin = onboard_out && !strcmp(path, "-");
  if (!(from_stdin ? read_stdin(bytes) : read_file(path, bytes))) {
    printf("cannot read %s\n", from_stdin ? "stdin" : path);
    return 1;
  }

  /* Names hold PETSCII: shifted letters print as capitals, the rest as ? */
  const auto shown = [](const char * name) {
    std::string s;
    for (const unsigned char * p = reinterpret_cast<const unsigned char *>(name); *p != '\0'; p++) {
      if (*p >= 0x20 && *p < 0x7f) s += static_cast<char>(*p);
      else if (*p >= 0xc1 && *p <= 0xda) s += static_cast<char>(*p - 0x80);
      else s += '?';
    }
    return s;
  };

  /* D64 images: first program starts like a PRG, a virtual drive serves files */
  std::vector<std::unique_ptr<D64Image>> disks;
  std::string disk_start;
  std::string auto_type;  /* LOAD and RUN typed for a D64 on the emulated 1541 */
  std::vector<data_t> drive_rom_bytes;
  std::string drive_rom_path;
  {
    SidFile probe;
    if (!from_stdin && D64Image::size_ok(bytes.size()) && !sidfile_parse(bytes.data(), bytes.size(), probe)) {
      std::unique_ptr<D64Image> disk(new D64Image);
      std::string why;
      if (!disk->parse(bytes.data(), bytes.size(), why)) {
        printf("%s: %s\n", path, why.c_str());
        return 1;
      }
      const VFile * start = d64_file != nullptr ? disk->find_program(d64_file) : disk->first_program();
      if (start == nullptr) {
        printf("%s holds no program%s\n", path, d64_file != nullptr ? " with that name" : "");
        return 1;
      }
      disk_start = start->name;
      if (drive_1541) {
        /* The drive loads it: boot to BASIC with an empty program, then type the load */
        static const uint8_t kIdle[] = { 0x01, 0x08, 0x07, 0x08, 0x0a, 0x00, 0x8f, 0x00, 0x00, 0x00 };
        bytes.assign(kIdle, kIdle + sizeof(kIdle));
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
        if (type_text == nullptr) {
          auto_type = std::string("LOAD\"") + (d64_file != nullptr ? d64_file : "*") + "\",8,1\\rRUN\\r";
          type_text = auto_type.c_str();
        }
#endif
      } else {
        bytes.assign(start->data, start->data + start->size);
      }
      disks.push_back(std::move(disk));
    } else if (d64_file != nullptr) {
      printf("--d64-file needs a D64 as the file\n");
      return 2;
    }
    for (const char * file : extra_disks) {
      std::vector<data_t> raw;
      std::unique_ptr<D64Image> disk(new D64Image);
      std::string why;
      if (!read_file(file, raw)) { printf("cannot read %s\n", file); return 1; }
      if (!disk->parse(raw.data(), raw.size(), why)) { printf("%s: %s\n", file, why.c_str()); return 1; }
      disks.push_back(std::move(disk));
    }
  }

  if (drive_1541) {
#if !(defined(US_C64_DISPLAY) && US_C64_DISPLAY)
    printf("--drive-1541 needs a build with C64_DISPLAY=1\n");
    return 2;
#endif
    if (disks.empty()) {
      printf("--drive-1541 needs a D64 as the file or --disk\n");
      return 2;
    }
    if (!load_drive_rom(drive_rom, drive_rom_bytes, drive_rom_path)) {
      printf("1541 ROM not found: %s\n", drive_rom != nullptr
             ? "no 16 KB ROM at the --drive-rom path"
             : "give it with --drive-rom FILE (VICE: data/DRIVES/dos1541-325302-01+901229-05.bin)");
      return 1;
    }
  } else if (drive_rom != nullptr) {
    printf("--drive-rom needs --drive-1541\n");
    return 2;
  }

  /* File type comes from the content, a PSID declares it in the first four bytes */
  SidFile info;
  PrgFile program;
  const bool is_sid = sidfile_parse(bytes.data(), bytes.size(), info);
  const bool is_prg = !is_sid && prgfile_parse(bytes.data(), bytes.size(), program);

  if (!is_sid && !is_prg) {
    printf("%s is neither a SID file nor a program this player understands\n",
           path);
    return 1;
  }

  if (prg_sids > 0 && !is_prg) {
    printf("-sc applies to PRG/P00 files only, a SID file has its own SID count\n");
    return 1;
  }

  if (!disks.empty() && (is_sid || onboard_out)) {
    printf("%s\n", is_sid ? "--disk applies to PRG/P00 and D64 files only"
                           : "D64 disks are not served to the board, use another output");
    return 1;
  }

  fputs(US_PLAYER_BANNER, stdout);
  g_player_lines = 1;
  printf("%s\n", path);
  if (drive_1541) printf("  drive    : emulated 1541, ROM %s\n", drive_rom_path.c_str());
  if (!disks.empty()) {
    printf("  disk     : %s, %s, %zu files%s%s%s\n", shown(disks[0]->name()).c_str(), shown(disks[0]->id()).c_str(),
           disks[0]->files().size(),
           disk_start.empty() ? "" : ", starts ", shown(disk_start.c_str()).c_str(),
           disks.size() > 1 ? ", key d swaps disks" : "");
  }
  if (is_sid) {
    print_tune(info, soft_stereo);
  } else {
    printf("  program  : %s%s%s\n",
           program.is_p00 ? "P00 container" : "PRG",
           program.name[0] != '\0' ? ", " : "",
           program.name[0] != '\0' ? program.name : "");
    printf("  memory   : $%04x-$%04x, %zu bytes\n",
           program.load_addr, program.end_addr, program.data_size);
    if (program.has_sys_stub) {
      printf("  start    : RUN, which SYSes to $%04x\n", program.sys_addr);
    } else if (program.is_basic()) {
      printf("  start    : RUN\n");
    } else {
      printf("  start    : SYS %u\n", program.load_addr);
    }
  }
  if (vic_name != nullptr) {
    const bool used = !is_sid || !info.video_known || vic_chip_fits(forced_model, info.video_model);
    printf("  vic      : %s%s\n", vic_timing(forced_model).name,
           used ? "" : vic_is_pal(info.video_model) ? ", not used: tune asks for PAL" : ", not used: tune asks for NTSC");
  }
  if (info_only) return 0;
  if (is_sid && info.is_mus_player) {
    /* Refuse MUS data, it is not 6502 code */
    return 1;
  }

  /* Onboard player: the board plays, the host emulates nothing */
  if (onboard_out) {
    /* The upload size field is 16 bit */
    if (bytes.size() > 65535) {
      printf("%s is %zu bytes, the board takes at most 65535\n", path, bytes.size());
      return 1;
    }
    const uint16_t songs = is_sid ? info.songs : 1;
    if (song > songs) {
      printf("song %u does not exist, the tune has %u\n", song, songs);
      return 2;
    }
    if (mirror_sockets) printf("  mirror   : off, not used with --output=onboard\n");
    onboard.data = bytes.data();
    onboard.size = bytes.size();
    onboard.is_sid = is_sid;
    onboard.songs = songs;
    onboard.default_song = is_sid ? info.start_song : 1;
    onboard.sid_count = is_sid ? info.sid_count : (prg_sids > 0 ? prg_sids : 1);
    onboard.song = song;
    onboard.seconds = seconds;
    onboard.single = single;
    onboard.force_two = force_socket_two;
    onboard.detach = onboard_detach;
    if (mute_spec != nullptr) {
      if (!parse_voice_spec(mute_spec, onboard.mute_mask)) {
        printf("  cannot read --mute %s, expected CHIP or CHIP:VOICE, for example 1:3,2\n", mute_spec);
        return 2;
      }
      onboard.has_mute = true;
    }
    const SongLengths onboard_lengths =
      load_songlengths(bytes, is_sid, info, song != 0 ? song : onboard.default_song,
                       use_songlengths, songlengths_path);
    onboard.song_length_ms = [&](uint16_t s) -> uint32_t {
      return is_sid ? song_length_ms(onboard_lengths, info, s, use_songlengths) : 0u;
    };
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    return run_onboard(onboard, &g_stop);
  }

  /* RAM of the expansion, read once: the file is never written */
  ReuImage reu_image;
  if (reu_image_path != nullptr) {
    std::vector<data_t> image;
    if (!read_file(reu_image_path, image)) { printf("cannot read %s\n", reu_image_path); return 1; }
    if (image.size() > static_cast<size_t>(reu_kb) << 10) {
      printf("%s does not fit in a REU of %u KB\n", reu_image_path, static_cast<unsigned>(reu_kb));
      return 1;
    }
    reu_image = std::make_shared<const std::vector<data_t>>(std::move(image));
  }

  Machine machine;
  if (forced_model != VideoModel::Count) machine.set_video_model(forced_model);
  static RomStore no_rom_store;
  if (no_roms) {
    machine.mmu().roms = no_rom_store.roms();
    printf("  roms     : none, stub KERNAL\n");
  }

  /* Only one can be the machine's backend, tracing implies no hardware */
  std::vector<TraceSidBackend::Event> trace_buffer;
  TraceSidBackend * trace = nullptr;
  UsbSidBackend usb;
#if US_HAVE_RTMIDI
  ASIDBackend asid;
#endif
#if US_HAVE_NETDEVICE
  NetworkSidBackend net;
#endif

  /* Writes go nowhere while fast forwarding, see the 'f' key */
  NullSidBackend ff_null;
  /* The real backend, put back after fast forward */
  SidBackend * active_backend = nullptr;

  /* Software SID, outlives the play loop, configured only when the output needs it */
  ResidFpSidBackend soft;
  AudioOut audio;
  WavWriter wav;
  std::vector<int16_t> soft_buf;
  bool soft_active = false;
  /* Kept to reconfigure for the tune's video standard after load */
  unsigned soft_out_rate = 0;
  uint8_t soft_chips = 0;
  SoftSidModel soft_model = SoftSidModel::Mos6581;
  uint32_t soft_clock = 0;

#if defined(US_SCOPE) && US_SCOPE
  /* --scope: voice history for the live view, fed from soft or from a muted copy of it */
  ScopeSet scope_set;
  size_t scope_window = 0;                /* frames one scope row covers */
  ResidFpSidBackend scope_shadow;         /* hardware outputs: muted reSIDfp beside real backend */
  std::unique_ptr<ScopeFanOut> scope_fan; /* real backend in front, scope_shadow behind */
  unsigned scope_rate = 0;
  uint8_t scope_chips = 0;
  SoftSidModel scope_model = SoftSidModel::Mos6581;
  uint32_t scope_clock = 0;
  std::vector<int16_t> scope_audio;       /* shadow audio, thrown away */
  std::vector<int16_t> scope_frames;      /* take_scope() voices */
  std::vector<int16_t> scope_fm;          /* take_scope() FM trace */
  std::vector<int16_t> scope_lanes;       /* voices then FM, one frame per voices + 1 values */
#endif

  /* Chained in below once the downstream backend is known */
  if (trace_path != nullptr) {
    trace_buffer.resize(4u * 1000u * 1000u);
    trace = new TraceSidBackend(trace_buffer.data(), trace_buffer.size());
    trace->set_source(&machine.sid());
  }

  if (output == OutputMode::USBSID && !no_device) {
    /* Real reads need the unthreaded driver, it refuses reads beside the ring thread: -rr plays
     * with blocking cycled writes in order, as VICE does with -usreadmode 1 */
#ifdef USBSID_HARDSID
    usb.set_hardsid_buffer(hardsid_buffer);
#endif
    if (real_reads ? usb.open_sync(board_order) : usb.open(board_order)) {
      machine.set_sid_backend(usb);
      const auto & boards = usb.manager().Boards();
#ifdef USBSID_HARDSID
      const bool one_hardsid = boards.size() == 1 && UsbSidBackend::is_hardsid(boards[0].serial);
      const bool any_hardsid = UsbSidBackend::is_hardsid(boards.back().serial);
#else
      const bool one_hardsid = false, any_hardsid = false;
#endif
      if (one_hardsid) {
#ifdef USBSID_HARDSID
        printf("  device   : %s\n", UsbSidBackend::hardsid_name(boards[0].serial).c_str());
#endif
      } else if (usb.num_boards() == 1) {
        printf("  device   : %s, pcb v%d, %d SID%s (socket one %d, socket two %d)\n",
          machine.sid().backend().get_backend_type_string(),
          usb.pcb_version(), usb.num_sids(), usb.num_sids() == 1 ? "" : "s",
          usb.sids_socket_one(), usb.sids_socket_two());
      } else {
        printf("  device   : %d %s boards, %d SID%s total\n",
          usb.num_boards(),
          any_hardsid ? "SID" : machine.sid().backend().get_backend_type_string(),
          usb.num_sids(), usb.num_sids() == 1 ? "" : "s");
      }
      if (!board_order.empty() && !one_hardsid) {
        for (size_t b = 0; b < boards.size(); b++) {
#ifdef USBSID_HARDSID
          if (UsbSidBackend::is_hardsid(boards[b].serial)) {
            printf("               board %zu: %s\n", b + 1,
                   UsbSidBackend::hardsid_name(boards[b].serial).c_str());
            continue;
          }
#endif
          printf("               board %zu: pcb v%d, %d SID%s, serial %s\n",
                 b + 1, boards[b].pcbversion, boards[b].numsids,
                 boards[b].numsids == 1 ? "" : "s",
                 boards[b].serial.empty() ? "<unknown>" : boards[b].serial.c_str());
        }
      }
      for (const auto & wanted : board_order) {
        bool opened = false;
        for (const auto & b : boards) if (b.serial == wanted) { opened = true; break; }
        if (!opened) printf("  warning  : --boards asked for %s, not opened "
                             "(not attached, or already claimed)\n", wanted.c_str());
      }
      active_backend = &usb;
    } else {
      /* Fallback is announced, silence looks like a broken tune */
      printf("  device   : none found, synthesising instead (--output=audio)\n");
      output = OutputMode::Audio;
    }
  }

#if US_HAVE_RTMIDI
  if (output == OutputMode::ASID && !no_device) {
    int nosids = info.sid_count;
    if (nosids > 4) {
      printf("ASID output supports a maximum of 4 SID Chips, tune has %d SID Chips!\n",
        nosids);
      return 2;
    }
    if (asid.asid_init(asid_midi_port, nosids)) {

      machine.set_sid_backend(asid);
      printf("  device   : Midi using %s port %d: %s\n",
        machine.sid().backend().get_backend_type_string(),
        asid.curr_port(),
        asid.curr_device().c_str());
      if (is_sid && info.is_rsid)
        printf("  warning  : RSID tune, samples can be too much for ASID: may sound wrong or stay silent\n");
      active_backend = &asid;
    } else {
      /* Fallback is announced, silence looks like a broken tune */
      printf("  device   : none found, synthesising instead (--output=audio)\n");
      output = OutputMode::Audio;
    }
  }
#endif

#if US_HAVE_NETDEVICE
  if (output == OutputMode::NetDevice) {
    /* Set limits before connect() starts sender thread */
    net.set_max_batch_cycles(nsd_batch > 0 ? static_cast<uint32_t>(nsd_batch) : 0);
    net.set_max_packet_bytes(nsd_packet > 0 ? static_cast<uint32_t>(nsd_packet) : 0);
    if (net.connect(net_host, static_cast<uint16_t>(net_port))) {
      /* A SID file wants a chip count, a program says nothing, assume two
       * --net-sids overrides */
      const uint8_t chips = static_cast<uint8_t>(
        (net_sids > 0) ? net_sids
                        : (is_sid ? info.sid_count : (prg_sids > 0 ? prg_sids : 2)));
      net.set_sid_count(chips); /* clamped to kMaxSids (15) internally */
      /* The server takes the access cycle off every delay, no overhead unless --overhead
       * Idle frames are sent as time (SidConfig::render_idle) */
      if (!overhead_given) overhead = 0;
      machine.sid().config().render_idle = true;
      machine.set_sid_backend(net);
      printf("  device   : %s at %s:%d, protocol v%d, %u SID%s\n",
             machine.sid().backend().get_backend_type_string(),
             net_host, net_port, net.protocol_version(), net.sid_count(),
             net.sid_count() == 1 ? "" : "s");
      active_backend = &net;
    } else {
      /* Fallback as above */
      printf("  device   : cannot reach %s:%d, synthesising instead (--output=audio)\n",
             net_host, net_port);
      output = OutputMode::Audio;
    }
  }
#endif

  if (output == OutputMode::Audio || output == OutputMode::Wav) {
    /* The device decides the rate, synthesis is configured for what it runs at */
    unsigned rate = soft_rate;
    if (output == OutputMode::Audio) {
      if (!audio.open(soft_rate, soft_stereo ? 2 : 1)) {
        printf("  audio    : %s\n", audio.error());
        return 1;
      }
      rate = audio.rate();
    }

    const uint32_t clock_hz = machine.vic().timing().clock_hz;
    /* Model and chip count from sidfile.cpp, Unknown and Any fall to 6581 */
    const SoftSidModel model = (is_sid && info.sid_model == SidModel::Mos8580)
                             ? SoftSidModel::Csg8580 : SoftSidModel::Mos6581;
    /* A SID file gives the chip count, a program gets two (spare is silent until written to) */
    const uint8_t chips = static_cast<uint8_t>(
      is_sid ? info.sid_count : (prg_sids > 0 ? prg_sids : 1));

#if US_SOFTSID_THREADS
    soft.set_workers(ResidFpSidBackend::default_workers());
#endif
    if (!soft.configure(chips, static_cast<double>(clock_hz), rate,
                        soft_quality, model, soft_stereo)) {
      printf("  audio    : reSIDfp would not accept %u Hz at a %u Hz clock\n",
             rate, clock_hz);
      return 1;
    }
    /* configure() clamps to kMaxSoftSids (15), soft.chips() has the built count */
    const uint8_t real_chips = soft.chips();
    /* Not touched by configure(), set once for the whole run */
    soft.set_sid_gain(static_cast<float>(
      (soft_sid_volume < 0) ? 0 : soft_sid_volume) / 100.0f);
    soft.set_fm_gain(static_cast<float>(
      (soft_fm_volume < 0) ? 0 : soft_fm_volume) / 100.0f);
    /* Panning hint from the v5 file, one call per chip built
     * No effect without --stereo, a program has no header */
    if (soft_stereo && is_sid) {
      for (uint8_t c = 0; c < real_chips; c++) {
        soft.set_pan(static_cast<uint8_t>(c + 1), info.sid_pan[c]);
      }
    }
    /* attach() sets access_overhead to 0, a software SID needs that */
    soft.attach(machine);
    active_backend = &soft;
    soft_active = true;
    soft_out_rate = rate;
    soft_chips = real_chips;
    soft_model = model;
    soft_clock = clock_hz;
    soft_buf.resize(65536);
    overhead = 0;   /* for the header below to report what is actually in force */

    if (output == OutputMode::Wav) {
      const char * out = (wav_path != nullptr) ? wav_path : "usbsid.wav";
      if (!wav.open(out, rate, soft_stereo ? 2 : 1)) {
        printf("  audio    : cannot write %s\n", out);
        return 1;
      }
      printf("  output   : %s, %u Hz, %s, %u chip%s, %s\n", out, rate,
             soft_stereo ? "stereo" : "mono", real_chips,
             real_chips == 1 ? "" : "s",
             soft_quality == SoftSidQuality::Good ? "sinc" : "linear");
    } else {
      printf("  output   : reSIDfp to the default audio device, %u Hz, %s, "
             "%u chip%s, %s\n", rate, soft_stereo ? "stereo" : "mono",
             real_chips, real_chips == 1 ? "" : "s",
             soft_quality == SoftSidQuality::Good ? "sinc" : "linear");
    }
    /* Stops the pacer too
     * Audio ring is the clock (drains at the device rate), a WAV renders as fast as it can */
    no_device = true;
  }

#if defined(US_SCOPE) && US_SCOPE
  if (scope_on) {
    constexpr unsigned kShadowRate = 32000;
    constexpr unsigned kWindowMs = 30;
    const uint32_t clock_hz = machine.vic().timing().clock_hz;
    const uint8_t chips = static_cast<uint8_t>(
      is_sid ? info.sid_count : (prg_sids > 0 ? prg_sids : 2));
    scope_model = (is_sid && info.sid_model == SidModel::Mos8580)
                ? SoftSidModel::Csg8580 : SoftSidModel::Mos6581;
    if (soft_active) {
      /* Audio and wav: reSIDfp already runs, tap its voices */
      soft.set_scope(true);
      scope_rate = soft_out_rate;
    } else if (active_backend != nullptr) {
      /* Board, network or asid: muted reSIDfp gets the same writes, access cost and idle time added */
#if US_SOFTSID_THREADS
      scope_shadow.set_workers(ResidFpSidBackend::default_workers());
#endif
      if (!scope_shadow.configure(chips, static_cast<double>(clock_hz), kShadowRate,
                                  SoftSidQuality::Fast, scope_model, false)) {
        printf("  scope    : reSIDfp would not accept %u Hz at a %u Hz clock\n", kShadowRate, clock_hz);
        return 1;
      }
      scope_shadow.set_scope(true);
      scope_rate = kShadowRate;
      scope_chips = scope_shadow.chips();
      scope_clock = clock_hz;
      scope_fan.reset(new ScopeFanOut(*active_backend, scope_shadow));
      scope_fan->bind(&machine);
      scope_fan->set_shadow(true);
      scope_fan->anchor();
      machine.set_sid_backend(*scope_fan);
      active_backend = scope_fan.get();
      scope_audio.resize(4096);
    } else {
      printf("--scope needs an output, not -n\n");
      return 2;
    }
    unsigned voices = soft_active ? soft.scope_voices() : scope_shadow.scope_voices();
    /* A PRG or P00 shows one SID unless -sc says more, audio plays its default two anyway */
    if (!is_sid) voices = std::min(voices, 3u * static_cast<unsigned>(prg_sids > 0 ? prg_sids : 1));
    /* Mix lanes: mono, or L and R with --stereo */
    scope_set.reset(voices, soft_active ? soft.channels() : 1u, scope_rate / 5);
    scope_window = static_cast<size_t>(scope_rate) * kWindowMs / 1000;
    scope_frames.resize(static_cast<size_t>(voices) * 2048);
    scope_fm.resize(2048);
    scope_lanes.resize(static_cast<size_t>(voices + 1) * 2048);
    printf("  scope    : %u voice%s from %s\n", voices, voices == 1 ? "" : "s",
           soft_active ? "reSIDfp output" : "muted reSIDfp copy");
  }
#endif

  /* Chain the trace in front of the playing backend, after attach() */
  if (trace != nullptr) {
    trace->set_next(active_backend);
    machine.set_sid_backend(*trace);
    active_backend = trace;
  }

  /* Hardware and access cost, set before loading as the init writes need the same spacing */
  SidConfig & sid_config = machine.sid().config();
  sid_config.real_reads = real_reads;
  sid_config.mirror_sockets = mirror_sockets;
  sid_config.force_socket_two = force_socket_two;
  sid_config.force_address = force_address;
  sid_config.forced_address = forced_address;
  sid_config.access_overhead = static_cast<uint8_t>(overhead);
  /* Socket counts are board 1's: -f moves the tune to board 1's socket two */
  sid_config.sids_socket_one = usb.sids_socket_one();
  sid_config.sids_socket_two = usb.sids_socket_two();
  sid_config.fmopl_sid = usb.fmopl_sid();
  sid_config.pairs_share_socket = usb.pairs_share_socket();
  /* Several boards without -f/-fa/--select-sids: backend picks the first FM/OPL in --boards order
   * -f/-fa and --select-sids turn that off, FM/OPL is parked (fmopl_sid -1)
   * and only reached through an fm entry */
  const bool multi_board = usb.is_open() && usb.num_boards() > 1;
  const bool force_remap = force_socket_two || force_address;
  if ((multi_board && force_remap) || select_sids_spec != nullptr) {
    sid_config.fmopl_sid = -1;
  }
  /* ASID carries FM/OPL in message 0x60, leave $df40/$df50 parked */
  if (output == OutputMode::ASID) {
    sid_config.fmopl_sid = -1;
  }
  if (multi_board && select_sids_spec == nullptr && is_sid && info.has_fm_opl) {
    if (force_remap) {
      printf("  fm/opl   : not used, -f/-fa move the SIDs "
             "(name it with --select-sids fm:SLOT)\n");
    } else if (usb.fmopl_sid() >= 1) {
      printf("  fm/opl   : board %d, slot %d\n", usb.fmopl_board(), usb.fmopl_sid());
    } else {
      printf("  fm/opl   : none of the boards has one configured\n");
    }
  }

  /* --select-sids maps tune SIDs to board sockets (or logical slots with several --boards)
   * Output only, emulation still sees every SID. Unused on other outputs */
  if (select_sids_spec != nullptr) {
    uint8_t sids[kMaxSids];
    uint8_t count = 0;
    if (!parse_sid_select(select_sids_spec, sids, count)) {
      printf("  cannot read --select-sids %s, expected a comma separated "
             "list of SID numbers counting from 1, each optionally followed "
             "by :SLOT, and fm for the FM/OPL, for example 3,4,5 or "
             "3:1,5:4,fm:2\n", select_sids_spec);
      return 2;
    }
    const bool fm_ok = usb.set_sid_select(sids, count);
    const uint8_t slots = static_cast<uint8_t>(usb.num_slots());
    if (output == OutputMode::USBSID) {
      printf("  sid select:\n");
      bool any = false;
      for (uint8_t s = 0; s < count && s < slots; s++) {
        if (sids[s] == 0) continue;
        if (sids[s] == kSelectFmOpl) printf("   slot %u <- FM/OPL\n", s + 1);
        else printf("   slot %u <- tune SID %u\n", s + 1, sids[s]);
        any = true;
      }
      if (!any) printf(" (nothing in range)");
      uint8_t beyond = 0;
      for (uint8_t s = slots; s < count; s++) if (sids[s] != 0) beyond++;
      if (beyond > 0) printf(" (%u beyond slot %u ignored, only %u socket%s)",
                              beyond, slots, slots, slots == 1 ? "" : "s");
      printf("\n");
      if (!fm_ok && usb.is_open()) {
        printf("  warning  : --select-sids fm names a slot that is not a "
               "configured FM/OPL, FM/OPL not played\n");
      }
      if (is_sid) {
        for (uint8_t s = 0; s < count && s < slots; s++) {
          if (sids[s] == kSelectFmOpl) {
            if (!info.has_fm_opl) {
              printf("  warning  : --select-sids fm, but the tune does not "
                     "flag FM/OPL use\n");
            }
            continue;
          }
          if (sids[s] != 0 && sids[s] > info.sid_count) {
            printf("  warning  : tune only has %u SID%s, --select-sids asks "
                   "for SID %u\n", info.sid_count,
                   info.sid_count == 1 ? "" : "s", sids[s]);
          }
        }
      }
    }
  }

  /* --solo, set before Player/init_tune(), the first power-on writes are dropped too
   * Only chip/voice combos in SPEC reach the backend
   * Dropped in Mos6581_8580::io_write() before the backend and before -srw logs it */
  if (solo_spec != nullptr) {
    uint8_t mask[kMaxSids] = { 0 };
    if (!parse_voice_spec(solo_spec, mask)) {
      printf("  cannot read --solo %s, expected CHIP or CHIP:VOICE, "
             "comma separated, counting from 1\n", solo_spec);
      return 2;
    }
    for (int c = 0; c < kMaxSids; c++) {
      for (int v = 0; v < 3; v++) {
        if (mask[c] & (1 << v)) {
          machine.sid().set_voice_solo(static_cast<uint8_t>(c + 1),
                                       static_cast<uint8_t>(v + 1));
        }
      }
    }
    print_voice_mask("solo", mask);
  }

  /* -sc: a program has no header, lay the SIDs out from $d400, $20 apart */
  if (prg_sids > 0) {
    sid_config.count = static_cast<uint8_t>(prg_sids);
    for (int i = 0; i < kMaxSids; i++) {
      sid_config.base[i] = (i < prg_sids) ? static_cast<addr_t>(0xd400 + i * 0x20) : 0;
    }
  }

  /* Set up --mirror before init writes go out, count program as one SID */
  const uint8_t tune_sids = static_cast<uint8_t>(
    is_sid ? info.sid_count : (prg_sids > 0 ? prg_sids : 1));
  const auto mirror_apply = [&]() {
    return mirror_setup(sid_config, tune_sids, usb.is_open() ? usb.num_boards() : 0,
                        select_sids_spec != nullptr, usb.mirror());
  };
  const MirrorState mirror_state = mirror_apply();
  print_mirror(mirror_state, sid_config, tune_sids);
  if (mirror_state == MirrorState::Ok && is_sid && info.has_fm_opl) {
    printf("  mirror   : FM/OPL is not mirrored\n");
  }

  Player player(machine);
  player.keep_video_model(forced_model != VideoModel::Count);
  if (vsp_bug) {
    machine.vic().set_vsp_bug(&machine.ram(), vsp_seed);
    printf("  vsp bug  : on, seed %u\n", static_cast<unsigned>(vsp_seed));
  }
  if (reu_kb != 0) {
    if (!machine.set_reu(reu_kb, reu_image)) { printf("no memory for the REU\n"); return 1; }
    printf("  reu      : %u KB at $DF00%s%s\n", static_cast<unsigned>(reu_kb),
           reu_image ? ", image " : "", reu_image ? reu_image_path : "");
  }
  if (turbo.mode != TurboMode::Off) {
    machine.set_turbo(turbo);
    printf("  turbo    : %u MHz%s%s\n", static_cast<unsigned>(turbo.mhz),
           turbo.mode == TurboMode::Registers ? " at start, registers on"
           : turbo.mode == TurboMode::EnableBit ? " once bit 0 of $D030 is set, registers on" : "",
           turbo.badlines ? "" : ", no bad line timing");
  }
  if (uci.on) {
    if (!machine.set_uci(uci)) { printf("cannot open the folder %s\n", uci.dir.c_str()); return 1; }
    if (uci.dir.empty()) printf("  uci      : at $DF1C, no folder, no file access\n");
    else printf("  uci      : at $DF1C, files in %s, %s\n", uci.dir.c_str(),
                uci.write ? "programs may write, rename and delete there" : "read only");
  }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  /* Raster line capture sets sprite collisions and records the picture, display keys never
   * switch it. Programs: always. Tunes: only for --display or a .ppm dump, capture costs
   * several times their emulation */
  if (!is_sid || display_live ||
      (display_dump_path != nullptr && display_dump_is_ppm(display_dump_path)))
    vic_line_capture(machine, true);
#endif
  if (is_sid) {
    if (!player.load_sid(bytes.data(), bytes.size(), song)) {
      printf("cannot load the tune\n");
      return 1;
    }
    /* Header read, set the board clock before the init writes go out */
    if (usb.is_open()) usb.set_clock_rate(machine.vic().timing().clock_hz);
#if US_HAVE_RTMIDI
    if (output == OutputMode::ASID) {
      asid.sendSIDEnvironment(vic_is_pal(machine.video_model()), 1);
      asid.send_sid_types(info);
    }
#endif
#if US_HAVE_NETDEVICE
    if (output == OutputMode::NetDevice) {
      /* By SID clock, not video standard: 6572 is PAL-N with a clock near NTSC */
      net.configure_tune(machine.vic().timing().clock_hz > 1000000, info.sid_model);
    }
#endif
    /* A BASIC RSID is a program after load_sid, started by RUN. Ask the player */
    if (player.is_prg()) {
      printf("  start    : RUN, this is an RSID holding a BASIC program\n");
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      vic_line_capture(machine, true); /* a program, see above */
#endif
      if (!player.init_prg()) {
        printf("cannot start the program\n");
        return 1;
      }
    } else if (!player.init_tune(song)) {
      printf("cannot initialise the tune\n");
      return 1;
    }
  } else {
    if (!player.load_prg(bytes.data(), bytes.size())) {
      printf("cannot load the program\n");
      return 1;
    }
    if (usb.is_open()) usb.set_clock_rate(machine.vic().timing().clock_hz);
#if US_HAVE_NETDEVICE
    if (output == OutputMode::NetDevice) {
      net.configure_tune(machine.vic().timing().clock_hz > 1000000, SidModel::Unknown);
    }
#endif
    /* Boots a machine and types RUN, takes a moment */
    if (!player.init_prg()) {
      printf("cannot start the program\n");
      return 1;
    }
  }
  if (machine.reu_hidden()) printf("  reu      : out of reach, a SID of this tune sits at $DF00\n");
  if (machine.uci_hidden()) printf("  uci      : out of reach, a SID of this tune sits at $DF00\n");

  const VicTiming & timing = machine.vic().timing();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (palette_chip) {
    c64_palette_chip(machine.video_model());
    printf("  palette  : measured luma of %s\n", timing.name);
  }
#endif

  /* Synthesis was configured before the file was read, an NTSC tune moves the clock after parsing
   * reSIDfp derives its resampler from the clock, PAL 985248 vs NTSC 1022727 is 3.8% off
   * Nothing played yet, costs one resampler table */
  if (soft_active && timing.clock_hz != soft_clock) {
    if (!soft.configure(soft_chips, static_cast<double>(timing.clock_hz),
                        soft_out_rate, soft_quality, soft_model, soft_stereo)) {
      printf("  audio    : reSIDfp would not accept %u Hz at a %u Hz clock\n",
             soft_out_rate, timing.clock_hz);
      return 1;
    }
    /* configure() resets pan_[] to Center, set the tune's panning hint again */
    if (soft_stereo && is_sid) {
      for (uint8_t c = 0; c < soft.chips(); c++) {
        soft.set_pan(static_cast<uint8_t>(c + 1), info.sid_pan[c]);
      }
    }
    soft.attach(machine);
    soft_clock = timing.clock_hz;
    /* attach() takes the backend, put the trace back in front */
    if (trace != nullptr) machine.set_sid_backend(*trace);
  }

#if defined(US_SCOPE) && US_SCOPE
  /* Muted copy: same clock change, then take over register file of init routine */
  if (scope_fan && timing.clock_hz != scope_clock) {
    if (!scope_shadow.configure(scope_chips, static_cast<double>(timing.clock_hz), scope_rate,
                                SoftSidQuality::Fast, scope_model, false)) {
      printf("  scope    : reSIDfp would not accept %u Hz at a %u Hz clock\n",
             scope_rate, timing.clock_hz);
      return 1;
    }
    scope_shadow.set_scope(true);
    scope_clock = timing.clock_hz;
    /* attach() makes it machine backend with software SID costs, none reach real output */
    SidConfig & cfg = machine.sid().config();
    const uint8_t overhead_kept = cfg.access_overhead;
    const bool idle_kept = cfg.render_idle;
    scope_shadow.attach(machine);
    cfg.access_overhead = overhead_kept;
    cfg.render_idle = idle_kept;
    machine.set_sid_backend(trace != nullptr ? static_cast<SidBackend &>(*trace)
                                             : static_cast<SidBackend &>(*scope_fan));
    scope_fan->anchor();
  }
#endif

  /* Mute after load, init_tune() powers the machine on again
   * The mute sits in the SID layer, same for board, speakers and WAV */
  if (mute_spec != nullptr || mute_solo_spec != nullptr) {
    uint8_t mask[kMaxSids] = { 0 };
    const char * spec = (mute_solo_spec != nullptr) ? mute_solo_spec : mute_spec;
    if (!parse_voice_spec(spec, mask)) {
      printf("  cannot read --%s %s, expected CHIP or CHIP:VOICE, "
             "comma separated, counting from 1\n",
             (mute_solo_spec != nullptr) ? "mute-solo" : "mute", spec);
      return 2;
    }
    if (mute_solo_spec != nullptr) {
      /* Only as many chips as the tune has, capped at kMaxSids */
      const int chips_here = is_sid
        ? ((player.tune().sid_count > kMaxSids) ? kMaxSids : player.tune().sid_count)
        : 2;
      for (int c = 0; c < kMaxSids; c++) {
        mask[c] = (c < chips_here) ? static_cast<uint8_t>(~mask[c] & 0x7) : 0;
      }
    }
    for (int c = 0; c < kMaxSids; c++) {
      for (int v = 0; v < 3; v++) {
        if (mask[c] & (1 << v)) {
          machine.sid().set_voice_mute(static_cast<uint8_t>(c + 1),
                                       static_cast<uint8_t>(v + 1), true);
        }
      }
    }
    print_voice_mask("muted", mask);
  }

  Pacer pacer;
  pacer.start(vic_cycles_per_frame(machine.video_model()), timing.clock_hz);


  if (is_sid) {
    printf("  playing  : song %u of %u, %s at %.2f Hz, driver at $%04x\n",
           player.song(), player.songs(), timing.name, pacer.frame_rate(),
           player.driver_address());
  } else {
    printf("  running  : %s at %.2f Hz\n", timing.name, pacer.frame_rate());
  }


  /* Song lengths from the database, key is the MD5 of the whole file */
  SongLengths lengths = load_songlengths(bytes, is_sid, player.tune(), player.song(),
                                         use_songlengths, songlengths_path);

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);

  const uint64_t frame_limit = (seconds > 0)
    ? static_cast<uint64_t>(static_cast<double>(seconds) * pacer.frame_rate())
    : 0;

  /* Raw console while the loop runs, restored by the destructor or on_signal, no-op when stdin is not a terminal */
  RawConsole console;
  const bool keys = RawConsole::interactive();
  /* Status line and log lines cannot share a terminal, logs win */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  /* Live view replaces status line, its messages go to footer */
  const bool status_line = keys && !us_log.timers && !us_log.memstate && !display_live;
  /* -n and -o wav run flat out, live view wants real time; board and audio ring pace already */
#if US_HAVE_RTMIDI
  /* MIDI input comes in real time, emulation follows it like live view */
  const bool display_pace = display_pacer_on(display_live || midi_in_port >= 0, !no_device,
                                             output == OutputMode::Audio);
#else
  const bool display_pace = display_pacer_on(display_live, !no_device,
                                             output == OutputMode::Audio);
#endif
  LiveView live_view(display_fps > 0 ? static_cast<unsigned>(display_fps) : kDisplayFpsDefault);
  uint64_t display_late = 0;  /* paced frames that came late, footer */
  if (scope_on && display_live && scope_set.voices > 0) live_view.set_scope(&scope_set, scope_window);
#endif
#if defined(US_SCOPE) && US_SCOPE
  /* Without --display the scope is drawn over the right columns of the normal output */
  ScopeOverlay scope_overlay;
  if (scope_on && !display_live && scope_set.voices > 0) scope_overlay.set_scope(&scope_set, scope_window);
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  live_view.set_ascii(display_ascii);
#if defined(US_KITTY) && US_KITTY
  /* Start with picture on kitty graphics terminals, text screen elsewhere */
  live_view.set_kitty(vic_kitty_terminal());
  live_view.set_pixels(!display_ascii && live_view.kitty());
#endif
  /* Tune info under the logo that SID files show, song changes with n, p and r */
  const auto logo_info = [&]() {
    if (!display_live || !is_sid) return;
    const SidFile & t = player.tune();
    /* PSID draws no screen of its own, RSID may */
    live_view.set_logo_forced(!t.is_rsid);
    char text[kUtf8FieldSize];
    std::vector<std::string> lines;
    lines.push_back(win1252_to_utf8(t.name, text, sizeof(text)));
    lines.push_back(win1252_to_utf8(t.author, text, sizeof(text)));
    lines.push_back(win1252_to_utf8(t.released, text, sizeof(text)));
    lines.push_back(std::string());
    char meta[64];
    snprintf(meta, sizeof(meta), "song %u/%u  %s  %s  %u SID%s", player.song(), player.songs(),
             t.is_rsid ? "RSID" : "PSID",
             t.video_known ? vic_timing(t.video_model).name : "?", t.sid_count,
             t.sid_count == 1 ? "" : "s");
    lines.push_back(meta);
    live_view.set_logo_info(lines);
  };
  logo_info();
#endif
#if defined(US_SCOPE) && US_SCOPE
  /* Move voice and FM frames a backend rendered into history */
  const auto scope_feed = [&](ResidFpSidBackend & backend) {
    const unsigned voices = backend.scope_voices();
    /* History may hold fewer voices than the backend renders */
    const unsigned keep = std::min(voices, scope_set.voices);
    if (voices == 0 || keep == 0 || scope_frames.empty()) return;
    const size_t cap = std::min(scope_fm.size(), scope_frames.size() / voices);
    size_t got;
    while ((got = backend.take_scope(scope_frames.data(), cap, voices, scope_fm.data())) != 0) {
      /* One lane per voice, FM last */
      for (size_t f = 0; f < got; f++) {
        int16_t * dst = scope_lanes.data() + f * (keep + 1);
        std::copy(scope_frames.begin() + static_cast<long>(f * voices),
                  scope_frames.begin() + static_cast<long>(f * voices + keep), dst);
        dst[keep] = scope_fm[f];
      }
      scope_set.waves.push(scope_lanes.data(), got);
    }
    scope_set.fm_used = backend.fm_used();
  };
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  /* Message to footer while view runs, else on its own line */
  const auto view_message = [&](const char * label, const char * text) -> bool {
    if (!live_view.active()) return false;
    live_view.set_message(std::string(label) + " : " + text);
    return true;
  };
  /* Tab with live view open: every key byte goes to C64 until Tab again */
  bool c64_keys = false;
  KeyDecoder key_decoder;
  std::vector<TermKey> key_events;
  KeyBacklog key_backlog;     /* keys beyond the 32 entry queue, fed as it drains */
  uint64_t keys_dropped_shown = 0;
  /* Feed backlog to keyboard queue; once drained, say so if the cap was hit */
  const auto key_backlog_pump = [&]() {
    key_backlog.pump(machine.keyboard());
    if (key_backlog.size() == 0 && key_backlog.dropped() != keys_dropped_shown) {
      keys_dropped_shown = key_backlog.dropped();
      const std::string msg = std::to_string(keys_dropped_shown) + " dropped, backlog full";
      view_message("keys", msg.c_str());
    }
  };
  /* Apply decoded keys, stop at toggle: later bytes belong to player hotkeys */
  const auto c64_key_events = [&]() {
    for (const TermKey & e : key_events) {
      if (e.kind == TermKey::Toggle) {
        c64_keys = false;
        key_decoder.reset();
        view_message("keys", "player hotkeys");
        return;
      }
      if (e.kind == TermKey::Quit) { g_stop = 1; return; }
      key_backlog.push(e.pos);
      key_backlog_pump();
    }
  };
#else
  const bool status_line = keys && !us_log.timers && !us_log.memstate;
#endif

  /* Require open board of PCB v1.3 or newer for mono/stereo switch */
  bool stereo_key = false;
  if (output == OutputMode::USBSID && !no_device && usb.is_open()) {
    for (const auto & b : usb.manager().Boards()) {
      if (b.pcbversion >= 13) stereo_key = true;
    }
  }

  /* Require SID in socket two of board 1 for swap, -fa pins address and wins
   * Disable while mirroring: both sockets carry same data */
  const bool swap_key = output == OutputMode::USBSID && !no_device && usb.is_open() &&
                        usb.sids_socket_two() > 0 && !force_address &&
                        !usb.mirror().active();

#if defined(US_SCOPE) && US_SCOPE
  const char * scope_key_help = scope_on ? "             o toggle scope,\n" : "";
#else
  const char * scope_key_help = "";
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  const char * pixel_key_help = display_live ?
#if defined(US_KITTY) && US_KITTY
                                "             g text or picture screen,\n"
#endif
                                "             i show or hide info rows,\n" : "";
#else
  const char * pixel_key_help = "";
#endif
  if (keys) {
    printf("  keys     : space pause, n/right p/left change subtune, r restart song,\n"
           "             f fast forward, 1/2/3 toggle mute of a voice, c select sid,\n"
           "%s%s%s%s%s"
           "             s/q/Esc/ctrl-c quit\n",
           scope_key_help, pixel_key_help,
           disks.size() > 1 ? "             d next disk,\n" : "",
           stereo_key ? "             m toggle mono/stereo,\n" : "",
           swap_key ? "             x swap sockets,\n" : "");
  } else {
    printf("  press ctrl-c to stop\n");
  }

  /* Pause silences the chip, a board plays the last latched note otherwise
   * The register file is kept to restore */
  const auto silence = [&]() {
#if US_HAVE_NETDEVICE
    if (output == OutputMode::NetDevice) {
      /* Server holds the last latched state, send volume zero on every chip */
      for (uint8_t c = 0; c < net.sid_count(); c++)
        net.write(static_cast<addr_t>(c * 0x20 + 0x18), 0x00, 4);
      net.send_pending();
      return;
    }
#endif
    if (no_device) return;
#if US_HAVE_RTMIDI
    if (output == OutputMode::ASID) { asid.hush(); return; }
#endif
    /* Board MUTE for the immediate silence, zeroed registers keep it silent after unmute */
    /* physical_reg(): follow -f/-fa to the socket the tune plays on */
    for (data_t r = 0; r <= 0x18; r++) usb.write(machine.sid().physical_reg(r), 0x00, 4);
    usb.flush();
    usb.mute(true);
  };
  const auto restore_registers = [&]() {
#if US_HAVE_NETDEVICE
    if (output == OutputMode::NetDevice) {
      for (uint8_t c = 0; c < net.sid_count(); c++)
        net.write(static_cast<addr_t>(c * 0x20 + 0x18),
                  machine.sid().output_value(static_cast<addr_t>(c * 0x20 + 0x18)), 4);
      net.send_pending();
      return;
    }
#endif
    if (no_device) return;
#if US_HAVE_RTMIDI
    if (output == OutputMode::ASID) {
      asid.reset();
      const uint8_t chips = std::min<uint8_t>(std::max<uint8_t>(sid_config.count, 1), ASID_MAXSID);
      for (uint8_t c = 0; c < chips; c++) {
        for (data_t r = 0; r <= 0x18; r++) {
          const addr_t reg = static_cast<addr_t>(c * 0x20 + r);
          asid.write(reg, machine.sid().output_value(reg), 0);
        }
      }
      asid.flush(); /* SID 1 ahead of FM/OPL: a receiver can wait for it after a long pause */
      asid.restore_fm();
      asid.flush();
      return;
    }
#endif
    /* Unmute first, then restore the registers */
    usb.mute(false);
    for (data_t r = 0; r <= 0x18; r++)
      usb.write(machine.sid().physical_reg(r), machine.sid().output_value(r), 4);
    usb.flush();
  };

  /* Unmute, then restore every tune chip on current socket mapping */
  const auto restore_all_chips = [&]() {
    if (no_device) return;
    usb.mute(false);
    const uint8_t chips = (sid_config.count == 0) ? 1 : sid_config.count;
    for (uint8_t c = 0; c < chips; c++) {
      const addr_t base = static_cast<addr_t>(c * 0x20);
      for (data_t r = 0; r <= 0x18; r++) {
        const addr_t phys = machine.sid().physical_reg(static_cast<addr_t>(base + r));
        if (phys == kSidNotMapped) continue;
        usb.write(phys, machine.sid().output_value(static_cast<addr_t>(base + r)), 4);
      }
    }
    usb.flush();
  };

  /* Once per frame, a Network SID Device server is its own clock (net.wait_for_room()), the pacer only keeps the time display */
  const auto pace = [&](uint64_t f) {
#if US_HAVE_NETDEVICE
    if (output == OutputMode::NetDevice) { net.wait_for_room(g_stop); return; }
#endif
    if (output == OutputMode::USBSID) pacer.shift(usb.pace_shift_us());
    pacer.wait_for_frame(f);
  };

  bool paused = false;
  bool fast = false;
  uint64_t frame = 0;          /* monotonic: the pacer and -t depend on it */
  uint64_t song_frame0 = 0;    /* where the current song started, for the clock */
#if US_HAVE_RTMIDI
  int asid_mult_sent = 1;      /* speed multiplier in the last ASID environment message */
#endif
  uint64_t status_at = 0;
  uint8_t mute_chip = 1;       /* which SID the digit keys address */

  /* Clock shown to the user
   * A Network SID Device runs ahead in bursts, show wall time since the last anchor
   * clamped to the emulated time, never going back */
  using disp_clock = std::chrono::steady_clock;
  disp_clock::time_point disp_t0 = disp_clock::now();
  disp_clock::time_point disp_status_next = disp_t0; /* following status print */
  uint64_t disp_base = 0;      /* frames shown at the anchor */
  uint64_t disp_last = 0;      /* last frames shown, frozen while paused */
  const auto disp_anchor = [&](uint64_t shown) {
    disp_base = shown;
    disp_last = shown;
    disp_t0 = disp_clock::now();
    disp_status_next = disp_t0;
  };
  const auto disp_frames = [&]() -> uint64_t {
    const uint64_t emu = frame - song_frame0;
    if (output != OutputMode::NetDevice) return emu;
    if (paused) return disp_last;
    if (fast) { disp_last = emu; return emu; }
    const double secs =
      std::chrono::duration<double>(disp_clock::now() - disp_t0).count();
    uint64_t v = disp_base + static_cast<uint64_t>(secs * pacer.frame_rate());
    if (v > emu) v = emu;
    if (v < disp_last) v = disp_last;
    disp_last = v;
    return v;
  };

  /* New song (n, p or r): clock, display anchor and pacer restart, pause is lifted
   * Not while seeking, the fast-forward exit restores the chip */
  const auto song_started = [&]() {
    mirror_apply();
    song_frame0 = frame;
    disp_anchor(0);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    logo_info();
#endif
    if (!no_device) pacer.rebase(frame);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    else if (display_pace) pacer.rebase(frame);
#endif
    if (paused) {
      paused = false;
      player.pause(false);
      if (!fast) restore_registers();
    }
  };

  /* Status cadence: wall time for a Network SID Device, every 5 emulated frames otherwise */
  const auto status_due = [&]() -> bool {
    if (output == OutputMode::NetDevice) return disp_clock::now() >= disp_status_next;
    return (frame - status_at) >= 5;
  };
  /* Key notes under --scope without --display stay on the status line: a new line would scroll the
   * terminal and leave the overlay rows behind. The status print waits a moment so the note can be read */
  disp_clock::time_point note_hold_until = disp_clock::time_point();
  const auto note_held = [&]() -> bool { return disp_clock::now() < note_hold_until; };
  const auto key_note = [&](const char * label, const char * text) {
#if defined(US_SCOPE) && US_SCOPE
    if (scope_overlay.active()) {
      printf("\r  %-9s: %s\033[K", label, text);
      fflush(stdout);
      note_hold_until = disp_clock::now() + std::chrono::milliseconds(1500);
      return;
    }
#endif
    printf("\r  %-9s: %s\033[K\n", label, text);
  };
  const auto print_status = [&]() {
    if (note_held()) return;
    status_at = frame;
    disp_status_next = disp_clock::now() + std::chrono::milliseconds(100);
    /* Song length beside the clock when the database knows it */
    const uint32_t song_ms = song_length_ms(lengths, player.tune(), player.song(), use_songlengths);
    char total[24] = { 0 };
    if (song_ms > 0) {
      snprintf(total, sizeof(total), " / %u:%02u.%u",
               song_ms / 60000u, (song_ms / 1000u) % 60u, (song_ms / 100u) % 10u);
    }
    /* Voice number when on, dash when muted, only shown once something is muted */
    const uint8_t mask = machine.sid().voice_mute(mute_chip);
    char voices[24] = { 0 };
    const uint8_t sids = (sid_config.count == 0) ? 1 : sid_config.count;
    if (mask != 0 || sids > 1) {
      snprintf(voices, sizeof(voices), "  sid %u %c%c%c", mute_chip,
               (mask & 1) ? '-' : '1', (mask & 2) ? '-' : '2',
               (mask & 4) ? '-' : '3');
    }
    printf("\r  %s  %s%s  song %u/%u%s  %llu frames\033[K",
           fast ? ">> seeking" : (paused ? "||" : " >"),
           play_time(disp_frames(), pacer.frame_rate()), total,
           player.song(), player.songs(), voices,
           static_cast<unsigned long long>(frame));
    fflush(stdout);
  };

  /* -t counts absolute frames, a Network SID Device queues audio, there the limit is the shown time to let the tail play out */
  const auto limit_reached = [&]() -> bool {
    if (frame_limit == 0) return false;
    if (output == OutputMode::NetDevice) return song_frame0 + disp_frames() >= frame_limit;
    return frame >= frame_limit;
  };

  bool net_lost = false; /* the Network SID Device went away: exit status 1 */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  TypeFeeder type_feeder(type_unescape(type_text));
  bool expect_hit = false;
  bool display_at_done = false;
  bool display_dump_failed = false;  /* dump file not written: exit status 1 */
#endif
  bool audio_wall = false;    /* audio device stalled: paced on the wall clock */
  uint64_t audio_dropped = 0; /* samples dropped while the device stalled */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY && US_HAVE_RTMIDI
  /* --midi-in: Datel MIDI cartridge on IO1, fed from host port; queue outlives port, ACIA dies first */
  MidiRxQueue midi_queue;
  MidiIn midi_in;
  std::unique_ptr<MC68B50> midi_acia;
  uint64_t midi_dropped_shown = 0;
  if (midi_in_port >= 0) {
    midi_acia.reset(new MC68B50(machine.bus()));
    midi_acia->set_rx_queue(&midi_queue);
    machine.mmu().attach_io1(midi_acia.get());
    if (!midi_in.open(midi_in_port, midi_queue)) {
      printf("  midi     : cannot open input port %d\n", midi_in_port);
      return 1;
    }
    printf("  midi     : in %s\n", midi_in.name().c_str());
    for (uint8_t c = 0; c < kMaxSids; c++) {
      if ((sid_config.base[c] & 0xff00) == 0xde00)
        printf("  midi     : SID at $%04x is behind ACIA on IO1\n", sid_config.base[c]);
    }
    if (display_pace && !display_live) pacer.rebase(frame);
  }
#endif
  /* Virtual drive for D64 disks: serves device 8 via KERNAL file vectors, IO1 keeps MIDI ACIA */
  std::unique_ptr<VirtualDrive> drive;
  std::unique_ptr<Drive1541> drive1541;
  size_t disk_at = 0;
  const auto mount = [&](size_t index) {
    const D64Image & d = *disks[index];
    if (drive1541) { drive1541->swap(&d); disk_at = index; return; }
    drive->set_disk(d.files().data(), d.files().size(), d.name(), d.id(), static_cast<int>(d.free_blocks()));
    disk_at = index;
  };
  if (drive_1541) {
    /* Own 6502 and DOS, wired to CIA2 by the bus clock */
    drive1541.reset(new Drive1541(machine.cia2(), machine.vic().timing().clock_hz));
    drive1541->load_rom(drive_rom_bytes.data(), drive_rom_bytes.size());
    drive1541->insert(disks[0].get());
    /* DOS needs about a second to start, the C64 boots in the same time */
    drive1541->warm_up(2000000);
    machine.bus().attach_extra(drive1541.get());
  } else if (!disks.empty()) {
    const D64Image & first = *disks[0];
    drive.reset(new VirtualDrive(machine.ram(), machine.mmu().io1(), first.files().data(), first.files().size(),
                                 first.name(), first.id()));
    mount(0);
    machine.mmu().attach_io1(drive.get());
    /* Boot is over: vectors are set. Programs read the device they came from in $BA */
    drive->install();
    machine.ram().dma_write(0x00ba, 8);
  }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (display_live) {
    /* Load and prints since pacer.start() do not count as late */
    if (display_pace) pacer.rebase(frame);
    if (!live_view.open()) printf("  display  : cannot open live view\n");
  }
#endif
#if defined(US_SCOPE) && US_SCOPE
  if (scope_overlay.open()) {
    printf("  scope    : over the right columns, o toggles\n");
    /* As tall as the player text: banner to here, plus the status line under it */
    scope_overlay.set_height(g_player_lines + 1);
    /* Panel ends on the row the status line is printed on, beside the text above it */
    scope_overlay.anchor();
  }
  else if (scope_on && !display_live) printf("  scope    : no terminal, scope off\n");
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY && US_HAVE_RTMIDI
  if (midi_acia) view_message("midi", ("in " + midi_in.name()).c_str());
#endif
  while (!g_stop && !limit_reached()) {
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    if (keys && c64_keys) {
      /* Drain bytes; Esc without follow up for one loop pass is RUN/STOP */
      bool got = false;
      int b;
      while (c64_keys && !g_stop && (b = console_byte()) != kNoKey) {
        got = true;
        key_events.clear();
        key_decoder.feed(static_cast<uint8_t>(b), key_events);
        c64_key_events();
      }
      if (c64_keys && !got && key_decoder.pending()) {
        key_events.clear();
        key_decoder.flush(key_events);
        c64_key_events();
      }
    } else
#endif
    if (keys) {
      const int k = console_key();
      switch (k) {
        case ' ':
          disp_frames(); /* freeze or resume from what is shown at the moment */
          paused = !paused;
          if (!paused) disp_anchor(disp_last);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
          if (!paused && display_pace) pacer.rebase(frame);
#endif
          player.pause(paused);
          if (paused) silence(); else restore_registers();
          break;
        /* The player wraps and re-initialises, restart_song() is the absolute form and refuses an out of range number */
        case 'n': case kKeyRight:
        case 'p': case kKeyLeft: {
          if (player.songs() <= 1) break;
          const uint16_t before = player.song();
          if (k == 'n' || k == kKeyRight) player.next_subtune();
          else                            player.previous_subtune();
          if (player.song() != before) song_started();
          break;
        }
        /* Next disk, round robin: open files close, directory is of other disk */
        case 'd':
          if ((drive || drive1541) && disks.size() > 1) {
            mount((disk_at + 1) % disks.size());
            char text[80];
            snprintf(text, sizeof(text), "%zu of %zu %s", disk_at + 1, disks.size(), shown(disks[disk_at]->name()).c_str());
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
            if (!view_message("disk", text))
#endif
              key_note("disk", text);
          }
          break;
        /* Restart the current song, also works on a single song tune */
        case 'r':
          if (player.restart_song(player.song())) song_started();
          break;
        case 'f':
          /* Fast forward is a seek, the board sits out every write gap
           * No pacing, writes thrown away, chip silenced and restored from the register file after
           * Pacer re-anchored at the end of the seek */
          fast = !fast;
          if (fast) {
            silence();
            machine.set_sid_backend(ff_null);
          } else {
            disp_anchor(frame - song_frame0);
            if (active_backend != nullptr) {
              machine.set_sid_backend(*active_backend);
              pacer.rebase(frame);
              restore_registers();
#if defined(US_SCOPE) && US_SCOPE
              /* Shadow saw nothing during seek, restart its clock */
              if (scope_fan) scope_fan->anchor();
#endif
            }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
            else if (display_pace) pacer.rebase(frame);
#endif
          }
          break;
        /* Mute a voice of the selected chip, digits address a voice, c moves between chips */
        case '1': case '2': case '3': {
          const uint8_t voice = static_cast<uint8_t>(k - '0');
          const bool now = (machine.sid().voice_mute(mute_chip) &
                            (1u << (voice - 1))) != 0;
          machine.sid().set_voice_mute(mute_chip, voice, !now);
          break;
        }
        case 'c': {
          const uint8_t count = (sid_config.count == 0) ? 1 : sid_config.count;
          mute_chip = static_cast<uint8_t>((mute_chip % count) + 1);
          break;
        }
        /* Set all v1.3+ boards opposite to first readable one
         * Read state back, locked board ignores request */
        case 'm': {
          if (!stereo_key) break;
          int ref = -1;
          const auto & boards = usb.manager().Boards();
          for (size_t b = 0; b < boards.size() && ref < 0; b++) {
            if (boards[b].pcbversion >= 13 && usb.manager().GetStereo(static_cast<int>(b)) >= 0)
              ref = static_cast<int>(b);
          }
          const int before = (ref >= 0) ? usb.manager().GetStereo(ref) : -1;
          const char * msg;
          if (before < 0) {
            msg = "switch unavailable";
          } else {
            const int want = before ? 0 : 1;
            usb.manager().SetStereoAll(want);
            const int after = usb.manager().GetStereo(ref);
            if (after < 0) {
              msg = "switch unavailable";
            } else if (after != before) {
              msg = after ? "stereo" : "mono";
            } else {
              /* Same state read back: locked, or firmware that always answers mono (before
               * v0.9.0-20261118), only the lock flag in the config tells them apart */
              USBSID_NS::USBSID_Class * dev = usb.manager().Board(ref);
              const int lock = dev ? dev->USBSID_GetAudioLock() : -1;
              if (lock == 1)      msg = "switch locked";
              else if (lock == 0) msg = want ? "stereo requested, state not confirmed by firmware"
                                             : "mono requested, state not confirmed by firmware";
              else                msg = "switch unavailable";
            }
          }
          /* Overwrite status line, later status print repaints it */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
          if (!view_message("audio", msg))
#endif
          key_note("audio", msg);
          break;
        }
        /* Toggle -f live: silence, flip mapping, restore all chips */
        case 'x': {
          if (!swap_key || paused || fast) break;
          silence();
          SidConfig & cfg = machine.sid().config();
          cfg.force_socket_two = !cfg.force_socket_two;
          restore_all_chips();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
          if (!view_message("socket", cfg.force_socket_two ? "two" : "one"))
#endif
          key_note("socket", cfg.force_socket_two ? "two" : "one");
          break;
        }
#if defined(US_SCOPE) && US_SCOPE
        case 'o':
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
          if (scope_on && live_view.active()) {
            view_message("scope", live_view.toggle_scope() ? "on" : "off");
          } else
#endif
          if (scope_overlay.active()) {
            key_note("scope", scope_overlay.toggle() ? "on" : "off");
          }
          break;
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#if defined(US_KITTY) && US_KITTY
        case 'g':
          if (live_view.active()) {
            const bool picture = live_view.toggle_pixels();
            view_message("screen", !live_view.kitty() ? "picture needs a kitty graphics terminal, text shown"
                                   : !picture ? "text"
                                   : live_view.picture_fits() ? "picture"
                                   : "picture needs more columns, text shown");
          }
          break;
#endif
        case 'i':
          if (live_view.active()) live_view.toggle_footer();
          break;
#endif
        case 's': g_stop = 1; break;
        case 'q': case 27: g_stop = 1; break;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
        case '\t':
          if (!live_view.active()) break;
          c64_keys = true;
          key_decoder.reset();
          view_message("keys", "c64 keyboard, Tab returns");
          break;
#endif
        default: break;
      }
    }

    if (paused) {
      /* Sleep, there is no pacer without a device */
      if (!no_device && output != OutputMode::NetDevice) pacer.wait_for_frame(frame);
      else std::this_thread::sleep_for(std::chrono::milliseconds(10));
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      if (display_live) {
        ViewInfo info;
        info.frame = frame;
        info.state = "||";
        info.late = display_late;
        info.keys = c64_keys ? "c64" : "player";
        info.keys_queued = key_backlog.size();
        info.keys_dropped = key_backlog.dropped();
        live_view.draw(machine, info);
      }
#endif
#if defined(US_SCOPE) && US_SCOPE
      scope_overlay.draw();
#endif
      if (status_line && !note_held()) {
        const uint64_t shown = disp_frames();
        const uint32_t song_ms = song_length_ms(lengths, player.tune(), player.song(), use_songlengths);
        if (song_ms > 0) {
          printf("\r  ||  %s / %u:%02u.%u  song %u/%u\033[K",
                 play_time(shown, pacer.frame_rate()),
                 song_ms / 60000u, (song_ms / 1000u) % 60u, (song_ms / 100u) % 10u,
                 player.song(), player.songs());
        } else {
          printf("\r  ||  %s  song %u/%u\033[K",
                 play_time(shown, pacer.frame_rate()),
                 player.song(), player.songs());
        }
        fflush(stdout);
      }
      continue;
    }

    player.run_frame();
    ++frame;

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY && US_HAVE_RTMIDI
    /* Frame boundary drain for IRQ driven programs, poll loops pull on $de06 reads */
    if (midi_acia) {
      midi_acia->emulate();
      if ((frame % 25) == 0 && midi_queue.dropped() != midi_dropped_shown) {
        midi_dropped_shown = midi_queue.dropped();
        const std::string msg = std::to_string(midi_dropped_shown) + " dropped, queue full";
        if (!view_message("midi", msg.c_str()))
          key_note("midi", msg.c_str());
      }
    }
#endif

#if US_HAVE_RTMIDI
    /* Init sets the CIA timer, play rate is read from CIA1 over the first frames, environment message is only resent on a multiplier change */
    if (output == OutputMode::ASID && is_sid && frame - song_frame0 <= 8) {
      const int mult = asid_speed_multiplier(
        player.tune().song_uses_cia(player.song()),
        machine.cia1().latch_a(),
        vic_cycles_per_frame(machine.video_model()));
      if (mult != asid_mult_sent) {
        asid.sendSIDEnvironment(vic_is_pal(machine.video_model()), mult);
        asid_mult_sent = mult;
      }
    }
#endif

#if defined(US_SCOPE) && US_SCOPE
    /* Muted copy: clock to end of frame, drop its audio, keep its voices */
    if (scope_fan) {
      scope_fan->catch_up();
      size_t shadow_frames;
      while ((shadow_frames = scope_shadow.take(scope_audio.data(), scope_audio.size())) != 0) {
        scope_set.mix.push(scope_audio.data(), shadow_frames);
      }
      scope_feed(scope_shadow);
    }
#endif

    /* Push synthesised audio to the device or file, a full ring means wait, never drop audio */
    if (soft_active) {
      /* take() counts audio frames (mono 1, stereo 2 samples)
       * wav.write()/audio.push() want interleaved samples, convert with channels() */
      const size_t ch = soft.channels();
      size_t frames_got;
      while ((frames_got = soft.take(soft_buf.data(), soft_buf.size() / ch)) != 0) {
        const size_t n = frames_got * ch;
#if defined(US_SCOPE) && US_SCOPE
        if (scope_on) scope_set.mix.push(soft_buf.data(), frames_got);
#endif
        if (output == OutputMode::Wav) {
          wav.write(soft_buf.data(), n);
        } else {
          size_t at = 0;
          while (at < n) {
            const size_t put = audio.push(soft_buf.data() + at, n - at);
            at += put;
            if (put == 0) {
              /* Stalled device never drains, drop the rest of the frame and pace on the wall clock */
              if (audio.stalled()) { audio_dropped += n - at; break; }
              /* Ring full, sleep a fraction of the buffer */
              std::this_thread::sleep_for(std::chrono::milliseconds(2));
              if (g_stop) break;
            }
          }
        }
        if (g_stop) break;
      }
    }

    if (drive) drive->refresh();
#if defined(US_SCOPE) && US_SCOPE
    if (scope_on && soft_active) scope_feed(soft);
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /* Queue --type keys as queue frees up, dump at --display-at, check --expect after typing */
    type_feeder.feed(machine.keyboard());
    key_backlog_pump();
    if (display_at > 0 && frame == static_cast<uint64_t>(display_at)) {
      if (status_line) printf("\n");
      if (!display_dump(machine, display_dump_path, display_ansi, display_ascii)) {
        display_dump_failed = true;
        if (!view_message("display", "cannot write --display-dump file"))
          fprintf(stderr, "  display  : cannot write %s\n", display_dump_path);
      }
      display_at_done = true;
    }
    if (expect_text != nullptr && type_feeder.done() && !player.typing() &&
        screen_contains(machine, expect_text)) {
      expect_hit = true;
      break;
    }
    if (display_live) {
      ViewInfo info;
      info.frame = frame;
      info.state = fast ? ">>" : " >";
      info.late = display_late;
      info.keys = c64_keys ? "c64" : "player";
      info.keys_queued = key_backlog.size();
      info.keys_dropped = key_backlog.dropped();
      live_view.draw(machine, info);
    }
#endif
#if defined(US_SCOPE) && US_SCOPE
    scope_overlay.draw();
#endif

    if (status_line && status_due()) print_status();

    if (US_UNLIKELY(us_log.timers)) {
      printf("[TIM] frame %llu raster %u  cia1 a:%04x b:%04x icr:%02x  "
             "cia2 a:%04x b:%04x icr:%02x\n",
             static_cast<unsigned long long>(frame), machine.vic().raster(),
             machine.cia1().counter_a(), machine.cia1().counter_b(),
             machine.cia1().icr(),
             machine.cia2().counter_a(), machine.cia2().counter_b(),
             machine.cia2().icr());
    }
    if (US_UNLIKELY(us_log.memstate)) {
      printf("[MEM] ");
      for (data_t r = 0; r <= 0x18; r++) printf("%02x", machine.sid().peek(r));
      printf("\n");
    }

    /* Song end from the database when no -t was given, a tune with more songs moves on to the following one */
    if (use_songlengths && frame_limit == 0) {
      const uint32_t ms = song_length_ms(lengths, player.tune(), player.song(), use_songlengths);
      if (ms > 0) {
        const double played_ms =
          1000.0 * static_cast<double>(frame - song_frame0) / pacer.frame_rate();
        /* Last song ends on the shown time for a Network SID Device, lets the queued tail play out */
        const double shown_ms =
          1000.0 * static_cast<double>(disp_frames()) / pacer.frame_rate();
        const bool more = !single && player.song() < player.songs();
        const bool over = (!more && output == OutputMode::NetDevice)
          ? shown_ms >= static_cast<double>(ms)
          : played_ms >= static_cast<double>(ms);
        if (over) {
          if (more) {
            player.next_subtune();
            mirror_apply();
            song_frame0 = frame;
            disp_anchor(0);
            if (!no_device) pacer.rebase(frame);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
            else if (display_pace) pacer.rebase(frame);
#endif
          } else {
            if (status_line) print_status();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
            live_view.close(); /* message belongs on main screen */
#endif
            printf("\r  done     %s, %s        \n",
                   play_time(disp_frames(), pacer.frame_rate()),
                   single ? "the song has played out" : "the last song has played out");
            break;
          }
        }
      }
    }

    /* Not while seeking */
    if (!no_device && !fast) pace(frame);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /* Pacer directly, pace() would take network server branch */
    else if (display_pace && !fast) pacer.wait_for_frame(frame);
    if (display_live && !fast && (display_pace || !no_device) && pacer.lag_us() > 0)
      ++display_late;
#endif

    /* Stalled audio device holds nothing back, pace on the wall clock while stalled */
    if (output == OutputMode::Audio && !fast) {
      const bool stalled = audio.stalled();
      if (stalled && !audio_wall) pacer.rebase(frame);
      audio_wall = stalled;
      if (stalled) pacer.wait_for_frame(frame);
    }

#if US_HAVE_NETDEVICE
    /* Dead server is noticed by the backend and writes are dropped, exit when it is gone, no reconnect */
    if (output == OutputMode::NetDevice && !net.is_connected()) {
      if (status_line) printf("\n");
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      live_view.close(); /* message belongs on main screen */
#endif
      printf("  device   : connection to %s:%d lost\n", net_host, net_port);
      net_lost = true;
      break;
    }
#endif
  }

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  live_view.close();
#endif
#if defined(US_SCOPE) && US_SCOPE
  scope_overlay.close();
#endif
  player.stop();
  if (status_line) print_status(); /* last status shows the final shown time */
  if (drive) {
    printf("\n  disk     : %u file calls to device 8%s", drive->calls(),
           (drive->calls() == 0 && disks[0]->files().size() > 1) ? ", this program does not load through the KERNAL (fastloader?)" : "");
  }
  printf("\n  stopped after %llu frames\n",
         static_cast<unsigned long long>(frame));
  if (vsp_bug) {
    const VicVspBug::Counts & vsp = machine.vic().vsp_bug().counts();
    printf("  vsp bug  : %u VSPs, %u of them hit RAM, %u bytes changed\n", static_cast<unsigned>(vsp.triggers),
           static_cast<unsigned>(vsp.hits), static_cast<unsigned>(vsp.bytes));
  }

  /* Chips are summed without headroom, N chips can reach N times full scale and clip
   * Underrun is silence from an emulation that did not keep up */
  if (soft_active) {
    printf("  audio    : %llu samples",
           static_cast<unsigned long long>(soft.samples()));
    if (soft.clipped() > 0) {
      printf(", %llu clipped", static_cast<unsigned long long>(soft.clipped()));
    }
    if (output == OutputMode::Audio && audio.underruns() > 0) {
      printf(", %llu underrun", static_cast<unsigned long long>(audio.underruns()));
    }
    if (output == OutputMode::Audio && audio_dropped > 0) {
      printf(", %llu dropped (device stalled)",
             static_cast<unsigned long long>(audio_dropped));
    }
    printf("\n");
  }

  if (trace != nullptr) {
    FILE * out = fopen(trace_path, "w");
    if (out != nullptr) {
      trace->set_clock_hz(machine.vic().timing().clock_hz);
      trace->dump(out);
      fclose(out);
      printf("  trace    : %zu events written to %s%s\n", trace->count(),
             trace_path, trace->dropped() ? " (buffer overflowed)" : "");
    } else {
      printf("  cannot write %s\n", trace_path);
    }
    delete trace;
  }

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY && US_HAVE_RTMIDI
  if (midi_acia) {
    printf("  midi     : %llu bytes in, %llu dropped, %zu unread\n",
           static_cast<unsigned long long>(midi_queue.received()),
           static_cast<unsigned long long>(midi_queue.dropped()), midi_queue.size());
  }
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (type_feeder.skipped() > 0)
    printf("  type     : %zu characters without C64 key skipped\n", type_feeder.skipped());
  if (expect_text != nullptr) {
    if (expect_hit) printf("  expect   : \"%s\" seen at frame %llu\n", expect_text,
                           static_cast<unsigned long long>(frame));
    else            printf("  expect   : \"%s\" not seen\n", expect_text);
  }
  if (display_dump_path != nullptr) {
    if (display_at > 0 && !display_at_done) {
      fprintf(stderr, "  display  : frame %lld not reached, no dump\n", display_at);
    } else if (display_at == 0 && !display_dump(machine, display_dump_path, display_ansi, display_ascii)) {
      display_dump_failed = true;
      fprintf(stderr, "  display  : cannot write %s\n", display_dump_path);
    }
  }
#endif

  usb.close();
#if US_HAVE_RTMIDI
  asid.asid_close();
#endif
#if US_HAVE_NETDEVICE
  net.disconnect();
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (expect_text != nullptr && !expect_hit) return 1;
  if (display_dump_failed) return 1;
#endif
  return net_lost ? 1 : 0;
}

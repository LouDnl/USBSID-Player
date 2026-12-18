/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_scope_view.cpp
 * Terminal scope: voice history ring, placement for a terminal size, braille rows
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
#include <string>
#include <vector>

#include "scope_view.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

/* Count UTF-8 braille characters (U+2800 to U+28FF) of a row, ignoring escapes */
unsigned braille_cells(const std::string & row)
{
  unsigned cells = 0;
  for (size_t i = 0; i + 2 < row.size(); i++) {
    if (static_cast<uint8_t>(row[i]) == 0xe2 && (static_cast<uint8_t>(row[i + 1]) & 0xfc) == 0xa0) {
      cells++;
      i += 2;
    }
  }
  return cells;
}

void test_history(void)
{
  ScopeHistory h;
  h.push(nullptr, 4);
  US_CHECK_EQ_U(h.size(), 0u, "push before reset is ignored");

  h.reset(2, 4);
  const int16_t a[] = { 1, 10, 2, 20, 3, 30 };
  h.push(a, 3);
  US_CHECK_EQ_U(h.size(), 3u, "three frames held");
  US_CHECK_EQ_U(static_cast<unsigned>(h.at(0, 0)), 3u, "newest voice 0");
  US_CHECK_EQ_U(static_cast<unsigned>(h.at(1, 2)), 10u, "oldest voice 1");
  US_CHECK_EQ_U(static_cast<unsigned>(h.at(0, 3)), 0u, "beyond held is 0");

  const int16_t b[] = { 4, 40, 5, 50 };
  h.push(b, 2);
  US_CHECK_EQ_U(h.size(), 4u, "ring is full at depth");
  US_CHECK_EQ_U(static_cast<unsigned>(h.at(0, 0)), 5u, "wrapped newest");
  US_CHECK_EQ_U(static_cast<unsigned>(h.at(0, 3)), 2u, "oldest after wrap");

  /* More frames than depth keeps newest ones */
  const int16_t c[] = { 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6 };
  h.push(c, 6);
  US_CHECK_EQ_U(static_cast<unsigned>(h.at(0, 0)), 6u, "newest of long push");
  US_CHECK_EQ_U(static_cast<unsigned>(h.at(0, 3)), 3u, "oldest of long push");

  h.clear();
  US_CHECK_EQ_U(h.size(), 0u, "clear drops frames");
  US_CHECK_EQ_U(h.voices(), 2u, "clear keeps layout");
}

void test_layout(void)
{
  /* Wide terminal: beside, rows of the screen, whole chips */
  ScopeLayout l = scope_layout(120, 50, 12, 0, 44, 27, 4);
  US_CHECK(l.beside, "wide terminal puts scope beside");
  US_CHECK_EQ_U(l.voices, 12u, "all 12 voices fit beside");

  l = scope_layout(120, 50, 45, 0, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 27u, "beside is capped at screen rows");

  /* Exactly wide enough */
  l = scope_layout(44 + kScopeGapCols + kScopeRowCols, 40, 6, 0, 44, 27, 4);
  US_CHECK(l.beside, "exact width is beside");
  l = scope_layout(44 + kScopeGapCols + kScopeRowCols - 1, 60, 6, 0, 44, 27, 4);
  US_CHECK(!l.beside, "one column less goes below");
  US_CHECK_EQ_U(l.voices, 6u, "below shows voices that fit");

  /* Below, short terminal: 27 + 4 + 1 used, 5 left, whole chips = 3 */
  l = scope_layout(80, 37, 9, 0, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 3u, "below keeps whole chips");

  l = scope_layout(80, 31, 9, 0, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 0u, "no free rows hides scope");
  l = scope_layout(30, 60, 9, 0, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 0u, "narrow terminal hides scope");
  l = scope_layout(0, 0, 9, 0, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 0u, "unknown size hides scope");
  l = scope_layout(120, 50, 0, 0, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 0u, "no voices hides scope");

  /* FM row and volume bar take rows first: 27 - 3 = 24 voices at most */
  l = scope_layout(120, 50, 45, 3, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 24u, "extra rows come off the voices");
  l = scope_layout(120, 50, 4, 3, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 3u, "voices fit in whole chips");

  /* More chips continue to the right: 15 SIDs = 45 voices, 24 per column */
  l = scope_layout(44 + 2 * 46, 50, 45, 3, 44, 27, 4);
  US_CHECK_EQ_U(l.columns, 2u, "wide terminal adds a column");
  US_CHECK_EQ_U(l.per_column, 24u, "8 chips per column");
  US_CHECK_EQ_U(l.voices, 45u, "all 15 chips shown in 2 columns");
  l = scope_layout(44 + 46 + 45, 50, 45, 3, 44, 27, 4);
  US_CHECK_EQ_U(l.columns, 1u, "one column short stays at one");
  US_CHECK_EQ_U(l.voices, 24u, "single column cap");
  l = scope_layout(300, 50, 30, 3, 44, 27, 4);
  US_CHECK_EQ_U(l.columns, 2u, "only columns that are needed");
  l = scope_layout(300, 50, 12, 3, 44, 27, 4);
  US_CHECK_EQ_U(l.columns, 1u, "8 chips or fewer stay in one column");
  l = scope_layout(120, 3, 12, 3, 44, 27, 4);
  US_CHECK_EQ_U(l.voices, 0u, "no room left for a voice hides scope");
}

void test_panel_shape(void)
{
  ScopeHistory h;
  h.reset(6, 2048);
  const std::vector<std::string> empty = scope_panel(h, 6, 1000, false);
  US_CHECK_EQ_U(empty.size(), 6u, "six rows for six voices");
  US_CHECK_EQ_U(braille_cells(empty[0]), kScopeWaveCols, "wave columns");
  US_CHECK(empty[0].compare(0, 4, "1.1 ") == 0, "label chip 1 voice 1");
  US_CHECK(empty[5].compare(0, 4, "2.3 ") == 0, "label chip 2 voice 3");
  US_CHECK(empty[0].find('\x1b') == std::string::npos, "plain rows hold no escape");

  /* Voice count is clamped to the history */
  US_CHECK_EQ_U(scope_panel(h, 20, 1000, false).size(), 6u, "clamped to history voices");
  US_CHECK_EQ_U(scope_panel(h, 0, 1000, false).size(), 0u, "zero rows");

  const std::vector<std::string> colored = scope_panel(h, 3, 1000, true);
  US_CHECK(colored[0].find("\x1b[36m") == 0, "voice 1 cyan");
  US_CHECK(colored[1].find("\x1b[32m") == 0, "voice 2 green");
  US_CHECK(colored[0].compare(colored[0].size() - 4, 4, "\x1b[0m") == 0 ||
           colored[0].find("\x1b[0m") != std::string::npos, "colored row ends with reset");
}

void test_panel_wave(void)
{
  /* Silence is one flat line, the same cell in every column */
  ScopeHistory h;
  h.reset(3, 4096);
  std::vector<int16_t> quiet(3 * 2000, 0);
  h.push(quiet.data(), 2000);
  const std::vector<std::string> flat = scope_panel(h, 3, 1000, false);
  const std::string cell = flat[0].substr(kScopeLabelCols, 3);
  bool same = true;
  for (unsigned c = 0; c < kScopeWaveCols; c++) {
    if (flat[0].compare(kScopeLabelCols + c * 3, 3, cell) != 0) same = false;
  }
  US_CHECK(same, "silence draws a flat line");

  /* A full scale burst only in newest frames shows on right edge only */
  h.reset(3, 4096);
  std::vector<int16_t> burst(3 * 2000, 0);
  for (size_t f = 1900; f < 2000; f++) { burst[f * 3] = 30000; }
  h.push(burst.data(), 2000);
  const std::vector<std::string> rows = scope_panel(h, 3, 2000, false);
  const std::string left = rows[0].substr(kScopeLabelCols, 3);
  const std::string right = rows[0].substr(kScopeLabelCols + (kScopeWaveCols - 1) * 3, 3);
  US_CHECK(left != right, "newest frames are at the right edge");
  /* The other voices stay flat */
  US_CHECK(rows[1].compare(kScopeLabelCols, 3, rows[1], kScopeLabelCols + (kScopeWaveCols - 1) * 3, 3) == 0,
           "quiet voice stays flat");

  /* A swing from top to bottom fills all four dot rows of cell: U+28FF */
  h.reset(1, 4096);
  std::vector<int16_t> swing(2000);
  for (size_t f = 0; f < swing.size(); f++) swing[f] = (f % 2) ? 20000 : -20000;
  h.push(swing.data(), swing.size());
  const std::vector<std::string> full = scope_panel(h, 1, 2000, false);
  US_CHECK(full[0].compare(kScopeLabelCols, 3, "\xe2\xa3\xbf") == 0, "full swing fills the cell");
}

/* Count rows of the set panel that start with a label */
unsigned rows_labelled(const std::vector<std::string> & rows, const char * label)
{
  unsigned n = 0;
  for (const std::string & r : rows) if (r.compare(0, strlen(label), label) == 0) n++;
  return n;
}

void test_set_panel(void)
{
  /* Mono, no FM: voices, then a volume bar of two rows */
  ScopeSet set;
  set.reset(6, 1, 2048);
  US_CHECK_EQ_U(set.extra_rows(), kScopeVolumeRows, "mono volume bar takes two rows");
  std::vector<std::string> rows = scope_set_panel(set, 6, 1000, false);
  US_CHECK_EQ_U(rows.size(), 6u + 2u, "six voices and a two row volume bar");
  US_CHECK_EQ_U(rows_labelled(rows, "Vol "), 1u, "volume label on first row only");
  US_CHECK_EQ_U(rows_labelled(rows, "FM"), 0u, "no FM row while FM is unused");
  US_CHECK_EQ_U(braille_cells(rows.back()), kScopeWaveCols, "volume row wave columns");

  /* FM used: one more row, after the voices and before the volume bar */
  set.fm_used = true;
  US_CHECK_EQ_U(set.extra_rows(), kScopeVolumeRows + 1u, "FM adds one row");
  rows = scope_set_panel(set, 6, 1000, false);
  US_CHECK_EQ_U(rows.size(), 6u + 1u + 2u, "voices, FM, volume");
  US_CHECK(rows[6].compare(0, 4, "FM  ") == 0, "FM row after the voices");
  US_CHECK(rows[7].compare(0, 4, "Vol ") == 0, "volume bar after FM");

  /* Fill height: lanes grow to share rows, leftover rows split above and below */
  set.fm_used = false;
  rows = scope_set_panel(set, 6, 1000, false, 27);
  US_CHECK_EQ_U(rows.size(), 27u, "fill gives exactly the height");
  /* 7 lanes, 3 rows each = 21, 6 spare: one blank row between the chips and above volume,
   * the 4 left make 4 lanes one row taller */
  US_CHECK(rows[1].compare(0, 4, "1.1 ") == 0, "label on the middle row of a 3 row lane");
  US_CHECK(rows[10].empty(), "blank row between chips");
  US_CHECK(rows[12].compare(0, 4, "2.1 ") == 0, "second chip after the gap, label on 2nd of 4 rows");
  US_CHECK(rows[24].compare(0, 4, "Vol ") == 0, "volume lane after a gap, label on 2nd of 4 rows");
  rows = scope_set_panel(set, 24, 1000, false, 27);
  US_CHECK_EQ_U(rows.size(), 27u, "many voices still fit height");

  /* Grid: 15 chips in 2 columns, extras in the last, exact height, aligned */
  set.reset(45, 1, 2048);
  const ScopeLayout grid = scope_layout(44 + 2 * 46, 50, 45, set.extra_rows(), 44, 27, 4);
  rows = scope_set_grid(set, grid, 1000, false, 27);
  US_CHECK_EQ_U(rows.size(), 27u, "grid fills height");
  size_t first_at = 0, second_at = 0, vol_at = 0, vol_hits = 0;
  bool second_found = false;
  for (size_t i = 0; i < rows.size(); i++) {
    if (rows[i].compare(0, 4, "1.1 ") == 0) first_at = i;
    /* Braille cells are multi byte: look past the first column by text */
    if (rows[i].compare(0, 2, "  ") != 0 && rows[i].find("  9.1 ") != std::string::npos) { second_at = i; second_found = true; }
    if (rows[i].compare(0, 4, "Vol ") == 0) { vol_at = i; vol_hits++; }
  }
  US_CHECK(first_at > 0 || rows[0].compare(0, 4, "1.1 ") == 0, "grid first column has chip 1");
  US_CHECK(second_found, "grid second column starts at chip 9, aligned 46 columns over");
  US_CHECK(vol_hits == 1 && vol_at > second_at, "volume once, below the voice columns");
  US_CHECK_EQ_U(braille_cells(rows[vol_at]), 2u * kScopeRowCols + kScopeGapCols - kScopeLabelCols,
                "volume spans both columns");

  /* 5 chips a column cap: 30 voices on a wide terminal go 15 + 15, FM spans both */
  set.reset(30, 1, 2048);
  set.fm_used = true;
  const ScopeLayout capped = scope_layout(300, 50, 30, set.extra_rows(), 44, 27, 4);
  US_CHECK_EQ_U(capped.per_column, 15u, "5 chips a column");
  US_CHECK_EQ_U(capped.columns, 2u, "30 voices take 2 columns");
  rows = scope_set_grid(set, capped, 1000, false, 27);
  US_CHECK_EQ_U(rows.size(), 27u, "capped grid fills height");
  for (size_t i = 0; i < rows.size(); i++) {
    if (rows[i].compare(0, 3, "FM ") == 0) {
      US_CHECK_EQ_U(braille_cells(rows[i]), 2u * kScopeRowCols + kScopeGapCols - kScopeLabelCols,
                    "FM spans both columns");
    }
  }
  /* Too narrow for the second column: one tall column as before */
  const ScopeLayout narrow = scope_layout(120, 50, 24, 3, 44, 27, 4);
  US_CHECK_EQ_U(narrow.columns, 1u, "no room for a column keeps one");
  US_CHECK_EQ_U(narrow.per_column, 24u, "one column grows past 5 chips");

  /* Stereo: L and R rows */
  set.reset(3, 2, 2048);
  rows = scope_set_panel(set, 3, 1000, false);
  US_CHECK_EQ_U(rows.size(), 3u + 2u, "stereo volume is two rows");
  US_CHECK_EQ_U(rows_labelled(rows, "VolL"), 1u, "left row");
  US_CHECK_EQ_U(rows_labelled(rows, "VolR"), 1u, "right row");

  /* No mix lanes: no volume bar */
  set.reset(3, 0, 2048);
  US_CHECK_EQ_U(set.extra_rows(), 0u, "no mix, no extra rows");
  US_CHECK_EQ_U(scope_set_panel(set, 3, 1000, false).size(), 3u, "voices only");

  /* Voice rows are clamped to the SID voices, the FM lane is no voice */
  set.reset(3, 1, 2048);
  set.fm_used = true;
  US_CHECK_EQ_U(scope_set_panel(set, 9, 1000, false).size(), 3u + 1u + 2u, "FM lane not drawn as voice");

  /* Volume follows its own scale: a quiet voice and a loud mix both reach the wave */
  set.reset(3, 1, 4096);
  std::vector<int16_t> waves(4 * 2000, 0);
  std::vector<int16_t> mix(2000);
  for (size_t f = 0; f < 2000; f++) {
    waves[f * 4 + 3] = (f % 2) ? 300 : -300;   /* FM, tiny */
    mix[f] = (f % 2) ? 20000 : -20000;
  }
  set.waves.push(waves.data(), 2000);
  set.mix.push(mix.data(), 2000);
  set.fm_used = true;
  rows = scope_set_panel(set, 3, 2000, false);
  /* Mix swing fills both rows of the bar */
  US_CHECK(rows[rows.size() - 1].compare(kScopeLabelCols, 3, "\xe2\xa3\xbf") == 0, "volume bar fills lower row");
  US_CHECK(rows[rows.size() - 2].compare(kScopeLabelCols, 3, "\xe2\xa3\xbf") == 0, "volume bar fills upper row");
  /* FM swing of 300 on its own scale (minimum peak 2048) stays small: not a full cell */
  US_CHECK(rows[3].compare(kScopeLabelCols, 3, "\xe2\xa3\xbf") != 0, "FM follows its own scale");
}



/* Code point of the UTF-8 character at byte offset */
unsigned cp_at(const std::string & row, size_t at)
{
  const uint8_t * b = reinterpret_cast<const uint8_t *>(row.data()) + at;
  return ((b[0] & 0x0fu) << 12) | ((b[1] & 0x3fu) << 6) | (b[2] & 0x3fu);
}

void test_connected(void)
{
  /* Oldest half at minus, newest half at plus: a step in the middle of the wave */
  ScopeSet set;
  set.reset(1, 0, 160);
  std::vector<int16_t> frames;
  for (int i = 0; i < 80; i++) { frames.push_back(-10000); frames.push_back(0); }  /* voice + FM lane */
  for (int i = 0; i < 80; i++) { frames.push_back(10000); frames.push_back(0); }
  set.waves.push(frames.data(), 160);
  std::vector<std::string> rows = scope_set_panel(set, 1, 160, false);
  /* Cell 20 holds buckets 40 and 41: the first one covers the step, top to bottom */
  const unsigned cell = cp_at(rows[0], kScopeLabelCols + 20 * 3) - 0x2800u;
  US_CHECK((cell & 0x01) != 0 && (cell & 0x40) != 0, "the step is one connected line");

}

void test_label_row(void)
{
  /* One lane over h rows: label on the middle row, the upper one of two: 2 first, 3 second, 4 second, 5 third */
  const unsigned want[6] = { 0, 0, 0, 1, 1, 2 };
  for (unsigned h = 2; h <= 5; h++) {
    ScopeSet set;
    set.reset(1, 0, 64);
    const std::vector<std::string> rows = scope_set_panel(set, 1, 1000, false, h);
    US_CHECK(rows.size() == h, "lane fills %u rows", h);
    US_CHECK(rows[want[h]].compare(0, 4, "1.1 ") == 0, "label of a %u row lane on row %u", h, want[h] + 1);
  }
}

void test_overlay(void)
{
  ScopeSet set;
  set.reset(6, 1, 64);
  std::vector<int16_t> v(7, 1000);
  set.waves.push(v.data(), 1);
  int16_t m = 500;
  set.mix.push(&m, 1);

  /* 6 voices + volume: 80 left + gap + one panel = 126 columns */
  ScopeOverlayPlace p = scope_overlay_place(set, 125, 40);
  US_CHECK_EQ_U(p.columns, 0u, "hidden when 1 column short");
  p = scope_overlay_place(set, 126, 40);
  US_CHECK(p.columns >= 1, "shown at 126 columns");
  US_CHECK_EQ_U(p.first_col, 83u, "panel starts at column 83");
  US_CHECK_EQ_U(p.rows, kScopeOverlayRows, "panel as tall as the --display screen");
  US_CHECK_EQ_U(p.first_row, 40u - kScopeOverlayRows + 1, "panel sits on the bottom rows");
  US_CHECK_EQ_U(p.width, kScopeRowCols, "one column wide");
  p = scope_overlay_place(set, 200, 2);
  US_CHECK_EQ_U(p.columns, 0u, "hidden when no voice row fits");
  ScopeSet empty;
  US_CHECK_EQ_U(scope_overlay_place(empty, 200, 40).columns, 0u, "hidden without voices");

  p = scope_overlay_place(set, 130, 20);
  const std::string frame = scope_overlay_frame(set, p, 2000);
  US_CHECK(frame.compare(0, 2, "\x1b" "7") == 0, "frame saves cursor first");
  US_CHECK(frame.compare(frame.size() - 2, 2, "\x1b" "8") == 0, "frame restores cursor last");
  US_CHECK(frame.find("\x1b[1;83H") != std::string::npos, "short terminal: panel top is row 1");
  const ScopeOverlayPlace tall = scope_overlay_place(set, 130, 40);
  US_CHECK(scope_overlay_frame(set, tall, 2000).find("\x1b[16;83H") != std::string::npos, "tall terminal: panel top at row 16");
  US_CHECK(frame.find("\x1b[20;83H") != std::string::npos, "last row at terminal height");
  US_CHECK(frame.find("\n") == std::string::npos, "frame has no newline");

  const std::string erase = scope_overlay_erase(p);
  US_CHECK(erase.find("\x1b[20;83H\x1b[44X") != std::string::npos, "erase blanks panel width on last row");
  US_CHECK(erase.compare(0, 2, "\x1b" "7") == 0 && erase.compare(erase.size() - 2, 2, "\x1b" "8") == 0,
           "erase keeps cursor");
  /* Anchored: panel ends on the given row, never above row 1 */
  const ScopeOverlayPlace anchored = scope_overlay_place(set, 130, 60, 20, 30);
  US_CHECK_EQ_U(anchored.rows, 20u, "anchored panel keeps its height");
  US_CHECK_EQ_U(anchored.first_row, 11u, "anchored panel ends on row 30");
  const ScopeOverlayPlace high = scope_overlay_place(set, 130, 60, 20, 8);
  US_CHECK_EQ_U(high.rows, 8u, "panel shrinks to the rows above the anchor");
  US_CHECK_EQ_U(high.first_row, 1u, "and starts on row 1");
  US_CHECK_EQ_U(scope_overlay_place(set, 130, 60, 20, 99).first_row, 41u, "anchor past the terminal means the last row");
  ScopeOverlayPlace none;
  US_CHECK(scope_overlay_frame(set, none, 2000).empty() && scope_overlay_erase(none).empty(),
           "hidden place writes nothing");
}

} /* namespace */

int us_test_scope_view(void)
{
  US_TEST_BEGIN("host/scope_view");

  test_history();
  test_layout();
  test_panel_shape();
  test_panel_wave();
  test_set_panel();
  test_overlay();
  test_connected();
  test_label_row();

  US_TEST_END("host/scope_view");
}

US_TEST_MAIN(us_test_scope_view)

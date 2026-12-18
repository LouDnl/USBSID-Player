/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * scope_view.cpp
 * Terminal scope for the command line player, see scope_view.h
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

#include "scope_view.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
  #include <io.h>
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <poll.h>
  #include <sys/ioctl.h>
  #include <unistd.h>
#endif

namespace usbsid {

namespace {

/* Braille dot bits, rows 0-3 from the top, left and right column of a cell */
constexpr unsigned kDotLeft[4] = { 0x01, 0x02, 0x04, 0x40 };
constexpr unsigned kDotRight[4] = { 0x08, 0x10, 0x20, 0x80 };

/* Voice colors: 1 cyan, 2 green, 3 yellow */
constexpr const char * kVoiceColor[3] = { "\x1b[36m", "\x1b[32m", "\x1b[33m" };

/* FM magenta, volume white */
constexpr const char * kFmColor = "\x1b[35m";
constexpr const char * kMixColor = "\x1b[37m";

/**
 * @brief Append a code point of the braille block as UTF-8
 */
void append_braille(std::string & out, unsigned mask)
{
  const unsigned cp = 0x2800u + mask;
  out += static_cast<char>(0xe0 | (cp >> 12));
  out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
  out += static_cast<char>(0x80 | (cp & 0x3f));
}

/**
 * @brief Dot row of a value in a trace of dots rows, 0 is the top
 */
unsigned dot_row(int value, int peak, unsigned dots)
{
  /* Map -peak..peak onto 0..dots-1 */
  const long d = static_cast<long>(dots);
  const long scaled = (static_cast<long>(peak) - value) * d / (2L * peak + 1);
  return static_cast<unsigned>(std::min(d - 1, std::max(0L, scaled)));
}

/**
 * @brief Largest absolute value of lanes first..first+count-1 in the window, at least kScopeMinPeak
 */
int lane_peak(const ScopeHistory & history, unsigned first, unsigned count, size_t window)
{
  int peak = kScopeMinPeak;
  const size_t seen = std::min(window, history.size());
  for (unsigned lane = first; lane < first + count; lane++) {
    for (size_t back = 0; back < seen; back++) {
      peak = std::max(peak, std::abs(static_cast<int>(history.at(lane, back))));
    }
  }
  return peak;
}

/**
 * @brief Draw one lane as text_rows rows of braille, label on the first row
 */
void render_lane(std::vector<std::string> & rows, const ScopeHistory & history, unsigned lane,
                 size_t window, int peak, unsigned text_rows, const std::string & name,
                 const char * color, bool ansi, unsigned wave_cols = kScopeWaveCols)
{
  const unsigned buckets = 2u * wave_cols;
  const unsigned dots = 4u * text_rows;
  std::vector<std::string> out(text_rows);
  /* Label sits on the middle row, the upper one of two middle rows: 2 rows 1st, 3 2nd, 4 2nd, 5 3rd */
  const unsigned label_row = (text_rows - 1u) / 2u;

  for (unsigned r = 0; r < text_rows; r++) {
    char label[16];
    snprintf(label, sizeof(label), "%-*s", static_cast<int>(kScopeLabelCols),
             (r == label_row) ? name.c_str() : "");
    if (ansi) out[r] += color;
    out[r] += label;
  }

  /* Last value of the bucket before: each bucket also covers the step from it, so an edge
   * or a slope stays one connected line instead of loose dots */
  int prev_last = 0;
  bool have_prev = false;
  for (unsigned col = 0; col < wave_cols; col++) {
    std::vector<unsigned> mask(text_rows, 0);
    for (unsigned side = 0; side < 2; side++) {
      const unsigned bucket = col * 2u + side;
      /* Bucket 0 is oldest of window, last one holds newest frames */
      const size_t from = window * (buckets - 1u - bucket) / buckets;
      const size_t to = window * (buckets - bucket) / buckets;
      int lo = 0, hi = 0;
      bool any = false;
      for (size_t back = from; back < to && back < history.size(); back++) {
        const int sample = history.at(lane, back);
        if (!any) { lo = hi = sample; any = true; }
        else { lo = std::min(lo, sample); hi = std::max(hi, sample); }
      }
      if (any && have_prev) { lo = std::min(lo, prev_last); hi = std::max(hi, prev_last); }
      else if (!any && have_prev) { lo = hi = prev_last; }
      /* Newest frame of this bucket is where the next one starts from */
      if (from < history.size() && to > from) { prev_last = history.at(lane, from); have_prev = true; }
      /* No frames yet: a flat line at zero */
      const unsigned top = dot_row(hi, peak, dots);
      const unsigned bottom = dot_row(lo, peak, dots);
      for (unsigned y = top; y <= bottom; y++) {
        mask[y / 4u] |= (side == 0) ? kDotLeft[y % 4u] : kDotRight[y % 4u];
      }
    }
    for (unsigned r = 0; r < text_rows; r++) append_braille(out[r], mask[r]);
  }

  for (std::string & line : out) {
    if (ansi) line += "\x1b[0m";
    rows.push_back(std::move(line));
  }
}

} /* namespace */

void ScopeHistory::reset(unsigned voices, size_t depth)
{
  voices_ = voices;
  depth_ = (voices == 0) ? 0 : depth;
  ring_.assign(static_cast<size_t>(voices_) * depth_, 0);
  head_ = 0;
  filled_ = 0;
}

void ScopeHistory::clear(void)
{
  std::fill(ring_.begin(), ring_.end(), static_cast<int16_t>(0));
  head_ = 0;
  filled_ = 0;
}

void ScopeHistory::push(const int16_t * frames, size_t count)
{
  if (voices_ == 0 || depth_ == 0 || frames == nullptr) return;
  /* Only the newest depth_ frames can survive */
  if (count > depth_) {
    frames += (count - depth_) * voices_;
    count = depth_;
  }
  for (size_t i = 0; i < count; i++) {
    std::copy(frames + i * voices_, frames + (i + 1) * voices_,
              ring_.begin() + static_cast<long>(head_ * voices_));
    head_ = (head_ + 1 == depth_) ? 0 : head_ + 1;
  }
  filled_ = std::min(depth_, filled_ + count);
}

int16_t ScopeHistory::at(unsigned voice, size_t back) const
{
  if (voice >= voices_ || back >= filled_) return 0;
  const size_t slot = (head_ + depth_ - 1 - back) % depth_;
  return ring_[slot * voices_ + voice];
}

ScopeLayout scope_layout(unsigned term_cols, unsigned term_rows, unsigned voices,
                         unsigned extra_rows, unsigned screen_cols, unsigned screen_rows,
                         unsigned footer_rows)
{
  ScopeLayout layout;
  if (voices == 0 || term_cols < kScopeRowCols) return layout;

  unsigned fit;
  if (term_cols >= screen_cols + kScopeGapCols + kScopeRowCols) {
    layout.beside = true;
    /* Rows of C64 screen, never more than terminal shows */
    fit = (term_rows == 0) ? screen_rows : std::min(screen_rows, term_rows);
  } else {
    /* One separator row between footer and scope */
    const unsigned used = screen_rows + footer_rows + 1;
    if (term_rows <= used) return layout;
    fit = term_rows - used;
  }
  /* FM row and volume bar come off the bottom, voices take what is left */
  if (fit <= extra_rows) return layout;
  const unsigned budget = fit - extra_rows;
  if (layout.beside && budget >= 3) {
    /* Whole chips per column, more columns while the terminal is wide enough */
    unsigned per = budget - budget % 3;
    const unsigned fit_cols = (term_cols - screen_cols) / (kScopeGapCols + kScopeRowCols);
    /* At most 5 chips (15 voices) a column when the terminal has room for the extra columns */
    const unsigned capped = std::min(per, kScopeMaxColumnVoices);
    if ((voices + capped - 1) / capped <= std::max(1u, fit_cols)) per = capped;
    const unsigned need = (voices + per - 1) / per;
    layout.columns = std::max(1u, std::min(need, fit_cols));
    layout.per_column = per;
    layout.voices = std::min(voices, layout.columns * per);
    if (layout.voices >= 3) layout.voices -= layout.voices % 3;
    return layout;
  }
  fit = std::min(budget, voices);
  if (fit >= 3) fit -= fit % 3;
  layout.voices = fit;
  layout.per_column = fit;
  return layout;
}

std::vector<std::string> scope_panel(const ScopeHistory & history, unsigned voices,
                                     size_t window, bool ansi)
{
  std::vector<std::string> rows;
  voices = std::min(voices, history.voices());
  if (voices == 0) return rows;
  window = std::max<size_t>(window, 2u * kScopeWaveCols);

  /* One scale for all rows to compare levels */
  const int peak = lane_peak(history, 0, voices, window);
  for (unsigned v = 0; v < voices; v++) {
    render_lane(rows, history, v, window, peak, 1,
                std::to_string(v / 3u + 1u) + "." + std::to_string(v % 3u + 1u),
                kVoiceColor[v % 3u], ansi);
  }
  return rows;
}

namespace {

/**
 * @brief Voice rows first..first+count-1, lane k of the block is heights[k] text rows tall
 */
std::vector<std::string> voice_block(const ScopeSet & set, unsigned first, unsigned count,
                                     int peak, const std::vector<unsigned> & heights, unsigned gap,
                                     size_t window, bool ansi)
{
  std::vector<std::string> rows;
  for (unsigned v = first; v < first + count; v++) {
    render_lane(rows, set.waves, v, window, peak, heights[v - first],
                std::to_string(v / 3u + 1u) + "." + std::to_string(v % 3u + 1u),
                kVoiceColor[v % 3u], ansi);
    /* Blank rows between chips */
    if (v % 3u == 2u && v + 1 < first + count) rows.resize(rows.size() + gap);
  }
  return rows;
}

/**
 * @brief FM row and volume bar, wave_cols wide: they span all voice columns
 *
 * heights holds the rows of the FM lane (when used) then the volume lanes
 */
std::vector<std::string> extras_block(const ScopeSet & set, const std::vector<unsigned> & heights,
                                      size_t window, bool ansi, unsigned wave_cols)
{
  std::vector<std::string> rows;
  const bool fm = set.fm_used && set.waves.voices() > set.voices;
  const unsigned mix_lanes = std::min(set.mix.voices(), 2u);
  size_t h = 0;
  if (fm) {
    render_lane(rows, set.waves, set.voices, window,
                lane_peak(set.waves, set.voices, 1, window), heights[h++], "FM", kFmColor, ansi,
                wave_cols);
  }
  if (mix_lanes == 1) {
    render_lane(rows, set.mix, 0, window, lane_peak(set.mix, 0, 1, window),
                heights[h++], "Vol", kMixColor, ansi, wave_cols);
  } else if (mix_lanes == 2) {
    /* Both channels share one scale to show panning */
    const int mix_peak = lane_peak(set.mix, 0, 2, window);
    render_lane(rows, set.mix, 0, window, mix_peak, heights[h++], "VolL", kMixColor, ansi, wave_cols);
    render_lane(rows, set.mix, 1, window, mix_peak, heights[h++], "VolR", kMixColor, ansi, wave_cols);
  }
  return rows;
}

/** @brief Voice columns side by side, blank cells padded so columns stay aligned */
std::vector<std::string> voice_columns(const ScopeSet & set, unsigned voices, unsigned per_col,
                                       unsigned columns, int peak,
                                       const std::vector<unsigned> & heights, unsigned gap,
                                       size_t window, bool ansi)
{
  std::vector<std::vector<std::string>> cols;
  size_t rows = 0;
  for (unsigned c = 0; c < columns; c++) {
    const unsigned first = c * per_col;
    const unsigned count = (c + 1 == columns) ? voices - first : per_col;
    cols.push_back(voice_block(set, first, count, peak, heights, gap, window, ansi));
    rows = std::max(rows, cols.back().size());
  }
  std::vector<std::string> out(rows);
  const std::string col_gap(kScopeGapCols, ' ');
  for (size_t i = 0; i < rows; i++) {
    for (size_t c = 0; c < cols.size(); c++) {
      std::string cell = (i < cols[c].size()) ? cols[c][i] : std::string();
      /* Blank rows keep later columns aligned */
      if (cell.empty() && c + 1 < cols.size()) cell.assign(kScopeRowCols, ' ');
      if (c > 0) out[i] += col_gap;
      out[i] += cell;
    }
  }
  return out;
}

/**
 * @brief Whole panel: voice columns, then FM and volume rows across the full width
 *
 * height 0: one row per lane, mono volume two rows. Else lanes share the height: every lane
 * gets height / lanes rows, one blank row goes between chips and above FM and volume when
 * enough rows are left, the rest makes some lanes one row taller (spread evenly, lanes at the
 * same place in each column match). Result is exactly height rows
 */
std::vector<std::string> build_panel(const ScopeSet & set, unsigned voices, unsigned per_col,
                                     unsigned columns, size_t window, bool ansi, unsigned height)
{
  per_col = std::max(1u, per_col);
  columns = std::max(1u, std::min(columns, (voices + per_col - 1) / std::max(1u, per_col)));
  const int peak = lane_peak(set.waves, 0, voices, window);
  const bool fm = set.fm_used && set.waves.voices() > set.voices;
  const unsigned mix_lanes = std::min(set.mix.voices(), 2u);
  const unsigned tallest = std::min(voices, per_col);
  const unsigned lanes = tallest + (fm ? 1u : 0u) + mix_lanes;
  if (lanes == 0) return std::vector<std::string>();

  /* Rows of each lane: voice slots of a column, then FM, then volume */
  std::vector<unsigned> heights(lanes, 1u);
  if (height == 0 && mix_lanes == 1) heights[lanes - 1] = kScopeVolumeRows;
  unsigned gap = 0;
  const bool has_extras = fm || mix_lanes > 0;
  if (height > 0) {
    const unsigned base = std::max(1u, height / lanes);
    std::fill(heights.begin(), heights.end(), base);
    unsigned spare = (height > base * lanes) ? height - base * lanes : 0;
    const unsigned chips = (tallest + 2u) / 3u;
    const unsigned seps = (chips > 0 ? chips - 1u : 0u) + ((has_extras && tallest > 0) ? 1u : 0u);
    if (seps > 0 && spare >= seps) { gap = 1; spare -= seps; }
    /* Spare rows left: taller lanes, spread evenly */
    for (unsigned i = 0; i < lanes && spare > 0; i++) {
      if ((i + 1) * spare / lanes > i * spare / lanes) heights[i]++;
    }
  }
  const unsigned wave_cols = columns * kScopeRowCols + (columns - 1) * kScopeGapCols - kScopeLabelCols;

  std::vector<std::string> rows;
  for (std::string & r : voice_columns(set, voices, per_col, columns, peak, heights, gap, window, ansi)) {
    rows.push_back(std::move(r));
  }
  if (has_extras && tallest > 0) rows.resize(rows.size() + gap);
  const std::vector<unsigned> extra_heights(heights.begin() + tallest, heights.end());
  for (std::string & r : extras_block(set, extra_heights, window, ansi, wave_cols)) {
    rows.push_back(std::move(r));
  }
  if (height > 0) rows.resize(height);
  return rows;
}

} /* namespace */

std::vector<std::string> scope_set_panel(const ScopeSet & set, unsigned voices,
                                         size_t window, bool ansi, unsigned height)
{
  voices = std::min(voices, set.voices);
  window = std::max<size_t>(window, 2u * kScopeWaveCols);
  return build_panel(set, voices, std::max(1u, voices), 1, window, ansi, height);
}

std::vector<std::string> scope_set_grid(const ScopeSet & set, const ScopeLayout & layout,
                                        size_t window, bool ansi, unsigned height)
{
  const unsigned voices = std::min(layout.voices, set.voices);
  window = std::max<size_t>(window, 2u * kScopeWaveCols);
  return build_panel(set, voices, layout.per_column, layout.columns, window, ansi, height);
}

namespace {

/* Overlay on screen, for the signal handler: blank sequence of the last drawn place */
constexpr size_t kEraseMax = 8192;
char g_overlay_erase[kEraseMax];
volatile sig_atomic_t g_overlay_erase_len = 0;

/* Terminal size, false when unknown */
bool overlay_term_size(unsigned & cols, unsigned & rows)
{
#if defined(_WIN32)
  CONSOLE_SCREEN_BUFFER_INFO info;
  if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) return false;
  cols = static_cast<unsigned>(info.srWindow.Right - info.srWindow.Left + 1);
  rows = static_cast<unsigned>(info.srWindow.Bottom - info.srWindow.Top + 1);
  return true;
#else
  struct winsize ws;
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0 || ws.ws_col == 0 || ws.ws_row == 0) return false;
  cols = ws.ws_col;
  rows = ws.ws_row;
  return true;
#endif
}

void overlay_write(const std::string & bytes)
{
  fwrite(bytes.data(), 1, bytes.size(), stdout);
  fflush(stdout);
}

int64_t overlay_now_us(void)
{
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

bool overlay_same(const ScopeOverlayPlace & a, const ScopeOverlayPlace & b)
{
  return a.columns == b.columns && a.width == b.width && a.rows == b.rows && a.first_row == b.first_row && a.first_col == b.first_col;
}

} /* namespace */

ScopeOverlayPlace scope_overlay_place(const ScopeSet & set, unsigned term_cols, unsigned term_rows,
                                      unsigned height, unsigned bottom)
{
  ScopeOverlayPlace place;
  if (set.voices == 0 || term_rows == 0) return place;
  if (bottom == 0 || bottom > term_rows) bottom = term_rows;
  const unsigned rows = std::min(bottom, height == 0 ? kScopeOverlayRows : height);
  /* Left columns act as the C64 screen of the side by side layout */
  const ScopeLayout layout = scope_layout(term_cols, rows, set.voices, set.extra_rows(),
                                          kScopeOverlayLeftCols, rows, 0);
  if (!layout.beside || layout.voices == 0) return place;
  const unsigned per = std::max(1u, layout.per_column);
  place.columns = std::max(1u, std::min(layout.columns, (layout.voices + per - 1) / per));
  place.width = place.columns * kScopeRowCols + (place.columns - 1) * kScopeGapCols;
  place.rows = rows;
  place.first_row = bottom - rows + 1;
  place.first_col = kScopeOverlayLeftCols + kScopeGapCols + 1;
  place.layout = layout;
  return place;
}

std::string scope_overlay_frame(const ScopeSet & set, const ScopeOverlayPlace & place, size_t window)
{
  std::string out;
  if (place.columns == 0) return out;
  const std::vector<std::string> panel = scope_set_grid(set, place.layout, window, true, place.rows);
  out += "\x1b" "7";  /* save cursor */
  for (size_t i = 0; i < panel.size() && i < place.rows; i++) {
    out += "\x1b[" + std::to_string(place.first_row + i) + ";" + std::to_string(place.first_col) + "H";
    out += panel[i];
    out += "\x1b[0m";
  }
  out += "\x1b" "8";  /* restore cursor */
  return out;
}

std::string scope_overlay_erase(const ScopeOverlayPlace & place)
{
  std::string out;
  if (place.columns == 0) return out;
  out += "\x1b" "7";
  /* ECH blanks width cells and leaves text beyond them alone */
  for (unsigned r = place.first_row; r < place.first_row + place.rows; r++) {
    out += "\x1b[" + std::to_string(r) + ";" + std::to_string(place.first_col) + "H";
    out += "\x1b[" + std::to_string(place.width) + "X";
  }
  out += "\x1b" "8";
  return out;
}

bool ScopeOverlay::terminal_ok(void)
{
#if defined(_WIN32)
  return _isatty(_fileno(stdin)) != 0 && _isatty(_fileno(stdout)) != 0;
#else
  return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
#endif
}

/* Row of the cursor, 1 based, 0 when the terminal does not say */
static unsigned overlay_cursor_row(void)
{
#if defined(_WIN32)
  CONSOLE_SCREEN_BUFFER_INFO info;
  if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) return 0;
  return static_cast<unsigned>(info.dwCursorPosition.Y - info.srWindow.Top + 1);
#else
  /* Device status report: the terminal answers ESC [ row ; col R on stdin */
  const char query[] = "\x1b[6n";
  if (write(STDOUT_FILENO, query, sizeof(query) - 1) != static_cast<ssize_t>(sizeof(query) - 1)) return 0;
  std::string reply;
  const int64_t until = overlay_now_us() + 300000;
  while (overlay_now_us() < until) {
    struct pollfd pfd = { STDIN_FILENO, POLLIN, 0 };
    if (poll(&pfd, 1, 50) <= 0) continue;
    char c;
    if (read(STDIN_FILENO, &c, 1) != 1) continue;
    reply += c;
    if (c == 'R') break;
  }
  unsigned row = 0, col = 0;
  const size_t esc = reply.rfind("\x1b[");
  if (esc == std::string::npos || sscanf(reply.c_str() + esc + 2, "%u;%u", &row, &col) != 2) return 0;
  return row;
#endif
}

void ScopeOverlay::anchor(void)
{
  if (!active_) return;
  unsigned cols = 0, rows = 0;
  const unsigned row = overlay_cursor_row();
  bottom_ = (row > 0 && overlay_term_size(cols, rows) && row <= rows) ? row : 0;
}

bool ScopeOverlay::wide_enough(void)
{
  unsigned cols = 0, rows = 0;
  return overlay_term_size(cols, rows) && cols >= kScopeOverlayLeftCols + kScopeGapCols + kScopeRowCols;
}

bool ScopeOverlay::open(void)
{
  if (set_ == nullptr || !terminal_ok()) return false;
  active_ = true;
  last_us_ = 0;
  return true;
}

void ScopeOverlay::erase_drawn(void)
{
  if (drawn_.columns != 0) overlay_write(scope_overlay_erase(drawn_));
  drawn_ = ScopeOverlayPlace();
  g_overlay_erase_len = 0;
}

bool ScopeOverlay::toggle(void)
{
  if (!active_) return false;
  shown_ = !shown_;
  if (!shown_) erase_drawn();
  else last_us_ = 0;  /* draw on next call */
  return shown_;
}

bool ScopeOverlay::draw(void)
{
  if (!active_ || !shown_ || set_ == nullptr) return false;
  const int64_t now = overlay_now_us();
  if (last_us_ != 0 && now - last_us_ < 1000000 / static_cast<int64_t>(fps_)) return false;
  last_us_ = now;
  unsigned cols = 0, rows = 0;
  if (!overlay_term_size(cols, rows)) return false;
  const ScopeOverlayPlace place = scope_overlay_place(*set_, cols, rows, height_, bottom_);
  /* Resized or too small now: remove what the old size left behind */
  if (drawn_.columns != 0 && !overlay_same(drawn_, place)) erase_drawn();
  if (place.columns == 0) return false;
  std::string bytes = scope_overlay_frame(*set_, place, window_);
  overlay_write(bytes);
  drawn_ = place;
  const std::string erase = scope_overlay_erase(place);
  if (erase.size() < kEraseMax) {
    g_overlay_erase_len = 0;
    std::copy(erase.begin(), erase.end(), g_overlay_erase);
    g_overlay_erase_len = static_cast<sig_atomic_t>(erase.size());
  }
  return true;
}

void ScopeOverlay::close(void)
{
  if (!active_) return;
  erase_drawn();
  active_ = false;
}

void scope_overlay_signal_restore(void)
{
  const sig_atomic_t len = g_overlay_erase_len;
  if (len <= 0) return;
  g_overlay_erase_len = 0;
#if defined(_WIN32)
  _write(1, g_overlay_erase, static_cast<unsigned>(len));
#else
  ssize_t w = write(STDOUT_FILENO, g_overlay_erase, static_cast<size_t>(len));
  (void)w;
#endif
}

} /* namespace usbsid */

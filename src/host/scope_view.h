/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * scope_view.h
 * Terminal scope for the command line player: voice history and braille render
 * No terminal calls and no synthesis code, fed with int16 voice frames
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

#pragma once
#ifndef _US_HOST_SCOPE_VIEW_H_
#define _US_HOST_SCOPE_VIEW_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace usbsid {

/** @brief Wave columns of one scope row, two samples buckets per column */
constexpr unsigned kScopeWaveCols = 40;

/** @brief Label columns before the wave: "1.1 " is chip 1 voice 1 */
constexpr unsigned kScopeLabelCols = 4;

/** @brief Visible width of one scope row */
constexpr unsigned kScopeRowCols = kScopeLabelCols + kScopeWaveCols;

/** @brief Columns between C64 screen and scope when side by side */
constexpr unsigned kScopeGapCols = 2;

/** @brief Text rows of the volume bar: one tall trace, or L and R of one row each */
constexpr unsigned kScopeVolumeRows = 2;

/** @brief Voices in one column of the side by side layout: 5 chips, more go in a next column */
constexpr unsigned kScopeMaxColumnVoices = 15;

/** @brief Smallest peak the scale follows, quiet noise stays flat */
constexpr int kScopeMinPeak = 2048;

/**
 * @brief Ring of the latest voice frames
 *
 * A frame holds one int16 per voice: chip 1 voices 1-3, chip 2 voices 1-3 and on,
 * the layout of ResidFpSidBackend::take_scope(). Single thread
 */
class ScopeHistory
{
  public:
    /**
     * @brief Set voice count and depth, drops all frames
     *
     * @param voices  values per frame, 0 disables
     * @param depth   frames kept
     */
    void reset(unsigned voices, size_t depth);

    /**
     * @brief Append frames, oldest dropped when full
     *
     * @param frames  frames * voices() values
     * @param count   frame count
     */
    void push(const int16_t * frames, size_t count);

    /** @brief Drop frames, keep layout */
    void clear(void);

    unsigned voices(void) const { return voices_; }

    /** @brief Frames held, at most the depth */
    size_t size(void) const { return filled_; }

    /** @brief Frames the ring can hold */
    size_t depth(void) const { return depth_; }

    /**
     * @brief Value of a voice, counted back from the newest frame
     *
     * @param voice  0 based
     * @param back   0 is newest
     * @return value, 0 outside the held frames
     */
    int16_t at(unsigned voice, size_t back) const;

  private:
    unsigned voices_ = 0;
    size_t depth_ = 0;
    size_t head_ = 0;     /* write slot, in frames */
    size_t filled_ = 0;
    std::vector<int16_t> ring_;
};

/**
 * @brief Everything the scope shows: voice waves with FM, and the output mix
 *
 * waves holds one lane per SID voice and a last lane for FM/OPL. mix holds the
 * output as played: one lane mono, two lanes (L, R) stereo
 */
struct ScopeSet {
  ScopeHistory waves;
  ScopeHistory mix;
  unsigned voices = 0;   /* SID voice lanes of waves, the FM lane follows */
  bool fm_used = false;  /* tune has written to FM/OPL: FM row shown */

  /** @brief Set lane counts and depth, drops all frames */
  void reset(unsigned voice_count, unsigned mix_lanes, size_t depth)
  {
    voices = voice_count;
    waves.reset(voice_count + 1, depth);
    mix.reset(mix_lanes, depth);
    fm_used = false;
  }

  /** @brief Text rows the FM row and the volume bar take */
  unsigned extra_rows(void) const
  {
    return (fm_used ? 1u : 0u) + (mix.voices() > 0 ? kScopeVolumeRows : 0u);
  }
};

/** @brief Where scope goes in terminal */
struct ScopeLayout {
  bool beside = false;   /* right of C64 screen, else below footer */
  unsigned voices = 0;   /* voice rows that fit in all columns, 0 hides the scope */
  unsigned columns = 1;  /* panels side by side, beside only */
  unsigned per_column = 0;  /* voices in each column but the last */
};

/**
 * @brief Choose placement and row count for a terminal size
 *
 * Beside needs screen_cols + gap + one scope row. Below needs one scope row and
 * free lines under the footer. Whole chips (3 rows) are kept when 3 or more fit.
 * Beside, voices that do not fit the screen height continue in more columns to the
 * right while the terminal is wide enough, 5 chips a column at most. FM row and volume bar span all columns below them
 *
 * @param term_cols    terminal columns, 0 when unknown
 * @param term_rows    terminal rows, 0 when unknown
 * @param voices       voices the history holds
 * @param extra_rows   rows kept free for the FM row and volume bar
 * @param screen_cols  visible columns of the C64 screen rows
 * @param screen_rows  C64 screen rows
 * @param footer_rows  rows under the screen
 */
ScopeLayout scope_layout(unsigned term_cols, unsigned term_rows, unsigned voices,
                         unsigned extra_rows, unsigned screen_cols, unsigned screen_rows,
                         unsigned footer_rows);

/**
 * @brief Render voice waves as braille rows
 *
 * One row per voice, label then kScopeWaveCols columns of 2x4 dots. Newest frame is
 * right edge. Scale follows largest value of shown voices, at least kScopeMinPeak
 *
 * @param history  frames to draw
 * @param voices   rows to draw, clamped to history.voices()
 * @param window   newest frames covered by the wave
 * @param ansi     colored rows, each one ends with a reset
 * @return rows without newline, each kScopeRowCols visible columns
 */
std::vector<std::string> scope_panel(const ScopeHistory & history, unsigned voices,
                                     size_t window, bool ansi);

/**
 * @brief Voice rows, then the FM row when the tune uses FM, then the volume bar
 *
 * FM and volume each follow their own scale. The volume bar is one tall trace for
 * mono, L above R for stereo. Labels: "FM", "Vol", "VolL", "VolR"
 *
 * @param set     voice, FM and mix frames
 * @param voices  voice rows to draw, clamped to set.voices
 * @param window  newest frames covered by the wave
 * @param ansi    colored rows, each one ends with a reset
 * @param height  0: one row per lane. Else every lane grows to share this many rows,
 *                leftover rows split above and below, result is exactly height rows
 */
std::vector<std::string> scope_set_panel(const ScopeSet & set, unsigned voices,
                                         size_t window, bool ansi, unsigned height = 0);

/**
 * @brief Draw a layout as rows: its columns joined with kScopeGapCols between them
 *
 * Columns hold layout.per_column voices each, the last one takes the rest. FM row and volume
 * bar run below them across the full width. All columns share one voice scale
 *
 * @param set     voice, FM and mix frames
 * @param layout  from scope_layout, voices > 0
 * @param window  newest frames covered by the wave
 * @param ansi    colored rows, each one ends with a reset
 * @param height  rows each column fills, see scope_set_panel. 0 for natural height
 */
std::vector<std::string> scope_set_grid(const ScopeSet & set, const ScopeLayout & layout,
                                        size_t window, bool ansi, unsigned height);


/** @brief Columns kept free on the left of the terminal by the overlay: scrolling text lives there */
constexpr unsigned kScopeOverlayLeftCols = 80;

/** @brief Rows the overlay covers at most: the C64 text screen height of --display, bottom aligned */
constexpr unsigned kScopeOverlayRows = 25;

/** @brief Where the overlay draws for a terminal size, panel hidden when columns == 0 */
struct ScopeOverlayPlace {
  unsigned columns = 0;   /* panel columns side by side, 0 hides the overlay */
  unsigned width = 0;     /* visible columns of the whole panel */
  unsigned rows = 0;      /* terminal rows it covers */
  unsigned first_row = 1; /* 1 based terminal row of the panel top */
  unsigned first_col = 0; /* 1 based terminal column of the panel */
  ScopeLayout layout;
};

/**
 * @brief Place the scope over the right columns of a scrolling terminal
 *
 * height: rows the panel should cover, 0 for kScopeOverlayRows, never more than the rows above bottom
 * bottom: 1 based terminal row the panel ends on, 0 or past term_rows for the last row
 *
 *
 * Left kScopeOverlayLeftCols stay free, the panel starts after the gap. It is
 * the height set by set_height(), default kScopeOverlayRows like the screen of --display (less on a short terminal) and ends
 * on the row of anchor() (default the last row), next to the newest output. Hidden when the terminal is too small
 */
ScopeOverlayPlace scope_overlay_place(const ScopeSet & set, unsigned term_cols, unsigned term_rows,
                                      unsigned height = 0, unsigned bottom = 0);

/**
 * @brief Escape bytes that draw the overlay without moving the cursor
 *
 * Saves the cursor, writes every panel row at its place, restores the cursor
 *
 * @param set     voice, FM and mix frames
 * @param place   from scope_overlay_place, columns > 0
 * @param window  newest frames covered by the wave
 */
std::string scope_overlay_frame(const ScopeSet & set, const ScopeOverlayPlace & place, size_t window);

/** @brief Escape bytes that blank the panel area again, cursor stays where it was */
std::string scope_overlay_erase(const ScopeOverlayPlace & place);

/**
 * @brief Scope drawn over the right columns of the normal scrolling output
 *
 * For --scope without --display. Needs a terminal on stdin and stdout. Writes at most
 * fps frames a second, follows terminal resizes, blanks its area on close(). Single thread
 */
class ScopeOverlay
{
  public:
    explicit ScopeOverlay(unsigned fps = 25) : fps_(fps == 0 ? 25 : fps) {}
    ~ScopeOverlay() { close(); }

    /** @brief Data to draw: read on every draw(), set before open() */
    void set_scope(const ScopeSet * set, size_t window) { set_ = set; window_ = window; }

    /** @brief Stdin and stdout are a terminal */
    static bool terminal_ok(void);

    /** @brief Terminal is wide enough for the panel beside kScopeOverlayLeftCols of text */
    static bool wide_enough(void);

    /** @brief Start drawing, false without a scope set or terminal */
    bool open(void);

    bool active(void) const { return active_; }

    /** @brief End the panel on the cursor row: where the player prints its status line. Without
     *  an answer from the terminal it stays on the last row */
    void anchor(void);

    /** @brief Rows to cover, the lines the player printed. 0 is kScopeOverlayRows */
    void set_height(unsigned rows) { height_ = rows; }

    /** @brief Show or hide, true when shown. Hiding blanks the area */
    bool toggle(void);

    /** @brief Draw when a frame is due, true when bytes were written */
    bool draw(void);

    /** @brief Blank the area and stop drawing */
    void close(void);

  private:
    void erase_drawn(void);

    const ScopeSet * set_ = nullptr;
    size_t window_ = 0;
    unsigned fps_;
    unsigned height_ = 0;
    unsigned bottom_ = 0;       /* row the panel ends on, 0 is the last terminal row */
    bool active_ = false;
    bool shown_ = true;
    int64_t last_us_ = 0;
    ScopeOverlayPlace drawn_;   /* what is on screen, columns 0 when nothing */
};

/** @brief Blank the overlay from a signal handler, nothing when none is on screen */
void scope_overlay_signal_restore(void);

} /* namespace usbsid */

#endif /* _US_HOST_SCOPE_VIEW_H_ */

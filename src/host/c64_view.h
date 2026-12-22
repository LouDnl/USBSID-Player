/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * c64_view.h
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

#pragma once
#ifndef _US_HOST_C64_VIEW_H_
#define _US_HOST_C64_VIEW_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "keyboard.h"
#include "machine.h"
#include "scope_view.h"
#include "vic_render.h"

namespace usbsid {

/**
 * @brief Expand escapes of --type text
 *
 * \n and \r give RETURN, \\ gives backslash, other escapes stay as typed
 *
 * @param text  text as given on command line, nullptr gives empty string
 * @return expanded text
 */
std::string type_unescape(const char * text);

/**
 * @brief Feed text into 32 entry C64 keyboard queue in chunks
 *
 * Call feed() once a frame. Move cursor only on accepted key, keep rest for
 * later frames on full queue. Skip characters without C64 key
 */
class TypeFeeder
{
  public:
    explicit TypeFeeder(const std::string & text = std::string()) : text_(text) {}

    /**
     * @brief Queue keys until queue is full or text ends
     *
     * @param keys  keyboard to queue on
     * @return keys queued in this call
     */
    size_t feed(Keyboard & keys);

    /** @brief True once every character is queued or skipped */
    bool done(void) const { return pos_ >= text_.size(); }

    /** @brief Characters without C64 key */
    size_t skipped(void) const { return skipped_; }

    /** @brief Calls that met a full queue */
    size_t stalls(void) const { return stalls_; }

  private:
    std::string text_;
    size_t pos_ = 0;
    size_t skipped_ = 0;
    size_t stalls_ = 0;
};

/**
 * @brief Search plain 40x25 text screen
 *
 * Case sensitive, uppercase in default charset. No match across line ends
 *
 * @param machine  machine to read
 * @param text     text to find, empty never matches
 * @return true if text shows on screen
 */
bool screen_contains(Machine & machine, const std::string & text);

/** @brief Rows view_footer() fills, fixed height keeps rows below in place */
constexpr size_t kFooterRows = 4;

/**
 * @brief Columns of picture that fit a terminal: steps of 16, at most 320 (braille 160)
 *
 * Picture has 5 rows per 16 columns and footer_rows are kept free below it,
 * so a short terminal shrinks it too
 *
 * @param cols         terminal columns, columns the picture may use
 * @param rows         terminal rows, 0 when unknown
 * @param mode         picture mode, sets largest width
 * @param footer_rows  rows kept free below the picture
 */
int picture_width(unsigned cols, unsigned rows = 0, PixelMode mode = PixelMode::Half,
                  size_t footer_rows = kFooterRows);

/** @brief Is path a picture file: ends in ".ppm", any case */
bool display_dump_is_ppm(const char * path);

/**
 * @brief Write screen grab to file or stdout, or the VIC picture as PPM
 *
 * A path ending in ".ppm" writes the rendered picture (vic_render) as binary PPM,
 * ansi and ascii do not apply to it
 *
 * @param machine  machine to read
 * @param path     file to write, "-" for stdout (text only)
 * @param ansi     true: 24-bit colors and border, false: plain text
 * @param ascii    with ansi: graphics as ASCII
 * @return false if file cannot be written
 */
bool display_dump(Machine & machine, const char * path, bool ansi, bool ascii = false);

/** @brief Visible columns of a live screen row: 40 text columns and a border of 2 each side */

constexpr unsigned kScreenViewCols = 44;

/** @brief Default redraw limit of live view, --display-fps */
constexpr unsigned kDisplayFpsDefault = 20;

/**
 * @brief Decide if live view needs wall clock pacer
 *
 * Board or network server already paces, audio ring is its own clock.
 * Left: -n and -o wav, which run flat out without view
 *
 * @param live          --display active
 * @param device_paced  open device paces loop (no_device false)
 * @param audio_clock   -o audio, ring drains at device rate
 * @return true if loop waits on pacer for live view
 */
bool display_pacer_on(bool live, bool device_paced, bool audio_clock);

/**
 * @brief Wall clock redraw limit
 *
 * First call is due, then one call per period on fixed cadence.
 * Slot met late by less than a period keeps cadence; longer stall restarts
 * cadence at that call, no catch up bursts
 */
class RedrawGate
{
  public:
    explicit RedrawGate(unsigned fps = kDisplayFpsDefault) { set_fps(fps); }

    /** @brief Set limit, 0 counts as 1 */
    void set_fps(unsigned fps) { period_us_ = 1000000ull / (fps == 0 ? 1u : fps); }

    /**
     * @brief Check limit and take slot when due
     *
     * @param now_us  monotonic time in microseconds
     * @return true if redraw is allowed
     */
    bool due(uint64_t now_us);

    /** @brief Make next call due */
    void force(void) { armed_ = false; }

    uint64_t period_us(void) const { return period_us_; }

  private:
    uint64_t period_us_ = 50000;
    uint64_t next_us_ = 0;
    bool armed_ = false;
};

/** @brief State shown in live view footer */
struct ViewInfo {
  uint64_t frame = 0;          /* loop frame */
  const char * state = " >";   /* " >" run, "||" pause, ">>" seek */
  uint64_t late = 0;           /* frames pacer found late */
  const char * keys = "player"; /* key mode: "player" hotkeys or "c64" keyboard */
  size_t keys_queued = 0;      /* pasted keys waiting in KeyBacklog */
  uint64_t keys_dropped = 0;   /* keys KeyBacklog had no room for */
  bool pixels = false;         /* picture view is drawn: no mode notes needed */
};

/** @brief Terminal key in C64 mode: C64 key, back to player mode, or quit */
struct TermKey {
  enum Kind : uint8_t { C64, Toggle, Quit };
  Kind kind = C64;
  KeyPos pos = { 0, 0, false };
};

/** @brief Input style of host console: conio scan codes on Windows, VT sequences elsewhere */
#if defined(_WIN32)
constexpr bool kConioKeys = true;
#else
constexpr bool kConioKeys = false;
#endif

/**
 * @brief Keys that did not fit the 32 entry keyboard queue, fed in order as it drains
 *
 * push() appends, pump() moves keys to the keyboard queue until it is full.
 * Cap kCap entries, later keys are counted as dropped. Outlives key mode
 * toggles: order is kept
 */
class KeyBacklog
{
  public:
    static constexpr size_t kCap = 4096;

    /** @brief Append key, false (and counted) if backlog is full */
    bool push(KeyPos key);

    /**
     * @brief Queue waiting keys until keyboard queue is full or backlog is empty
     *
     * @param keys  keyboard to queue on
     * @return keys queued in this call
     */
    size_t pump(Keyboard & keys);

    size_t size(void) const { return q_.size(); }
    uint64_t dropped(void) const { return dropped_; }

  private:
    std::deque<KeyPos> q_;
    uint64_t dropped_ = 0;
};

/**
 * @brief Turn raw terminal bytes into C64 keys
 *
 * Printable ASCII through key_for_char() (uppercase letters with SHIFT, lowercase
 * without, like other emulators), Enter RETURN, Backspace DEL,
 * right / down arrows as cursor keys, left / up as shifted cursor keys, Home,
 * F1-F8 (even keys shifted), Insert INST, Delete DEL, Esc RUN/STOP,
 * Tab toggle, byte 3 (Ctrl-C) quit. Unknown sequences give nothing
 */
class KeyDecoder
{
  public:
    /** @param conio  true: prefix 0 / 224 plus scan code, false: VT escape sequences */
    explicit KeyDecoder(bool conio = kConioKeys) : conio_(conio) {}

    /**
     * @brief Feed one byte
     *
     * @param byte  raw input byte
     * @param out   events appended, none while sequence is incomplete
     */
    void feed(uint8_t byte, std::vector<TermKey> & out);

    /**
     * @brief End input burst: lone Esc gives RUN/STOP, partial sequence is dropped
     *
     * @param out  events appended
     */
    void flush(std::vector<TermKey> & out);

    /** @brief True while sequence is incomplete */
    bool pending(void) const { return state_ != Idle; }

    /** @brief Drop partial sequence */
    void reset(void) { state_ = Idle; param_ = 0; }

  private:
    enum State : uint8_t { Idle, Esc, Csi, CsiBracket, Ss3, Conio };

    void idle(uint8_t byte, std::vector<TermKey> & out);
    void csi_final(uint8_t byte, std::vector<TermKey> & out);

    bool conio_;
    State state_ = Idle;
    unsigned param_ = 0;    /* first CSI parameter */
    bool param_done_ = false;
};

/**
 * @brief Split text into lines, newline dropped, no empty last line
 */
std::vector<std::string> split_lines(const std::string & text);

/**
 * @brief Escape sequence that turns prev into next on terminal
 *
 * Changed rows only: cursor to row, line, erase to end of line.
 * Rows of prev beyond next get erased. Identical input gives empty string
 *
 * @param prev  lines on terminal, row 1 first
 * @param next  lines to show
 * @return bytes to write, empty if nothing changed
 */
std::string frame_diff(const std::vector<std::string> & prev,
                       const std::vector<std::string> & next);

/**
 * @brief Debug footer below screen
 *
 * Line 1: frame, run state, late frames, key mode
 * Line 2: PC A X Y SP P, processor port $01
 * Line 3: $d011 $d016 $d018 $d020 $d021, VIC bank, screen base
 * Line 4: last message, empty if none; while pasted keys wait: `keys : N queued`
 *         (plus `, M dropped` if backlog was full) instead
 *
 * @param machine  machine to read
 * @param info     loop state
 * @param message  last one off message
 * @return lines 1-3 newline terminated, then message without newline
 */
std::string view_footer(Machine & machine, const ViewInfo & info, const std::string & message);

/**
 * @brief Live C64 text screen in terminal (--display)
 *
 * Alternate screen, hidden cursor, redraw in place, changed rows only.
 * Restore on close(), destructor and live_view_signal_restore()
 */
class LiveView
{
  public:
    explicit LiveView(unsigned fps = kDisplayFpsDefault) : gate_(fps) {}
    ~LiveView(void) { close(); }

    LiveView(const LiveView &) = delete;
    LiveView & operator=(const LiveView &) = delete;

    /** @brief True if stdin and stdout are terminals */
    static bool terminal_ok(void);

    /** @brief Enter alternate screen, false if not possible */
    bool open(void);

    /** @brief Leave alternate screen, show cursor; safe to call twice and after signal restore */
    void close(void);

    /** @brief True between open() and close() or signal restore */
    bool active(void) const;

    /** @brief Footer message, shown from next redraw on */
    void set_message(const std::string & message) { message_ = message; gate_.force(); }

    /**
     * @brief Draw the rendered picture (half blocks) instead of text screen
     *
     * Width follows terminal size in steps of 16 and leaves room for a scope. Too narrow for the pixel mode keeps text screen
     */
    void set_pixels(bool on) { pixels_ = on; gate_.force(); }

    /** @brief Does terminal have the columns picture needs in this mode */
    bool picture_fits(void) const;

    /** @brief Draw the picture as half blocks, braille or kitty graphics, auto picks by terminal */
    void set_pixel_mode(PixelMode mode) { pixel_mode_ = mode; gate_.force(); }

    /** @brief Next mode in auto, half, braille, kitty, returns it */
    PixelMode cycle_pixel_mode(void)
    {
      pixel_mode_ = static_cast<PixelMode>((static_cast<int>(pixel_mode_) + 1) % 4);
      gate_.force();
      return pixel_mode_;
    }

    PixelMode pixel_mode(void) const { return pixel_mode_; }

    /** @brief Mode auto resolves to for a terminal this wide, others stay */
    static PixelMode resolve_pixel_mode(PixelMode mode, unsigned cols);

    /**
     * @brief Show the logo on the text screen whatever the C64 screen holds
     *
     * For PSID files: they draw no screen, and their data may sit in screen RAM and
     * show as noise. Not while the C64 keyboard has focus
     */
    void set_logo_forced(bool on) { logo_forced_ = on; gate_.force(); }

    /** @brief Switch between picture and text screen, true when picture */
    bool toggle_pixels(void)
    {
      pixels_ = !pixels_;
      gate_.force();
      return pixels_;
    }

    /** @brief Draw graphics as ASCII, for terminals without the Unicode glyphs */
    void set_ascii(bool ascii) { ascii_ = ascii; gate_.force(); }

    /**
     * @brief Text lines under the logo, shown while it replaces a screen
     *
     * Title, author, released and song of a SID file. Empty vector shows the logo alone
     */
    void set_logo_info(const std::vector<std::string> & lines)
    {
      logo_info_ = lines;
      gate_.force();
    }

    /**
     * @brief Show voice waves, FM and volume, beside screen or below footer
     *
     * Set is read on draw(), same thread as writer. nullptr removes scope
     *
     * @param set     frames and flags, outlives the view
     * @param window  newest frames one scope row covers
     */
    void set_scope(const ScopeSet * set, size_t window)
    {
      scope_ = set;
      scope_window_ = window;
      gate_.force();
    }

    /** @brief Show or hide the scope, true when shown */
    bool toggle_scope(void)
    {
      scope_shown_ = !scope_shown_;
      gate_.force();
      return scope_shown_;
    }

    /** @brief Is a scope set and shown */
    bool scope_shown(void) const { return scope_ != nullptr && scope_shown_; }

    /** @brief Show or hide the footer rows, true when shown */
    bool toggle_footer(void)
    {
      footer_shown_ = !footer_shown_;
      gate_.force();
      return footer_shown_;
    }

    /**
     * @brief Redraw if fps limit allows and screen or footer changed
     *
     * @param machine  machine to read
     * @param info     loop state for footer
     * @return true if bytes were written
     */
    bool draw(Machine & machine, const ViewInfo & info);

  private:
    RedrawGate gate_;
    std::vector<std::string> shown_;
    std::string message_;
    bool ascii_ = false;
    bool pixels_ = false;
    PixelMode pixel_mode_ = PixelMode::Auto;
    bool kitty_shown_ = false; /* image 1 is on screen */
    bool capture_on_ = false;  /* VIC records raster lines for the picture */
    bool logo_forced_ = false;
    std::vector<std::string> logo_info_;
    const ScopeSet * scope_ = nullptr;
    size_t scope_window_ = 0;
    bool scope_shown_ = true;
    bool footer_shown_ = false;

    /** @brief Rows kept free below the screen */
    size_t footer_height(void) const { return footer_shown_ ? kFooterRows : 0u; }
};

/**
 * @brief Restore terminal from signal handler
 *
 * Async signal safe: write() of fixed sequence, only if view is active.
 * Later close() does nothing
 */
void live_view_signal_restore(void);

} /* namespace usbsid */

#endif /* _US_HOST_C64_VIEW_H_ */

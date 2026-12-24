/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_lines.h
 * Per raster line picture capture for the VIC-II (C64 display builds only)
 *
 * Mos6569 hands every finished line to VicLines together with the register state at the
 * start of that line and a log of the writes during it. VicLines replays them cycle by
 * cycle: bad lines, VC/RC and the display or idle state, c- and g-accesses, fine
 * scroll, border flip-flops, sprite DMA rows, then composes 384 color indices and the
 * collision bits. Two frame buffers swap at the frame wrap, vic_render() copies the
 * finished one.
 *
 * Frame geometry: column 0 is cycle 12 (8 pixels per cycle), row 0 is raster line 15,
 * which puts the 320x200 window at x 32, y 36 as in vic_render.h
 *
 * Header only: it holds code for both Mos6569 and the tests, CMake lists no extra file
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
#ifndef _US_VIC_VIC_LINES_H_
#define _US_VIC_VIC_LINES_H_

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "mmu.h"
#include "ram.h"
#include "types.h"

namespace usbsid {

constexpr int kVicLineW   = 384;  /* Frame width in pixels */
constexpr int kVicLineH   = 272;  /* Frame height in lines */
constexpr int kVicLineTop = 15;   /* Raster line of frame row 0 */

/** @brief Collision bits found on one line, one bit per sprite */
struct VicLineResult {
  uint8_t sprite_sprite = 0;  /* $d01e */
  uint8_t sprite_data = 0;    /* $d01f */
};

class VicLines
{
  public:
    VicLines(const Mmu * mmu, const Ram * ram)
      : mmu_(mmu), ram_(ram)
    {
      frame_[0].assign(static_cast<size_t>(kVicLineW) * kVicLineH, 0);
      frame_[1].assign(static_cast<size_t>(kVicLineW) * kVicLineH, 0);
    }

    void set_sources(const Mmu * mmu, const Ram * ram) { mmu_ = mmu; ram_ = ram; }

    /** @brief Forget the finished frame, capture starts again at the following frame wrap */
    void reset(void)
    {
      ready_ = false;
      collecting_ = false;
    }

    bool ready(void) const { return ready_; }

    /** @brief Last finished frame, kVicLineW * kVicLineH color indices, nullptr before one exists */
    const uint8_t * frame(void) const { return ready_ ? frame_[cur_ ^ 1].data() : nullptr; }

    /**
     * @brief Start a line, regs are the registers $d000-$d02e before any write of this line
     */
    void begin_line(uint16_t raster, const uint8_t * regs)
    {
      if (raster == 0) {
        /* Everything the chip carries over a frame starts from a known state
         * Vertical border flip-flop keeps its state: a demo that opens top and bottom border
         * misses both compares, its border stays open through every frame on a real VIC */
        collecting_ = true;
        vcbase_ = 0;
        rc_ = 0;
        display_ = false;
        main_ = true;
        std::memset(mat_, 0, sizeof(mat_));
        std::memset(col_, 0, sizeof(col_));
        std::memset(sp_show_, 0, sizeof(sp_show_));
        std::memset(sp_row_, 0, sizeof(sp_row_));
        std::memset(sp_sub_, 0, sizeof(sp_sub_));
        std::memset(sp_data_, 0, sizeof(sp_data_));
      }
      if (!collecting_) return;
      std::memcpy(regs0_, regs, kRegs);
      nlog_ = 0;
    }

    /** @brief Register write inside the current line, takes effect from cycle (1 based) */
    void note_write(uint16_t cycle, uint8_t reg, uint8_t value)
    {
      if (!collecting_ || reg >= kRegs || nlog_ >= kMaxLog) return;
      log_[nlog_].cycle = static_cast<uint8_t>(cycle > 255 ? 255 : cycle);
      log_[nlog_].reg = reg;
      log_[nlog_].value = value;
      nlog_++;
    }

    /**
     * @brief Finish a line: replay it, compose the pixels, return the collisions
     *
     * @param raster  line number
     * @param den_seen  DEN was set in raster line $30
     * @param cpl  cycles per line
     * @param lines  lines per frame
     */
    VicLineResult end_line(uint16_t raster, bool den_seen, uint16_t cpl, uint16_t lines)
    {
      VicLineResult result;
      if (!collecting_ || mmu_ == nullptr || ram_ == nullptr) return result;

      uint8_t cur[kRegs];
      std::memcpy(cur, regs0_, kRegs);
      int li = 0;
      const auto adv = [&](int c) {
        while (li < nlog_ && log_[li].cycle <= c) {
          cur[log_[li].reg] = log_[li].value;
          li++;
        }
      };
      /* Register value at a cycle, for lookups out of order */
      const auto at = [&](uint8_t reg, int c) -> uint8_t {
        uint8_t v = regs0_[reg];
        for (int i = 0; i < nlog_; i++) {
          if (log_[i].reg == reg && log_[i].cycle <= c) v = log_[i].value;
        }
        return v;
      };

      uint8_t gpx[kVicLineW];
      uint8_t gfore[kVicLineW];
      uint8_t bcol[kChunks];
      std::memset(gfore, 0, sizeof(gfore));
      std::memset(gpx, regs0_[0x21] & 0x0f, sizeof(gpx));
      std::memset(bcol, regs0_[0x20] & 0x0f, sizeof(bcol));

      bool bad = false;
      int bad_from = 0;
      uint16_t vc = vcbase_;
      int vcount = 0;

      const uint16_t last_cycle = std::min<uint16_t>(cpl, 59);
      for (uint16_t c = 1; c <= cpl; c++) {
        adv(c);
        const uint8_t d011 = cur[0x11];

        /* Bad line condition: DEN seen, inside $30-$f7, low bits of the line equal YSCROLL */
        if (!bad && c >= 12 && c <= 54 && den_seen && raster >= 0x30 && raster <= 0xf7 &&
            (raster & 7) == (d011 & 7)) {
          bad = true;
          bad_from = c;
          const bool was_display = display_;
          display_ = true;
          /* A bad line forced after cycle 12 starts its c-accesses late, the first columns read garbage */
          const int bug = std::min(40, std::max(0, bad_from - 12));
          for (int i = 0; i < bug; i++) { mat_[i] = 0xff; col_[i] = 0x0f; }
          /* A write is logged with the cycle it takes effect, one executed in cycle 14 shows as 15
           * Early conditions reset RC, and a condition that ends the idle state does too (first line of a row, also in FLI)
           * A forced bad line inside a row keeps counting RC, that is what makes FLI show 8 distinct lines */
          if (c <= 14 || !was_display) rc_ = 0;
        }
        if (c == 14) {
          vc = vcbase_;
          vcount = 0;
        }

        /* c-access: matrix byte and color RAM nibble, from the screen pointer of this cycle */
        if (bad && c >= 15 && c <= 54) {
          const int col = c - 15;
          const int bug = std::min(40, std::max(0, bad_from - 12));
          if (col >= bug) {
            const addr_t cell = static_cast<addr_t>((vc + col) & 0x3ff);
            const addr_t screen = static_cast<addr_t>((cur[0x18] & 0xf0) << 6);
            mat_[col] = mmu_->vic_read(static_cast<addr_t>(screen + cell));
            col_[col] = static_cast<uint8_t>(ram_->read_color(cell) & 0x0f);
          }
        }

        /* One chunk of 8 pixels per cycle from 12: g-access in cycles 16-55, idle around it */
        if (c >= 12 && c <= last_cycle) {
          const int k = c - 12;
          bcol[k] = cur[0x20] & 0x0f;
          const bool g = (c >= 16 && c <= 55);
          const int col = c - 16;
          const bool disp = g && display_;
          uint8_t bg[4];
          for (int i = 0; i < 4; i++) bg[i] = cur[0x21 + i] & 0x0f;
          chunk(gpx, gfore, k * 8 + (cur[0x16] & 7), disp, g, cur[0x11], cur[0x16], cur[0x18], bg,
                disp ? mat_[col] : 0, disp ? col_[col] : 0,
                static_cast<addr_t>((vc + col) & 0x3ff), rc_);
          if (disp) vcount++;
        }

        /* Cycle 58: RC 7 ends the row and takes VC over, any other line of a display row counts on */
        if (c == 58) {
          if (rc_ == 7) {
            display_ = false;
            vcbase_ = static_cast<uint16_t>((vc + vcount) & 0x3ff);
          } else if (display_) {
            rc_ = static_cast<uint8_t>(rc_ + 1);
          }
        }
      }
      /* Registers as they stand at the end of the line */
      adv(255);

      /* Border: main flip-flop by CSEL compares, vertical flip-flop by RSEL, DEN and the line */
      uint8_t bord[kVicLineW];
      bool vb = vborder_;
      bool mb = main_;
      for (int x = 0; x < kVicLineW; x++) {
        const int c = 12 + x / 8;
        const bool csel = (at(0x16, c) & 0x08) != 0;
        if ((x == 32 && csel) || (x == 39 && !csel)) {
          const uint8_t d011 = at(0x11, c);
          const bool rsel = (d011 & 0x08) != 0;
          if (raster == (rsel ? 251 : 247)) vb = true;
          if (raster == (rsel ? 51 : 55) && (d011 & 0x10)) vb = false;
          if (!vb) mb = false;
        }
        if ((x == 343 && !csel) || (x == 352 && csel)) mb = true;
        bord[x] = mb ? 1 : 0;
      }
      {
        const bool rsel = (cur[0x11] & 0x08) != 0;
        if (raster == (rsel ? 251 : 247)) vb = true;
        if (raster == (rsel ? 51 : 55) && (cur[0x11] & 0x10)) vb = false;
      }
      vborder_ = vb;
      main_ = mb;

      /* Sprites shown on this line, data fetched on the line before */
      uint8_t line[kVicLineW];
      std::memcpy(line, gpx, sizeof(line));
      uint8_t spmask[kVicLineW];
      std::memset(spmask, 0, sizeof(spmask));
      for (int n = 7; n >= 0; n--) {
        if (!sp_show_[n]) continue;
        const uint8_t xl = regs0_[2 * n];
        const int est = ((regs0_[0x10] >> n) & 1 ? 0x100 : 0) + xl;
        const int c = std::max(1, std::min<int>(cpl, 12 + (est + 8) / 8));
        const int sx = (at(static_cast<uint8_t>(2 * n), c) | (((at(0x10, c) >> n) & 1) ? 0x100 : 0)) + 8;
        const uint8_t own = at(static_cast<uint8_t>(0x27 + n), c) & 0x0f;
        const uint8_t mc1 = at(0x25, c) & 0x0f;
        const uint8_t mc2 = at(0x26, c) & 0x0f;
        const bool xs = (at(0x1d, c) >> n) & 1;
        const bool mc = (at(0x1c, c) >> n) & 1;
        const bool back = (at(0x1b, c) >> n) & 1;
        for (int b = 0; b < 3; b++) {
          const data_t bits = sp_data_[n][b];
          const int steps = mc ? 4 : 8;
          for (int i = 0; i < steps; i++) {
            uint8_t col;
            if (mc) {
              const int pair = (bits >> (6 - 2 * i)) & 3;
              if (pair == 0) continue;
              col = (pair == 1) ? mc1 : (pair == 2) ? own : mc2;
            } else {
              if (!(bits & (0x80 >> i))) continue;
              col = own;
            }
            const int width = (mc ? 2 : 1) * (xs ? 2 : 1);
            const int x = sx + (b * 8 + i * (mc ? 2 : 1)) * (xs ? 2 : 1);
            for (int px = 0; px < width; px++) {
              const int xx = x + px;
              if (xx < 0 || xx >= kVicLineW) continue;
              if (spmask[xx] != 0) result.sprite_sprite |= static_cast<uint8_t>(spmask[xx] | (1u << n));
              if (gfore[xx] && !bord[xx]) result.sprite_data |= static_cast<uint8_t>(1u << n);
              spmask[xx] |= static_cast<uint8_t>(1u << n);
              /* Lowest sprite wins, its own priority bit picks sprite or graphics */
              line[xx] = (back && gfore[xx]) ? gpx[xx] : col;
            }
          }
        }
      }

      /* Border over everything */
      if (static_cast<int>(raster) >= kVicLineTop && static_cast<int>(raster) < kVicLineTop + kVicLineH) {
        uint8_t * out = frame_[cur_].data() +
                        static_cast<size_t>(raster - kVicLineTop) * kVicLineW;
        for (int x = 0; x < kVicLineW; x++) out[x] = bord[x] ? bcol[x / 8] : line[x];
        last_border_ = bcol[kChunks - 1];
      }

      /* Sprite DMA for the following line: Y compare in cycle 55, rows count after each line */
      {
        const int c55 = std::min<int>(cpl, 55);
        const uint8_t enable = at(0x15, c55);
        const uint8_t yexp = at(0x17, c55);
        for (int n = 0; n < 8; n++) {
          if (sp_show_[n]) {
            if ((yexp >> n) & 1) {
              sp_sub_[n] ^= 1;
              if (sp_sub_[n] == 0) sp_row_[n]++;
            } else {
              sp_row_[n]++;
            }
            if (sp_row_[n] > 20) sp_show_[n] = false;
          }
          if (!sp_show_[n] && ((enable >> n) & 1) &&
              at(static_cast<uint8_t>(1 + 2 * n), c55) == (raster & 0xff)) {
            sp_show_[n] = true;
            sp_row_[n] = 0;
            sp_sub_[n] = 0;
          }
          if (sp_show_[n]) {
            const int cp = std::min<int>(cpl, 58 + 2 * n);
            const addr_t screen = static_cast<addr_t>((at(0x18, cp) & 0xf0) << 6);
            const addr_t ptr = static_cast<addr_t>(
              mmu_->vic_read(static_cast<addr_t>(screen + 0x3f8 + n)) * 64);
            for (int b = 0; b < 3; b++) {
              sp_data_[n][b] = mmu_->vic_read(static_cast<addr_t>(ptr + sp_row_[n] * 3 + b));
            }
          }
        }
      }

      /* Frame end: rows below the last raster line (NTSC) take the border color, swap buffers */
      if (raster + 1 >= lines) {
        const int rows = std::max(0, std::min<int>(kVicLineH, lines - kVicLineTop));
        for (int y = rows; y < kVicLineH; y++) {
          std::memset(frame_[cur_].data() + static_cast<size_t>(y) * kVicLineW, last_border_, kVicLineW);
        }
        cur_ ^= 1;
        ready_ = true;
        collecting_ = false;
      }
      return result;
    }

  private:
    static constexpr int kRegs = 0x2f;
    static constexpr int kMaxLog = 256;
    static constexpr int kChunks = 48;

    struct Write { uint8_t cycle, reg, value; };

    /* Eight pixels of the graphics sequencer, placed at x0, one cell of a text or bitmap mode */
    void chunk(uint8_t * gpx, uint8_t * gfore, int x0, bool disp, bool fetched, uint8_t d011,
               uint8_t d016, uint8_t d018, const uint8_t * bg, uint8_t code, uint8_t color,
               addr_t cell, uint8_t rc) const
    {
      const bool ecm = (d011 & 0x40) != 0;
      const bool bmm = (d011 & 0x20) != 0;
      const bool mcm = (d016 & 0x10) != 0;
      const bool invalid = ecm && (bmm || mcm);
      const auto put = [&](int i, uint8_t c, bool fore) {
        const int x = x0 + i;
        if (x < 0 || x >= kVicLineW) return;
        gpx[x] = invalid ? 0 : c; /* Invalid mode is black, foreground stays */
        gfore[x] = (fore && fetched) ? 1 : 0;
      };
      data_t bits;
      if (!disp) {
        /* Idle access: byte $3fff, $39ff with ECM, matrix and color read as zero */
        bits = mmu_->vic_read(ecm ? 0x39ff : 0x3fff);
        code = 0;
        color = 0;
      } else if (bmm) {
        const addr_t base = (d018 & 0x08) ? 0x2000 : 0;
        addr_t at = static_cast<addr_t>(base + cell * 8 + rc);
        if (ecm) at &= 0xf9ff; /* ECM holds address bits 9 and 10 low */
        bits = mmu_->vic_read(at);
      } else {
        const int glyph = ecm ? (code & 0x3f) : code;
        const addr_t chars = static_cast<addr_t>(((d018 >> 1) & 0x07) << 11);
        bits = mmu_->vic_read(static_cast<addr_t>(chars + glyph * 8 + rc));
      }

      if (bmm) {
        if (!mcm) {
          for (int i = 0; i < 8; i++) {
            const bool on = (bits & (0x80 >> i)) != 0;
            put(i, on ? (code >> 4) : (code & 0x0f), on);
          }
        } else {
          for (int i = 0; i < 4; i++) {
            const int pair = (bits >> (6 - 2 * i)) & 3;
            uint8_t c = bg[0];
            if (pair == 1) c = code >> 4;
            else if (pair == 2) c = code & 0x0f;
            else if (pair == 3) c = color;
            put(2 * i, c, pair >= 2);
            put(2 * i + 1, c, pair >= 2);
          }
        }
        return;
      }
      if (mcm && (color & 0x08)) {
        for (int i = 0; i < 4; i++) {
          const int pair = (bits >> (6 - 2 * i)) & 3;
          uint8_t c = bg[0];
          if (pair == 1) c = bg[1];
          else if (pair == 2) c = bg[2];
          else if (pair == 3) c = color & 0x07;
          put(2 * i, c, pair >= 2);
          put(2 * i + 1, c, pair >= 2);
        }
      } else {
        const uint8_t b = ecm ? bg[(code >> 6) & 3] : bg[0];
        for (int i = 0; i < 8; i++) {
          const bool on = (bits & (0x80 >> i)) != 0;
          put(i, on ? color : b, on);
        }
      }
    }

    const Mmu * mmu_;
    const Ram * ram_;
    std::vector<uint8_t> frame_[2];
    int cur_ = 0;
    bool ready_ = false;
    bool collecting_ = false;
    uint8_t last_border_ = 0;

    uint8_t regs0_[kRegs] = { 0 };
    Write log_[kMaxLog];
    int nlog_ = 0;

    /* State the chip carries from line to line */
    uint16_t vcbase_ = 0;
    uint8_t rc_ = 0;
    bool display_ = false;
    bool vborder_ = true;
    bool main_ = true;
    uint8_t mat_[40] = { 0 };
    uint8_t col_[40] = { 0 };
    bool sp_show_[8] = { false };
    uint8_t sp_row_[8] = { 0 };
    uint8_t sp_sub_[8] = { 0 };
    uint8_t sp_data_[8][3] = { { 0 } };
};

} /* namespace usbsid */

#endif /* US_C64_DISPLAY */

#endif /* _US_VIC_VIC_LINES_H_ */

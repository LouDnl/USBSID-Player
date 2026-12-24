/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_lines.h
 * Per raster line picture capture for the VIC-II (C64 display builds only)
 *
 * Mos6569 steps VicLines through every cycle with its registers and bad line state:
 * VC/VMLI/RC and the display or idle state, c- and g-accesses, graphics sequencer and
 * border flip-flops. The end of a line adds sprites from the register state at the start
 * of the line and a log of the writes during it, giving 384 color indices and the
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

    /** @brief Address the CPU fetches from after a $d011 write, a bad line made by it halts the CPU there */
    void note_fetch(addr_t pc) { opcode_ = ram_ != nullptr ? ram_->dma_read(pc) : 0xff; }

    bool ready(void) const { return ready_; }

    /** @brief Last finished frame, kVicLineW * kVicLineH color indices, nullptr before one exists */
    const uint8_t * frame(void) const { return ready_ ? frame_[cur_ ^ 1].data() : nullptr; }

    /**
     * @brief Start a line, regs are the registers $d000-$d02e before any write of this line
     */
    void begin_line(uint16_t raster, const uint8_t * regs)
    {
      if (raster == 0) {
        /* The chip clears only VCBASE per frame. RC, display state, matrix line, sequencer and
         * border flip-flops carry over: a demo that opens top and bottom border misses both
         * compares, its border stays open through every frame on a real VIC */
        collecting_ = true;
        vcbase_ = 0;
        if (!ready_) {
          /* No frame before this one: idle, RC stopped at 7 */
          rc_ = 7;
          opcode_ = 0xff;
          display_ = false;
          main_ = true;
          seq_ = Sequencer();
          std::memset(mat_, 0, sizeof(mat_));
          std::memset(col_, 0, sizeof(col_));
        }
        std::memset(sp_show_, 0, sizeof(sp_show_));
        std::memset(sp_row_, 0, sizeof(sp_row_));
        std::memset(sp_sub_, 0, sizeof(sp_sub_));
        std::memset(sp_data_, 0, sizeof(sp_data_));
      }
      if (!collecting_) return;
      std::memcpy(regs0_, regs, kRegs);
      nlog_ = 0;
      vc_ = vcbase_;
      vmli_ = 0;
      ba_low_ = 0;
      edge_ = main_;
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
     * @brief One cycle of the current line: memory accesses, border flip-flops and 8 pixels
     *
     * @param raster  line number
     * @param c  cycle, 1 based
     * @param regs  registers as this cycle sees them
     * @param bad  bad line condition in this cycle
     */
    void step(uint16_t raster, uint16_t c, const uint8_t * regs, bool bad)
    {
      if (!collecting_ || mmu_ == nullptr || ram_ == nullptr) return;
      const uint8_t d011 = regs[0x11];

      /* First clock phase. g-access in cycles 16-55, display or idle as the cycle before left it */
      const bool g = c >= 16 && c <= 55;
      const bool disp = g && display_;
      Cell cell = { 0, 0, 0 };
      if (disp) {
        cell.code = mat_[vmli_];
        cell.color = col_[vmli_];
        cell.bits = fetch_graphics(d011, regs[0x18], cell.code);
        /* VC and VMLI count only in display state */
        vc_ = static_cast<uint16_t>((vc_ + 1) & 0x3ff);
        vmli_++;
      } else if (g) {
        /* Idle access: $3fff, $39ff with ECM, matrix and color read as zero
         * A bad line condition rising in this access puts $38ff on the 6569 and 6567 bus */
        cell.bits = mmu_->vic_read(bad ? 0x38ff : (d011 & 0x40) ? 0x39ff : 0x3fff);
      }

      /* Left border compare in cycle 17, 18 with CSEL clear: takes the vertical flip-flop over,
       * opens the main border only with it clear. Right compare in cycle 57, 56 with CSEL clear */
      const bool csel = (regs[0x16] & 0x08) != 0;
      const bool rsel = (d011 & 0x08) != 0;
      const bool bottom = raster == (rsel ? 251 : 247);
      if (c == (csel ? 17 : 18)) {
        if (bottom) vborder_set_ = true;
        vborder_ = vborder_set_;
        if (!vborder_) main_ = false;
      }
      if (c == (csel ? 57 : 56)) main_ = true;

      /* Output, 8 pixels per cycle, the picture starts with cycle 14
       * Color registers resolve at the pins: a write shows from the second pixel of a chunk on,
       * reg_col_[n][j] holds for the last 7 pixels of chunk j - 1 and the first of chunk j */
      if (c >= 13 && c <= 13 + kChunks) {
        for (int n = 0; n < 5; n++) reg_col_[n][c - 13] = regs[0x20 + n] & 0x0f;
      }
      if (c >= 14 && c < 14 + kChunks) {
        const int x = (c - 14) * 8;
        seq_.draw(pix_ + x, fore_ + x, d011, regs[0x16]);
        std::memset(bord_ + x, edge_ ? 1 : 0, 8);
        edge_ = main_;
        if (!csel) bord_[x + 7] = edge_ ? 1 : 0;
      } else {
        seq_.set_mode(d011, regs[0x16]);
      }
      seq_.load(cell, g && !vborder_, regs[0x16]);

      /* Second clock phase: a bad line starts display state, it lasts when the condition goes away */
      if (bad) display_ = true;

      /* Cycle 14: VC loads, RC clears only with the condition present in this cycle */
      if (c == 14) {
        vc_ = vcbase_;
        vmli_ = 0;
        if (bad) rc_ = 0;
      }

      /* Cycle 58: RC 7 ends the row and takes VC over, display state or a bad line counts on */
      if (c == 58) {
        if (rc_ == 7) {
          display_ = false;
          vcbase_ = vc_;
        }
        if (display_ || bad) {
          display_ = true;
          rc_ = static_cast<uint8_t>((rc_ + 1) & 7);
        }
      }

      /* c-access: matrix byte and color RAM nibble, from the screen pointer of this cycle
       * AEC follows BA after 3 cycles, accesses before that read $ff with the color nibble
       * from the CPU bus, the opcode the CPU waits for */
      ba_low_ = (bad && c >= 12 && c <= 54) ? static_cast<uint8_t>(ba_low_ + 1) : 0;
      if (ba_low_ != 0 && c >= 15) {
        if (ba_low_ <= 3) {
          mat_[vmli_] = 0xff;
          col_[vmli_] = opcode_ & 0x0f;
        } else {
          const addr_t screen = static_cast<addr_t>((regs[0x18] & 0xf0) << 6);
          mat_[vmli_] = mmu_->vic_read(static_cast<addr_t>(screen + vc_));
          col_[vmli_] = static_cast<uint8_t>(ram_->read_color(vc_) & 0x0f);
        }
      }

      /* Vertical border flip-flop: line compares run in every cycle, a top match opens at once,
       * a bottom match closes at the left compare or in cycle 1 of the following line */
      if (raster == (rsel ? 51 : 55) && (d011 & 0x10)) vborder_ = vborder_set_ = false;
      if (bottom) vborder_set_ = true;
      if (c == 1) vborder_ = vborder_set_;
    }

    /**
     * @brief Finish a line: add sprites and border to the pixels, return the collisions
     *
     * @param raster  line number
     * @param cpl  cycles per line
     * @param lines  lines per frame
     */
    VicLineResult end_line(uint16_t raster, uint16_t cpl, uint16_t lines)
    {
      VicLineResult result;
      if (!collecting_ || mmu_ == nullptr || ram_ == nullptr) return result;

      /* Register value at a cycle, for lookups out of order */
      const auto at = [&](uint8_t reg, int c) -> uint8_t {
        uint8_t v = regs0_[reg];
        for (int i = 0; i < nlog_; i++) {
          if (log_[i].reg == reg && log_[i].cycle <= c) v = log_[i].value;
        }
        return v;
      };

      /* Pixels with the color registers resolved */
      uint8_t gpx[kVicLineW];
      for (int x = 0; x < kVicLineW; x++) {
        gpx[x] = (pix_[x] & kRegColor) ? reg_col_[pix_[x] & 7][(x + 7) / 8] : pix_[x];
      }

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
              if (fore_[xx] && !bord_[xx]) result.sprite_data |= static_cast<uint8_t>(1u << n);
              spmask[xx] |= static_cast<uint8_t>(1u << n);
              /* Lowest sprite wins, its own priority bit picks sprite or graphics */
              line[xx] = (back && fore_[xx]) ? gpx[xx] : col;
            }
          }
        }
      }

      /* Border over everything
       * Lines above the first row follow the last raster line on screen (NTSC lower border) */
      const int row = static_cast<int>(raster) + (raster < kVicLineTop ? lines : 0) - kVicLineTop;
      if (row < kVicLineH) {
        uint8_t * out = frame_[cur_].data() + static_cast<size_t>(row) * kVicLineW;
        for (int x = 0; x < kVicLineW; x++) out[x] = bord_[x] ? reg_col_[0][(x + 7) / 8] : line[x];
        last_border_ = reg_col_[0][kChunks];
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

      /* Frame end: rows no raster line reaches (NTSC) take the border color, swap buffers */
      if (raster + 1 >= lines) {
        for (int y = lines; y < kVicLineH; y++) {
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

    /* Pixel value that stands for a color register: this bit plus the offset from $d020 */
    static constexpr uint8_t kRegColor = 0x10;

    /* One character cell of a line: g-access byte, matrix byte, color nibble */
    struct Cell { uint8_t bits, code, color; };

    /**
     * @brief Graphics sequencer, 8 pixels per cycle
     *
     * A cell passes two stages and loads the shift register at the XSCROLL pixel. With no g-access
     * or a closed vertical border zero bits follow, matrix byte and color nibble hold: that is what
     * an opened side border shows
     */
    struct Sequencer {
      Cell stage[2] = { { 0, 0, 0 }, { 0, 0, 0 } };
      Cell shift = { 0, 0, 0 };
      uint8_t pal[4] = { kRegColor | 1, kRegColor | 1, 0, 0 }; /* Colors of the pixel values 0-3 */
      uint8_t mode = 0;       /* $d011 bits 6 and 5 (ECM, BMM), $d016 bit 4 (MCM) */
      bool mcm_late = false;  /* MCM as the pixel pairs see it */
      bool pair_start = true;
      uint8_t pixel = 0;
      uint8_t xscroll = 0;

      void colors(void)
      {
        const uint8_t code = shift.code, color = shift.color;
        const auto set = [&](int p0, int p1, int p2, int p3) {
          pal[0] = static_cast<uint8_t>(p0); pal[1] = static_cast<uint8_t>(p1);
          pal[2] = static_cast<uint8_t>(p2); pal[3] = static_cast<uint8_t>(p3);
        };
        const int bg = kRegColor | 1; /* $d021 */
        switch (mode) {
          case 0x00: set(bg, bg, color, color); break;
          case 0x10: set(bg, bg + 1, bg + 2, color & 7); break;
          case 0x20: set(code & 15, code & 15, code >> 4, code >> 4); break;
          case 0x30: set(bg, code >> 4, code & 15, color); break;
          case 0x40: set(bg + (code >> 6), bg + (code >> 6), color, color); break;
          default:   set(0, 0, 0, 0); break; /* Invalid modes are black, foreground stays */
        }
      }

      void set_mode(uint8_t d011, uint8_t d016)
      {
        const uint8_t wanted = static_cast<uint8_t>((d011 & 0x60) | (d016 & 0x10));
        mcm_late = (d016 & 0x10) != 0;
        if (wanted == mode) return;
        mode = wanted;
        colors();
      }

      void draw(uint8_t * out, uint8_t * fore, uint8_t d011, uint8_t d016)
      {
        const uint8_t wanted = static_cast<uint8_t>((d011 & 0x60) | (d016 & 0x10));
        const bool split = wanted != mode;
        for (int i = 0; i < 8; i++) {
          if (split && (i == 4 || i == 6)) {
            /* MCM and rising ECM or BMM reach pixel 4, falling ones pixel 6 */
            mode = (i == 4) ? static_cast<uint8_t>((mode & 0x60) | wanted) : wanted;
            colors();
          }
          if (split && i == 7) {
            const bool mcm = (mode & 0x10) != 0;
            if (mcm && !mcm_late) pair_start = false;
            mcm_late = mcm;
          }
          if (i == xscroll) {
            shift = stage[1];
            pair_start = true;
            colors();
          }
          const bool multi = (mode & 0x20) != 0 || (shift.color & 0x08) != 0;
          if (mcm_late && multi) {
            if (pair_start) pixel = shift.bits >> 6;
          } else {
            pixel = (shift.bits & 0x80) ? (multi ? 2 : 3) : 0;
          }
          shift.bits = static_cast<uint8_t>(shift.bits << 1);
          pair_start = !pair_start;
          out[i] = pal[pixel];
          fore[i] = pixel >> 1;
        }
      }

      /* End of a cycle: move the stages up, a fetched cell enters */
      void load(const Cell & cell, bool fetched, uint8_t d016)
      {
        stage[1] = stage[0];
        if (fetched) {
          stage[0] = cell;
          xscroll = d016 & 7;
        } else {
          stage[0].bits = 0;
        }
      }
    };

    /* g-access in display state */
    data_t fetch_graphics(uint8_t d011, uint8_t d018, uint8_t code) const
    {
      addr_t at;
      if (d011 & 0x20) {
        at = static_cast<addr_t>(((d018 & 0x08) << 10) | (vc_ << 3) | rc_);
      } else {
        at = static_cast<addr_t>(((d018 & 0x0e) << 10) | (code << 3) | rc_);
      }
      if (d011 & 0x40) at &= 0x39ff; /* ECM holds address bits 9 and 10 low */
      return mmu_->vic_read(at);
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
    bool vborder_ = true;      /* Vertical border as display and main border see it */
    bool vborder_set_ = true;  /* Its flip-flop, taken over at the left compare */
    bool main_ = true;
    Sequencer seq_;
    uint8_t opcode_ = 0xff;    /* Byte on the CPU bus while a late bad line halts the CPU */

    /* Line in progress */
    uint16_t vc_ = 0;
    uint8_t vmli_ = 0;
    uint8_t ba_low_ = 0;       /* Cycles since the bad line pulled BA */
    bool edge_ = true;         /* Main border flip-flop as the output sees it, one chunk late */
    uint8_t pix_[kVicLineW] = { 0 };   /* Color, or kRegColor and a register */
    uint8_t fore_[kVicLineW] = { 0 };  /* Foreground */
    uint8_t bord_[kVicLineW] = { 0 };  /* Main border */
    uint8_t reg_col_[5][kChunks + 1] = { { 0 } }; /* $d020-$d024 per chunk */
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

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_lines.h
 * Per raster line picture capture for the VIC-II (C64 display builds only)
 *
 * Mos6569 steps VicLines through every cycle with its registers, bad line, BA and sprite DMA
 * state: VC/VMLI/RC and the display or idle state, c-, g- and s-accesses, graphics and sprite
 * sequencers, border flip-flops. Each cycle gives 8 pixels and the collision bits, the end of
 * a line merges the layers into 384 color indices. Two frame buffers swap at the frame wrap,
 * vic_render() copies the finished one.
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
#include "vic_fetch.h"
#include "vic_timing.h"

namespace usbsid {

constexpr int kVicLineW   = 384;  /* Frame width in pixels */
constexpr int kVicLineH   = 272;  /* Frame height in lines */
constexpr int kVicLineTop = 15;   /* Raster line of frame row 0 */

/** @brief Collision bits of one cycle, one bit per sprite */
struct VicCollisions {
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

#if US_DEBUGGER
    /**
     * @brief Last finished frame with the lines drawn since on top, false before one exists
     *
     * @param raster  line in progress, left out
     * @param lines   lines of a frame
     */
    bool so_far(uint16_t raster, uint16_t lines, std::vector<uint8_t> & to) const
    {
      if (!ready_) return false;
      to = frame_[cur_ ^ 1];
      for (uint16_t r = 0; collecting_ && r < raster; r++) {
        const int row = static_cast<int>(r) + (r < kVicLineTop ? lines : 0) - kVicLineTop;
        if (row >= kVicLineH) continue;
        const size_t at = static_cast<size_t>(row) * kVicLineW;
        std::memcpy(to.data() + at, frame_[cur_].data() + at, kVicLineW);
      }
      return true;
    }
#endif

    /** @brief Start a line */
    void begin_line(uint16_t raster)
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
          for (SpriteSequencer & s : sprite_) s = SpriteSequencer();
          pending_ = active_ = 0;
          written_ = true;
          std::memset(mat_, 0, sizeof(mat_));
          std::memset(col_, 0, sizeof(col_));
        }
      }
      if (!collecting_) return;
      vc_ = vcbase_;
      vmli_ = 0;
      edge_ = main_;
    }

    /** @brief Byte of a CPU access to a VIC register, on the bus for the rest of the cycle */
    void note_bus(uint8_t value) { bus_ = value; }
    void note_write(uint8_t reg, uint8_t value)
    {
      bus_ = value;
      written_ = true;
      dot_ = reg;
    }

    /** @brief Read of a collision register: it stays clear for one and a half cycles, hits in there are lost */
    void note_clear(uint8_t value, bool sprite_sprite)
    {
      bus_ = value;
      lost_[sprite_sprite ? 0 : 1] = 12;
    }

    /**
     * @brief One cycle of the current line: memory accesses, border flip-flops and 8 pixels
     *
     * @param t  timing of the model
     * @param raster  line number
     * @param c  cycle, 1 based
     * @param regs  registers as this cycle sees them
     * @param bad  bad line condition in this cycle
     * @param ba_low  BA is low in this cycle
     * @param sprites  sprite DMA state after this cycle
     */
    VicCollisions step(const VicTiming & t, uint16_t raster, uint16_t c, const uint8_t * regs, bool bad,
                       bool ba_low, const VicSprites & sprites)
    {
      if (!collecting_ || mmu_ == nullptr || ram_ == nullptr) return VicCollisions();
      const uint8_t d011 = regs[0x11];

      /* Sprite accesses. slot counts cycles from the pointer access of sprite 0 */
      const int slot = c - t.sprite_fetch + (c < t.sprite_fetch ? t.cycles_per_line : 0);
      fetch_sprites(slot, regs[0x18], sprites);

      /* First clock phase. g-access in cycles 16-55, display or idle as the cycle before left it */
      const bool g = c >= 16 && c <= 55;
      const bool disp = g && display_;
      Cell cell = { 0, 0, 0 };
      if (disp) {
        cell.code = mat_[vmli_];
        cell.color = col_[vmli_];
        cell.bits = vic_fetch_graphics(*mmu_, t, d011, d011_late_, regs[0x18], cell.code, vc_, rc_);
        /* VC and VMLI count only in display state */
        vc_ = static_cast<uint16_t>((vc_ + 1) & 0x3ff);
        vmli_++;
      } else if (g) {
        /* Idle access, matrix and color read as zero */
        cell.bits = vic_fetch_idle_graphics(*mmu_, t, d011, d011_late_, bad);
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
       * reg_col_[n][j] holds for the last 7 pixels of chunk j - 1 and pixel 0 of chunk j
       * 8565 and 8562 resolve 8 pixels of chunk j - 1, first one is light grey in the written color */
      if (c >= 13 && c <= 13 + kChunks) {
        for (int n = 0; n < 5; n++) reg_col_[n][c - 13] = regs[0x20 + n] & 0x0f;
        dots_[c - 13] = dot_;
      }
      if (c >= 14 && c < 14 + kChunks) {
        const int x = (c - 14) * 8;
        seq_.draw(pix_ + x, fore_ + x, d011, regs[0x16], t);
        std::memset(bord_ + x, edge_ ? 1 : 0, 8);
        edge_ = main_;
        if (!csel) bord_[x + 7] = edge_ ? 1 : 0;
      } else {
        seq_.set_mode(d011, regs[0x16]);
      }
      const VicCollisions hits = draw_sprites(t, c, slot - 1, regs, sprites);
      for (uint8_t & lost : lost_) lost = static_cast<uint8_t>(lost > 8 ? lost - 8 : 0);
      dot_ = 0;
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
      ba_low_ = ba_low ? static_cast<uint8_t>(std::min(ba_low_ + 1, 4)) : 0;
      if (bad && c >= 15 && c <= 54) {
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
      d011_late_ = d011;
      return hits;
    }

    /**
     * @brief Finish a line: merge graphics, sprites and border
     *
     * @param raster  line number
     * @param t  timing of the model
     */
    void end_line(uint16_t raster, const VicTiming & t)
    {
      if (!collecting_) return;
      const uint16_t lines = t.lines_per_frame;

      /* Border over everything
       * Lines above the first row follow the last raster line on screen (NTSC lower border) */
      const int row = static_cast<int>(raster) + (raster < kVicLineTop ? lines : 0) - kVicLineTop;
      if (row < kVicLineH) {
        uint8_t * out = frame_[cur_].data() + static_cast<size_t>(row) * kVicLineW;
        for (int x = 0; x < kVicLineW; x++) {
          const uint8_t p = bord_[x] ? kRegColor : (spr_[x] != kNoSprite) ? spr_[x] : pix_[x];
          if ((p & kRegColor) == 0) out[x] = p;
          else if (!t.hmos) out[x] = reg_col_[p & 7][(x + 7) / 8];
          else if ((x & 7) == 0 && dots_[x / 8 + 1] == 0x20 + (p & 7)) out[x] = kGreyDot;
          else out[x] = reg_col_[p & 7][x / 8 + 1];
        }
        last_border_ = reg_col_[0][kChunks];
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
    }

  private:
    static constexpr int kChunks = 48;

    /* Pixel value that stands for a color register: this bit plus the offset from $d020 */
    static constexpr uint8_t kRegColor = 0x10;
    static constexpr uint8_t kNoSprite = 0xff;
    static constexpr uint8_t kGreyDot = 0x0f;

    /* First register kept one cycle late for sprites */
    static constexpr int kLate = 0x1b;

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

      /**
       * @brief Draw 8 pixels
       *
       * Colors: MCM and rising ECM or BMM from pixel 4, falling ones from pixel 6. Pixel pairs
       * follow MCM at pixel 7. On a 6569 BMM falls at pixel 5 with ECM or MCM set, and MCM falls
       * one pixel later with ECM set: colors at 5, pairs after pixel 7
       * On 8565 and 8562 ECM and BMM change behind pixel 7
       */
      void draw(uint8_t * out, uint8_t * fore, uint8_t d011, uint8_t d016, const VicTiming & t)
      {
        const uint8_t wanted = static_cast<uint8_t>((d011 & 0x60) | (d016 & 0x10));
        if (wanted == mode) {
          pixels(out, fore, 0, 8);
          return;
        }
        if (t.hmos) {
          pixels(out, fore, 0, 4);
          mode = static_cast<uint8_t>((mode & 0x60) | (wanted & 0x10));
          colors();
          pixels(out, fore, 4, 7);
          pairs_follow_mcm();
          pixels(out, fore, 7, 8);
          mode = wanted;
          colors();
          return;
        }
        const bool is_6569 = t.cycles_per_line == 63;
        const uint8_t cleared = is_6569 ? static_cast<uint8_t>(mode & ~wanted) : 0;
        const bool bmm_at_5 = (cleared & 0x20) != 0 && (mode & 0x50) != 0;
        const bool mcm_at_5 = (cleared & 0x10) != 0 && (mode & 0x40) != 0;
        const uint8_t at_5 = static_cast<uint8_t>((bmm_at_5 ? 0x20 : 0) | (mcm_at_5 ? 0x10 : 0));
        pixels(out, fore, 0, 4);
        mode = static_cast<uint8_t>((mode & (mcm_at_5 ? 0x70 : 0x60)) | wanted);
        colors();
        pixels(out, fore, 4, 5);
        mode = static_cast<uint8_t>(mode & ~at_5);
        colors();
        pixels(out, fore, 5, 6);
        mode = wanted;
        colors();
        pixels(out, fore, 6, 7);
        if (!mcm_at_5) pairs_follow_mcm();
        pixels(out, fore, 7, 8);
        if (mcm_at_5) mcm_late = false;
      }

      void pairs_follow_mcm(void)
      {
        const bool mcm = (mode & 0x10) != 0;
        if (mcm && !mcm_late) pair_start = false;
        mcm_late = mcm;
      }

      /* Draw pixels first to end - 1 of the 8, mode bits stay */
      US_ALWAYS_INLINE void pixels(uint8_t * out, uint8_t * fore, int first, int end)
      {
        for (int i = first; i < end; i++) {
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

    /**
     * @brief Shift register of one sprite
     *
     * An X match starts it. The accesses of the sprite hold it, clear it and load the row fetched,
     * an X position past them shows that row on the same line
     */
    struct SpriteSequencer {
      uint8_t pointer = 0;
      uint8_t data[3] = { 0, 0, 0 };
      uint32_t shift = 0;
      uint8_t pixel = 0;      /* Value at the output: 0 none, 1 $d025, 2 own color, 3 $d026 */
      bool active = false;
      bool halt = false;
      bool step_x = true;     /* X expansion flip-flop */
      bool pair_start = true; /* Multicolor flip-flop */
      uint16_t x = 0;         /* X position as the compare sees it, one cycle late */

      uint8_t next(bool multi, bool wide, bool hmos)
      {
        if (!active) return 0;
        if (shift == 0 && pixel == 0) {
          active = false;
          return 0;
        }
        if (!halt) {
          if (step_x) {
            if (!multi) {
              /* 8565 and 8562 finish a pair cut by a mode change first */
              if (pair_start || !hmos) pixel = static_cast<uint8_t>((shift >> 22) & 2);
              else pair_start = true;
            } else {
              if (pair_start) pixel = static_cast<uint8_t>((shift >> 22) & 3);
              pair_start = !pair_start;
            }
            shift = (shift << 1) & 0xffffff;
          }
          step_x = !wide || !step_x;
        }
        return pixel;
      }

      /* 8565 and 8562: a multicolor pair that starts as the first data byte arrives takes its low bit
       * from bit 7 of its pointer, on the bus before it. Accesses hold that pair for 8 pixels */
      void race_pointer(void)
      {
        if (active && step_x && pair_start && shift != 0) {
          shift = (shift & ~0x400000u) | (static_cast<uint32_t>(pointer & 0x80) << 15);
        }
      }
    };

    /**
     * @brief s-accesses: second clock phase of the cycle before, first phase of this one
     *
     * The pointer is read on every line. Without DMA the data accesses return the idle byte in the
     * first phase and the CPU bus in the second, as do those before BA was low for 3 cycles
     */
    void fetch_sprites(int slot, uint8_t d018, const VicSprites & sprites)
    {
      const auto read = [&](int n, int b) {
        const int at = sprite_[n].pointer * 64 + ((sprites.mcbase[n] + b) & 63);
        return mmu_->vic_read(static_cast<addr_t>(at));
      };
      if (slot >= 1 && slot <= 16) {
        const int n = (slot - 1) >> 1;
        const bool own = ((sprites.dma >> n) & 1) != 0 && ba_low_ > 3;
        const int b = ((slot - 1) & 1) ? 2 : 0;
        sprite_[n].data[b] = own ? read(n, b) : bus_;
      }
      bus_ = 0xff;
      if (slot < 16) {
        const int n = slot >> 1;
        if ((slot & 1) == 0) {
          sprite_[n].pointer = mmu_->vic_read(static_cast<addr_t>(((d018 & 0xf0) << 6) + 0x3f8 + n));
        } else {
          sprite_[n].data[1] = ((sprites.dma >> n) & 1) ? read(n, 1) : mmu_->vic_read(0x3fff);
        }
      }
    }

    /**
     * @brief 8 pixels of all sprites, output runs one cycle behind the accesses
     *
     * A register write shows inside the sprite: colors from pixel 1 on, X expansion and priority
     * from pixel 6, multicolor from pixel 7, X position from the following cycle
     * On 8565 and 8562 colors come one pixel earlier, that pixel is light grey, multicolor from pixel 6
     *
     * @param slot  sprite access slot of the cycle before
     */
    VicCollisions draw_sprites(const VicTiming & t, uint16_t c, int slot, const uint8_t * regs,
                               const VicSprites & sprites)
    {
      VicCollisions hits;
      const bool shown = c >= 14 && c < 14 + kChunks;
      const int column = (c - 14) * 8;
      if (shown) std::memset(spr_ + column, kNoSprite, 8);

      /* X position of the first pixel, 0 lies in cycle 15 */
      const int before = (c == 1) ? t.cycles_per_line : c - 1;
      int xpos = (before - 14) * 8;
      if (before < 14) xpos += (t.cycles_per_line == 63) ? 504 : 512;
      else if (t.cycles_per_line == 65 && before >= 63) xpos -= 8; /* X stands still for one cycle */

      const uint8_t pending = (before == t.sprite_display) ? sprites.display : pending_;
      /* Sprites with something to do: shifting, own accesses, X match in this cycle */
      uint8_t busy = active_, match = 0;
      if (slot >= 0 && slot < 16) busy |= static_cast<uint8_t>(1u << (slot >> 1));
      for (int n = 0; ((pending_ | pending) >> n) != 0; n++) {
        if (((sprite_[n].x ^ xpos) & 0x1f8) == 0) match |= static_cast<uint8_t>((pending_ | pending) & (1u << n));
      }
      busy |= match;

      uint8_t mask[8] = { 0 }, color[8] = { 0 };
      bool front[8] = { false };
      bool any = false;
      for (int n = 7; n >= 0 && busy != 0; n--) {
        const uint8_t bit = static_cast<uint8_t>(1u << n);
        if ((busy & bit) == 0) continue;
        SpriteSequencer & s = sprite_[n];
        const bool pointer = slot == 2 * n;
        const bool load = slot == 2 * n + 1;
        const auto on = [n](uint8_t reg) { return ((reg >> n) & 1) != 0; };
        bool behind = on(late_[0x1b - kLate]), multi = on(late_[0x1c - kLate]), wide = on(late_[0x1d - kLate]);
        const bool plain = !pointer && !load && !written_ && (match & bit) == 0;
        for (int i = 0; i < 8; i++) {
          if (!plain) {
            if (i == 2) {
              if (load) s.active = false;
              else if (pointer && multi && t.hmos) s.race_pointer();
            }
            if (pointer && i == 3) s.halt = true;
            if (load && i == 4) s.shift = static_cast<uint32_t>((s.data[0] << 16) | (s.data[1] << 8) | s.data[2]);
            if (i == 6) {
              behind = on(regs[0x1b]);
              wide = on(regs[0x1d]);
              /* Mode change in the second half of a wide pixel: hires starts over, multicolor flips */
              if (t.hmos && multi != on(regs[0x1c])) {
                multi = !multi;
                if (!s.step_x) s.pair_start = !multi || !s.pair_start;
              }
            }
            if (i == 7) {
              if (load) s.halt = false;
              /* A mode change clears the multicolor flip-flop, a pair starts with the step after this one */
              if (multi != on(regs[0x1c])) s.pair_start = false;
              multi = on(regs[0x1c]);
            }
            /* Display switches on at pixel 4, on 6569R1 in time for a match of pixel 3: starts one late */
            const bool match_3 = i == 4 && t.quirk == VicQuirk::First6569 && s.x == xpos + 3 && !(pending_ & bit);
            if (!s.active && !s.halt && (s.x == xpos + i || match_3) && ((i < 4 ? pending_ : pending) & bit)) {
              s.active = s.step_x = s.pair_start = true;
            }
          }
          const uint8_t pixel = s.next(multi, wide, t.hmos);
          if (pixel == 0) continue;
          /* Lowest sprite wins, its own priority bit picks sprite or graphics */
          const int reg = (pixel == 2) ? 0x27 + n : (pixel == 1) ? 0x25 : 0x26;
          any = true;
          mask[i] |= bit;
          if (i != 0) color[i] = regs[reg] & 0x0f;
          else if (t.hmos) color[i] = dot_ == reg ? kGreyDot : regs[reg] & 0x0f;
          else color[i] = late_[reg - kLate] & 0x0f;
          front[i] = !behind;
        }
        active_ = static_cast<uint8_t>(s.active ? (active_ | bit) : (active_ & ~bit));
      }
      pending_ = pending;
      if (written_) {
        written_ = false;
        for (int n = 0; n < 8; n++) {
          sprite_[n].x = static_cast<uint16_t>(regs[2 * n] | (((regs[0x10] >> n) & 1) << 8));
        }
        std::memcpy(late_, regs + kLate, sizeof(late_));
      }
      if (!any) return hits;

      for (int i = 0; i < 8; i++) {
        if (mask[i] == 0) continue;
        const bool fore = shown && fore_[column + i] != 0;
        if (i >= lost_[0] && (mask[i] & (mask[i] - 1))) hits.sprite_sprite |= mask[i];
        if (i >= lost_[1] && fore && !bord_[column + i]) hits.sprite_data |= mask[i];
        if (shown && (front[i] || !fore)) spr_[column + i] = color[i];
      }
      return hits;
    }

    const Mmu * mmu_;
    const Ram * ram_;
    std::vector<uint8_t> frame_[2];
    int cur_ = 0;
    bool ready_ = false;
    bool collecting_ = false;
    uint8_t last_border_ = 0;

    /* State the chip carries from line to line */
    uint16_t vcbase_ = 0;
    uint8_t rc_ = 0;
    bool display_ = false;
    bool vborder_ = true;      /* Vertical border as display and main border see it */
    bool vborder_set_ = true;  /* Its flip-flop, taken over at the left compare */
    bool main_ = true;
    Sequencer seq_;
    SpriteSequencer sprite_[8];
    uint8_t pending_ = 0;      /* Sprites that start on X match */
    uint8_t active_ = 0;       /* Sprites with a running shift register */
    bool written_ = true;      /* Registers written, copies one cycle late follow */
    uint8_t dot_ = 0;          /* Register written before this cycle, 0 for none */
    uint8_t late_[0x2f - kLate] = { 0 }; /* $d01b-$d02e one cycle late */
    uint8_t lost_[2] = { 0 };  /* Pixels a read keeps $d01e and $d01f clear for */
    uint8_t d011_late_ = 0;    /* $d011 as the cycle before saw it */
    uint8_t ba_low_ = 0;       /* Cycles since BA went low, 4 at most */
    uint8_t bus_ = 0xff;       /* Byte of the last CPU access to the VIC in this cycle */
    uint8_t opcode_ = 0xff;    /* Byte on the CPU bus while a late bad line halts the CPU */

    /* Line in progress */
    uint16_t vc_ = 0;
    uint8_t vmli_ = 0;
    bool edge_ = true;         /* Main border flip-flop as the output sees it, one chunk late */
    uint8_t pix_[kVicLineW] = { 0 };   /* Color, or kRegColor and a register */
    uint8_t fore_[kVicLineW] = { 0 };  /* Foreground */
    uint8_t spr_[kVicLineW] = { 0 };   /* Sprite color or kNoSprite */
    uint8_t bord_[kVicLineW] = { 0 };  /* Main border */
    uint8_t reg_col_[5][kChunks + 1] = { { 0 } }; /* $d020-$d024 per chunk */
    uint8_t dots_[kChunks + 1] = { 0 }; /* Register written before that chunk */
    uint8_t mat_[40] = { 0 };
    uint8_t col_[40] = { 0 };
};

} /* namespace usbsid */

#endif /* US_C64_DISPLAY */

#endif /* _US_VIC_VIC_LINES_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * vic_render.cpp
 * VIC-II picture renderer: color index frame from VIC registers, screen, character and sprite memory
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

#include "vic_render.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

/* Shared memory pictures for kitty graphics need POSIX shm, other platforms send inline */
#if (defined(__unix__) || defined(__APPLE__)) && !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#define USBSID_KITTY_SHM_OK 1
#else
#define USBSID_KITTY_SHM_OK 0
#endif

#include "screen_text.h"

namespace usbsid {

namespace {

constexpr int kSpriteX0 = 24;  /* sprite X of the first display column */
constexpr int kSpriteY0 = 50;  /* sprite Y of the first display line */

struct Regs {
  data_t d011, d016, d018;
  addr_t screen, chars, bitmap;  /* bank relative */
  uint8_t bg[4];
  bool bmm, ecm, mcm;
};

/* Window of the picture, color per pixel and whether it counts as foreground for sprite priority */
struct Window {
  uint8_t color[kVicDisplayW * kVicDisplayH];
  uint8_t fore[kVicDisplayW * kVicDisplayH];
};

void put_px(Window & w, int x, int y, uint8_t color, bool fore)
{
  const int at = y * kVicDisplayW + x;
  w.color[at] = color;
  w.fore[at] = fore ? 1 : 0;
}

/* Graphics of the window before scroll, source coordinates are 0-319 and 0-199 */
void draw_graphics(Machine & machine, const Regs & r, Window & w)
{
  Mmu & mmu = machine.mmu();
  Ram & ram = machine.ram();
  const bool invalid = (r.ecm && (r.bmm || r.mcm));

  for (int row = 0; row < 25; row++) {
    for (int col = 0; col < 40; col++) {
      const int cell = row * 40 + col;
      const data_t code = mmu.vic_read(static_cast<addr_t>(r.screen + cell));
      const uint8_t color = static_cast<uint8_t>(ram.read_color(static_cast<addr_t>(cell)) & 0x0f);
      for (int line = 0; line < 8; line++) {
        const int y = row * 8 + line;
        const int x0 = col * 8;
        if (r.bmm) {
          addr_t at = static_cast<addr_t>(r.bitmap + cell * 8 + line);
          if (r.ecm) at &= 0xf9ff; /* ECM holds address bits 9 and 10 low */
          const data_t bits = mmu.vic_read(at);
          if (!r.mcm) {
            for (int i = 0; i < 8; i++) {
              const bool on = (bits & (0x80 >> i)) != 0;
              put_px(w, x0 + i, y, on ? (code >> 4) : (code & 0x0f), on);
            }
          } else {
            for (int i = 0; i < 4; i++) {
              const int pair = (bits >> (6 - 2 * i)) & 3;
              uint8_t c = r.bg[0];
              if (pair == 1) c = code >> 4;
              else if (pair == 2) c = code & 0x0f;
              else if (pair == 3) c = color;
              put_px(w, x0 + 2 * i, y, c, pair >= 2);
              put_px(w, x0 + 2 * i + 1, y, c, pair >= 2);
            }
          }
          continue;
        }
        /* Text: ECM leaves 64 glyphs and takes background from the code */
        const int glyph = r.ecm ? (code & 0x3f) : code;
        const data_t bits = mmu.vic_read(static_cast<addr_t>(r.chars + glyph * 8 + line));
        if (r.mcm && (color & 0x08)) {
          for (int i = 0; i < 4; i++) {
            const int pair = (bits >> (6 - 2 * i)) & 3;
            uint8_t c = r.bg[0];
            if (pair == 1) c = r.bg[1];
            else if (pair == 2) c = r.bg[2];
            else if (pair == 3) c = color & 0x07;
            put_px(w, x0 + 2 * i, y, c, pair >= 2);
            put_px(w, x0 + 2 * i + 1, y, c, pair >= 2);
          }
        } else {
          const uint8_t bg = r.ecm ? r.bg[(code >> 6) & 3] : r.bg[0];
          for (int i = 0; i < 8; i++) {
            const bool on = (bits & (0x80 >> i)) != 0;
            put_px(w, x0 + i, y, on ? color : bg, on);
          }
        }
      }
    }
  }
  /* Invalid mode is black, foreground stays */
  if (invalid) std::fill(std::begin(w.color), std::end(w.color), static_cast<uint8_t>(0));
}

void draw_sprites(Machine & machine, const Regs & r, Window & w)
{
  Mos6569 & vic = machine.vic();
  Mmu & mmu = machine.mmu();
  const data_t enable = vic.peek(0x15);
  const data_t msb = vic.peek(0x10);
  const data_t expand_y = vic.peek(0x17);
  const data_t behind = vic.peek(0x1b);
  const data_t multi = vic.peek(0x1c);
  const data_t expand_x = vic.peek(0x1d);
  const uint8_t mc1 = vic.peek(0x25) & 0x0f;
  const uint8_t mc2 = vic.peek(0x26) & 0x0f;

  /* Sprite 0 first, a pixel belongs to the lowest sprite: fore bit 1 marks it taken */
  for (int n = 0; n < 8; n++) {
    if (!(enable & (1 << n))) continue;
    const int sx = (vic.peek(static_cast<uint8_t>(2 * n)) | ((msb & (1 << n)) ? 0x100 : 0)) - kSpriteX0;
    const int sy = vic.peek(static_cast<uint8_t>(2 * n + 1)) - kSpriteY0;
    const uint8_t own = vic.peek(static_cast<uint8_t>(0x27 + n)) & 0x0f;
    const bool xs = (expand_x & (1 << n)) != 0;
    const bool ys = (expand_y & (1 << n)) != 0;
    const bool mc = (multi & (1 << n)) != 0;
    const bool back = (behind & (1 << n)) != 0;
    const addr_t data = static_cast<addr_t>(
      mmu.vic_read(static_cast<addr_t>(r.screen + 0x3f8 + n)) * 64);

    for (int row = 0; row < 21; row++) {
      for (int dy = 0; dy < (ys ? 2 : 1); dy++) {
        const int y = sy + row * (ys ? 2 : 1) + dy;
        if (y < 0 || y >= kVicDisplayH) continue;
        for (int b = 0; b < 3; b++) {
          const data_t bits = mmu.vic_read(static_cast<addr_t>(data + row * 3 + b));
          const int steps = mc ? 4 : 8;
          for (int i = 0; i < steps; i++) {
            uint8_t c;
            if (mc) {
              const int pair = (bits >> (6 - 2 * i)) & 3;
              if (pair == 0) continue;
              c = (pair == 1) ? mc1 : (pair == 2) ? own : mc2;
            } else {
              if (!(bits & (0x80 >> i))) continue;
              c = own;
            }
            const int width = (mc ? 2 : 1) * (xs ? 2 : 1);
            const int x = sx + (b * 8 + i * (mc ? 2 : 1)) * (xs ? 2 : 1);
            for (int px = 0; px < width; px++) {
              const int xx = x + px;
              if (xx < 0 || xx >= kVicDisplayW) continue;
              const int at = y * kVicDisplayW + xx;
              if (w.fore[at] & 2) continue;
              w.fore[at] |= 2;
              if (back && (w.fore[at] & 1)) continue;
              w.color[at] = c;
            }
          }
        }
      }
    }
  }
}

} /* namespace */

void vic_line_capture(Machine & machine, bool on)
{
  machine.vic().set_line_capture(on, &machine.mmu(), &machine.ram());
}

std::vector<uint8_t> vic_render(Machine & machine)
{
  Mos6569 & vic = machine.vic();
  /* Captured frame of the running VIC when line capture has finished one */
  const uint8_t * lines = vic.line_frame();
  if (lines != nullptr) {
    return std::vector<uint8_t>(lines, lines + static_cast<size_t>(kVicFrameW) * kVicFrameH);
  }
  Regs r;
  r.d011 = vic.peek(0x11);
  r.d016 = vic.peek(0x16);
  r.d018 = vic.peek(0x18);
  r.bmm = (r.d011 & 0x20) != 0;
  r.ecm = (r.d011 & 0x40) != 0;
  r.mcm = (r.d016 & 0x10) != 0;
  r.screen = static_cast<addr_t>(((r.d018 >> 4) & 0x0f) << 10);
  r.chars = static_cast<addr_t>(((r.d018 >> 1) & 0x07) << 11);
  r.bitmap = static_cast<addr_t>((r.d018 & 0x08) ? 0x2000 : 0);
  for (int i = 0; i < 4; i++) r.bg[i] = vic.peek(static_cast<uint8_t>(0x21 + i)) & 0x0f;
  const uint8_t border = vic.peek(0x20) & 0x0f;

  std::vector<uint8_t> frame(static_cast<size_t>(kVicFrameW) * kVicFrameH, border);
  /* Display off: border color everywhere, no sprites either */
  if (!(r.d011 & 0x10)) return frame;

  static Window w;
  std::fill(std::begin(w.color), std::end(w.color), r.bg[0]);
  std::fill(std::begin(w.fore), std::end(w.fore), static_cast<uint8_t>(0));

  /* Fine scroll moves graphics only, defaults are 0 across and 3 down */
  static Window g;
  draw_graphics(machine, r, g);
  const int dx = r.d016 & 0x07;
  const int dy = (r.d011 & 0x07) - 3;
  for (int y = 0; y < kVicDisplayH; y++) {
    for (int x = 0; x < kVicDisplayW; x++) {
      const int sx = x - dx;
      const int sy = y - dy;
      if (sx < 0 || sx >= kVicDisplayW || sy < 0 || sy >= kVicDisplayH) continue;
      const int to = y * kVicDisplayW + x;
      const int from = sy * kVicDisplayW + sx;
      w.color[to] = g.color[from];
      w.fore[to] = g.fore[from];
    }
  }
  draw_sprites(machine, r, w);

  /* 38 column and 24 row windows, border color over the edges */
  const bool cols38 = (r.d016 & 0x08) == 0;
  const bool rows24 = (r.d011 & 0x08) == 0;
  for (int y = 0; y < kVicDisplayH; y++) {
    if (rows24 && (y < 4 || y >= kVicDisplayH - 4)) continue;
    for (int x = 0; x < kVicDisplayW; x++) {
      if (cols38 && (x < 7 || x >= kVicDisplayW - 9)) continue;
      frame[static_cast<size_t>(y + kVicBorderY) * kVicFrameW + static_cast<size_t>(x + kVicBorderX)] =
        w.color[y * kVicDisplayW + x];
    }
  }
  return frame;
}

std::string vic_frame_ppm(const std::vector<uint8_t> & frame)
{
  char head[40];
  const int n = snprintf(head, sizeof(head), "P6\n%d %d\n255\n", kVicFrameW, kVicFrameH);
  std::string out(head, static_cast<size_t>(n));
  out.reserve(out.size() + frame.size() * 3);
  for (uint8_t index : frame) {
    const uint8_t * rgb = c64_color_rgb(index);
    out.append(reinterpret_cast<const char *>(rgb), 3);
  }
  return out;
}

std::vector<std::string> vic_halfblock(const std::vector<uint8_t> & frame, int cols, int background)
{
  std::vector<std::string> rows;
  if (cols < 16 || cols > kVicDisplayW) return rows;
  if (frame.size() < static_cast<size_t>(kVicFrameW) * kVicFrameH) return rows;
  /* 320 x 200 keeps its shape: 16 columns per 5 rows */
  const int text_rows = cols * 5 / 16;
  const int halves = 2 * text_rows;

  /* Commonest color of the pixel box behind one half block */
  const auto pick = [&](int c, int half) -> uint8_t {
    const int x0 = c * kVicDisplayW / cols;
    const int x1 = std::max(x0 + 1, (c + 1) * kVicDisplayW / cols);
    const int y0 = half * kVicDisplayH / halves;
    const int y1 = std::max(y0 + 1, (half + 1) * kVicDisplayH / halves);
    int count[16] = { 0 };
    for (int y = y0; y < y1; y++) {
      for (int x = x0; x < x1; x++) {
        count[frame[static_cast<size_t>(y + kVicBorderY) * kVicFrameW +
                    static_cast<size_t>(x + kVicBorderX)] & 0x0f]++;
      }
    }
    /* A quarter of the box in non-background colors keeps text and thin lines readable */
    const int total = (y1 - y0) * (x1 - x0);
    const int ink = total - count[background & 0x0f];
    int best = -1;
    for (int i = 0; i < 16; i++) {
      if (ink * 4 >= total && ink > 0 && i == (background & 0x0f)) continue;
      if (best < 0 || count[i] > count[best]) best = i;
    }
    return static_cast<uint8_t>(best);
  };

  for (int tr = 0; tr < text_rows; tr++) {
    std::string line;
    int fg = -1, bg = -1;
    char buf[40];
    for (int c = 0; c < cols; c++) {
      const uint8_t top = pick(c, tr * 2);
      const uint8_t bottom = pick(c, tr * 2 + 1);
      if (top != fg) {
        const uint8_t * rgb = c64_color_rgb(top);
        snprintf(buf, sizeof(buf), "\x1b[38;2;%u;%u;%um", rgb[0], rgb[1], rgb[2]);
        line += buf;
        fg = top;
      }
      if (bottom != bg) {
        const uint8_t * rgb = c64_color_rgb(bottom);
        snprintf(buf, sizeof(buf), "\x1b[48;2;%u;%u;%um", rgb[0], rgb[1], rgb[2]);
        line += buf;
        bg = bottom;
      }
      line += "\xe2\x96\x80";
    }
    line += "\x1b[0m";
    rows.push_back(std::move(line));
  }
  return rows;
}

const char * pixel_mode_name(PixelMode mode)
{
  switch (mode) {
    case PixelMode::Half: return "half";
    case PixelMode::Braille: return "braille";
    case PixelMode::Kitty: return "kitty";
    default: return "auto";
  }
}

bool pixel_mode_parse(const std::string & name, PixelMode & mode)
{
  for (PixelMode m : { PixelMode::Auto, PixelMode::Half, PixelMode::Braille, PixelMode::Kitty }) {
    if (name == pixel_mode_name(m)) { mode = m; return true; }
  }
  return false;
}

int picture_min_cols(PixelMode mode)
{
  return mode == PixelMode::Half ? 80 : 48;
}

int picture_max_cols(PixelMode mode)
{
  return mode == PixelMode::Braille ? 160 : kVicDisplayW;
}

namespace {

uint8_t frame_at(const std::vector<uint8_t> & frame, int x, int y)
{
  return frame[static_cast<size_t>(y + kVicBorderY) * kVicFrameW + static_cast<size_t>(x + kVicBorderX)] & 0x0f;
}

/* Color for a 24-bit foreground or background escape */
void add_color(std::string & line, bool foreground, uint8_t index)
{
  char buf[40];
  const uint8_t * rgb = c64_color_rgb(index);
  snprintf(buf, sizeof(buf), "\x1b[%d;2;%u;%u;%um", foreground ? 38 : 48, rgb[0], rgb[1], rgb[2]);
  line += buf;
}

int rgb_distance(uint8_t a, uint8_t b)
{
  const uint8_t * p = c64_color_rgb(a);
  const uint8_t * q = c64_color_rgb(b);
  int d = 0;
  for (int i = 0; i < 3; i++) d += (p[i] - q[i]) * (p[i] - q[i]);
  return d;
}

const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

} /* namespace */

std::vector<std::string> vic_braille(const std::vector<uint8_t> & frame, int cols, int background)
{
  std::vector<std::string> rows;
  if (cols < 16 || cols > kVicDisplayW / 2) return rows;
  if (frame.size() < static_cast<size_t>(kVicFrameW) * kVicFrameH) return rows;
  const int text_rows = cols * 5 / 16;
  const int gw = 2 * cols;
  const int gh = 4 * text_rows;
  /* Dot bits of a character: column then row */
  static const int kBit[2][4] = { { 0x01, 0x02, 0x04, 0x40 }, { 0x08, 0x10, 0x20, 0x80 } };
  const int bgc = background & 0x0f;

  for (int tr = 0; tr < text_rows; tr++) {
    std::string line;
    int fg = -1, bg = -1;
    for (int c = 0; c < cols; c++) {
      /* Sample the 8 sub pixels, a box each: ink wins over background like in half blocks */
      uint8_t px[2][4];
      int count[16] = { 0 };
      for (int dx = 0; dx < 2; dx++) {
        for (int dy = 0; dy < 4; dy++) {
          const int gx = c * 2 + dx;
          const int gy = tr * 4 + dy;
          const int x0 = gx * kVicDisplayW / gw;
          const int x1 = std::max(x0 + 1, (gx + 1) * kVicDisplayW / gw);
          const int y0 = gy * kVicDisplayH / gh;
          const int y1 = std::max(y0 + 1, (gy + 1) * kVicDisplayH / gh);
          int box[16] = { 0 };
          for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) box[frame_at(frame, x, y)]++;
          const int total = (y1 - y0) * (x1 - x0);
          const int ink = total - box[bgc];
          int best = -1;
          for (int i = 0; i < 16; i++) {
            if (ink * 4 >= total && ink > 0 && i == bgc) continue;
            if (best < 0 || box[i] > box[best]) best = i;
          }
          px[dx][dy] = static_cast<uint8_t>(best);
          count[best]++;
        }
      }
      /* Commonest color is background, background color of the screen wins ties */
      int c1 = bgc;
      for (int i = 0; i < 16; i++) if (count[i] > count[c1]) c1 = i;
      int c2 = -1;
      for (int i = 0; i < 16; i++) {
        if (i == c1 || count[i] == 0) continue;
        if (c2 < 0 || count[i] > count[c2]) c2 = i;
      }
      int mask = 0;
      if (c2 >= 0) {
        for (int dx = 0; dx < 2; dx++) {
          for (int dy = 0; dy < 4; dy++) {
            const uint8_t v = px[dx][dy];
            const bool dot = v == c2 || (v != c1 && rgb_distance(v, static_cast<uint8_t>(c2)) < rgb_distance(v, static_cast<uint8_t>(c1)));
            if (dot) mask |= kBit[dx][dy];
          }
        }
      }
      if (c1 != bg) { add_color(line, false, static_cast<uint8_t>(c1)); bg = c1; }
      if (mask == 0) {
        line += ' ';
        continue;
      }
      if (c2 != fg) { add_color(line, true, static_cast<uint8_t>(c2)); fg = c2; }
      /* U+2800 + mask */
      line += '\xe2';
      line += static_cast<char>(0xa0 | (mask >> 6));
      line += static_cast<char>(0x80 | (mask & 0x3f));
    }
    line += "\x1b[0m";
    rows.push_back(std::move(line));
  }
  return rows;
}

/* Fill dst (w x h RGB) from the frame, one scaled row is built once and copied for the other scale - 1 rows */
static void kitty_fill_rgb(uint8_t * dst, const std::vector<uint8_t> & frame, int scale)
{
  const int w = kVicDisplayW * scale;
  const int h = kVicDisplayH * scale;
  const size_t stride = static_cast<size_t>(w) * 3;
  for (int y = 0; y < h; y++) {
    uint8_t * row = dst + static_cast<size_t>(y) * stride;
    if (y % scale != 0) {
      memcpy(row, row - stride, stride);
      continue;
    }
    for (int x = 0; x < w; x++) {
      memcpy(row + static_cast<size_t>(x) * 3, c64_color_rgb(frame_at(frame, x / scale, y / scale)), 3);
    }
  }
}

static std::string kitty_base64(const uint8_t * data, size_t len)
{
  std::string b64(((len + 2) / 3) * 4, '=');
  size_t o = 0;
  for (size_t i = 0; i < len; i += 3) {
    const size_t left = len - i;
    const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                       ((left > 1 ? data[i + 1] : 0u) << 8) |
                       (left > 2 ? data[i + 2] : 0u);
    b64[o++] = kBase64[(v >> 18) & 63];
    b64[o++] = kBase64[(v >> 12) & 63];
    if (left > 1) b64[o++] = kBase64[(v >> 6) & 63]; else o++;
    if (left > 2) b64[o++] = kBase64[v & 63]; else o++;
  }
  return b64;
}

#if USBSID_KITTY_SHM_OK
/* Shared memory transfer of the pixels: one object per frame, the terminal reads and unlinks it.
 * Returns the APC to send, empty when any step fails (the object is unlinked again) */
static std::string kitty_shm_image(const std::vector<uint8_t> & frame, int cols, int text_rows, int scale)
{
  const char * off = getenv("USBSID_KITTY_SHM");
  if (off != nullptr && strcmp(off, "0") == 0) return std::string();
  const auto set = [](const char * name) { const char * v = getenv(name); return v != nullptr && *v != '\0'; };
  if (set("SSH_CONNECTION") || set("SSH_TTY")) return std::string();

  static unsigned counter = 0;
  const int w = kVicDisplayW * scale;
  const int h = kVicDisplayH * scale;
  const size_t bytes = static_cast<size_t>(w) * h * 3;
  char name[48];
  snprintf(name, sizeof(name), "/usbsid-kitty-%ld-%u", static_cast<long>(getpid()), counter++ % 100000u);
  const int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
  if (fd < 0) return std::string();
  bool ok = ftruncate(fd, static_cast<off_t>(bytes)) == 0;
  if (ok) {
    void * map = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
      ok = false;
    } else {
      kitty_fill_rgb(static_cast<uint8_t *>(map), frame, scale);
      munmap(map, bytes);
    }
  }
  close(fd);
  if (!ok) {
    shm_unlink(name);
    return std::string();
  }
  const std::string b64 = kitty_base64(reinterpret_cast<const uint8_t *>(name), strlen(name));
  char head[140];
  snprintf(head, sizeof(head), "\x1b_Ga=T,f=24,t=s,s=%d,v=%d,S=%zu,i=1,p=1,c=%d,r=%d,C=1,q=2;",
           w, h, bytes, cols, text_rows);
  return std::string(head) + b64 + "\x1b\\";
}
#endif

std::vector<std::string> vic_kitty(const std::vector<uint8_t> & frame, int cols, int scale)
{
  std::vector<std::string> rows;
  if (cols < 16 || cols > kVicDisplayW || scale < 1 || scale > 4) return rows;
  if (frame.size() < static_cast<size_t>(kVicFrameW) * kVicFrameH) return rows;
  const int text_rows = cols * 5 / 16;
  const int w = kVicDisplayW * scale;
  const int h = kVicDisplayH * scale;

  std::string image;
#if USBSID_KITTY_SHM_OK
  image = kitty_shm_image(frame, cols, text_rows, scale);
#endif
  if (image.empty()) {
    std::vector<uint8_t> rgb(static_cast<size_t>(w) * h * 3);
    kitty_fill_rgb(rgb.data(), frame, scale);
    const std::string b64 = kitty_base64(rgb.data(), rgb.size());
    image.reserve(b64.size() + b64.size() / 4096 * 16 + 160);
    char head[120];
    /* Chunks of 4096 characters, i=1 p=1 replaces the previous picture, C=1 keeps the cursor, q=2 no replies */
    for (size_t off = 0; off < b64.size(); off += 4096) {
      const bool more = off + 4096 < b64.size();
      if (off == 0) {
        snprintf(head, sizeof(head), "\x1b_Ga=T,f=24,s=%d,v=%d,i=1,p=1,c=%d,r=%d,C=1,q=2,m=%d;",
                 w, h, cols, text_rows, more ? 1 : 0);
      } else {
        snprintf(head, sizeof(head), "\x1b_Gm=%d;", more ? 1 : 0);
      }
      image += head;
      image.append(b64, off, 4096);
      image += "\x1b\\";
    }
  }
  for (int r = 0; r < text_rows; r++) {
    std::string line = r == 0 ? image : std::string();
    line.append(static_cast<size_t>(cols), ' ');
    rows.push_back(std::move(line));
  }
  return rows;
}

std::string vic_kitty_clear(void)
{
  return "\x1b_Ga=d,d=I,i=1,q=2\x1b\\";
}

bool vic_kitty_terminal(void)
{
  const auto has = [](const char * name) { const char * v = getenv(name); return v != nullptr && *v != '\0'; };
  const auto is = [](const char * name, const char * part) {
    const char * v = getenv(name);
    return v != nullptr && strstr(v, part) != nullptr;
  };
  return has("KITTY_WINDOW_ID") || has("GHOSTTY_RESOURCES_DIR") || has("WEZTERM_EXECUTABLE") ||
         is("TERM", "kitty") || is("TERM", "ghostty") || is("TERM_PROGRAM", "ghostty") ||
         is("TERM_PROGRAM", "WezTerm");
}

} /* namespace usbsid */

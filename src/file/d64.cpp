/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * d64.cpp
 * D64 disk image reader: directory and file data for VirtualDrive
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


#include "d64.h"

namespace usbsid {

namespace {

constexpr size_t kSector = 256;
constexpr size_t kSizes[] = { 174848, 175531, 196608, 197376 };
constexpr int kDirTrack = 18;

int tracks_for(size_t len)
{
  return (len == 174848 || len == 175531) ? 35 : 40;
}

int sectors_on(int track)
{
  if (track < 18) return 21;
  if (track < 25) return 19;
  if (track < 31) return 18;
  return 17;
}

/* Sectors before a track counted from image start, -1 when out of range */
int track_start(int track, int tracks)
{
  if (track < 1 || track > tracks) return -1;
  int n = 0;
  for (int t = 1; t < track; t++) n += sectors_on(t);
  return n;
}

/* Name without the $a0 padding */
std::string petscii_name(const uint8_t * p, size_t len)
{
  size_t n = len;
  while (n > 0 && p[n - 1] == 0xa0) n--;
  std::string s;
  for (size_t i = 0; i < n; i++) s += static_cast<char>(p[i] == 0 ? ' ' : p[i]);
  return s;
}

bool name_matches(const char * pattern, const char * name)
{
  while (*pattern != '\0') {
    if (*pattern == '*') return true;
    if (*name == '\0') return false;
    if (*pattern != '?' && *pattern != *name) return false;
    pattern++;
    name++;
  }
  return *name == '\0';
}

} /* namespace */

bool D64Image::size_ok(size_t len)
{
  for (size_t s : kSizes) if (len == s) return true;
  return false;
}

int D64Image::sectors_on(int track)
{
  if (track < 1 || track > 40) return 0;
  return usbsid::sectors_on(track);
}

const uint8_t * D64Image::sector(int track, int sec) const
{
  if (tracks_ == 0 || track < 1 || track > tracks_) return nullptr;
  if (sec < 0 || sec >= usbsid::sectors_on(track)) return nullptr;
  return image_.data() + static_cast<size_t>(track_start(track, tracks_) + sec) * kSector;
}

bool D64Image::parse(const uint8_t * bytes, size_t len, std::string & error)
{
  name_.clear();
  id_.clear();
  names_.clear();
  data_.clear();
  table_.clear();
  free_blocks_ = 0;
  bad_chains_ = 0;
  tracks_ = 0;
  image_.clear();
  if (!size_ok(len)) {
    error = "not a D64 size (174848, 175531, 196608 or 197376 bytes)";
    return false;
  }
  const int tracks = tracks_for(len);
  const int total = track_start(tracks, tracks) + sectors_on(tracks);

  /* Sector pointer, nullptr when track or sector is out of range */
  const auto sector = [&](int track, int sec) -> const uint8_t * {
    const int base = track_start(track, tracks);
    if (base < 0 || sec < 0 || sec >= sectors_on(track)) return nullptr;
    return bytes + static_cast<size_t>(base + sec) * kSector;
  };

  const uint8_t * bam = sector(kDirTrack, 0);
  if (bam == nullptr) { error = "no BAM sector"; return false; }
  name_ = petscii_name(bam + 0x90, 16);
  id_ = petscii_name(bam + 0xa2, 2);
  id_raw_[0] = bam[0xa2];
  id_raw_[1] = bam[0xa3];
  /* Keep the sectors for the drive emulation, error bytes after them are dropped */
  image_.assign(bytes, bytes + static_cast<size_t>(total) * kSector);
  tracks_ = tracks;
  for (int t = 1; t <= 35; t++) {
    if (t != kDirTrack) free_blocks_ += bam[4 * t];
  }

  /* Directory chain from 18/1, then every file chain, a visited set stops loops */
  std::vector<bool> seen(static_cast<size_t>(total), false);
  const auto mark = [&](int track, int sec) -> bool {
    const size_t at = static_cast<size_t>(track_start(track, tracks) + sec);
    if (seen[at]) return false;
    seen[at] = true;
    return true;
  };

  int dt = kDirTrack, ds = 1;
  mark(kDirTrack, 0);
  while (dt != 0) {
    const uint8_t * dir = sector(dt, ds);
    if (dir == nullptr || !mark(dt, ds)) { bad_chains_++; break; }
    for (int e = 0; e < 8; e++) {
      const uint8_t * ent = dir + e * 32;
      const uint8_t type = ent[2];
      const uint8_t kind = type & 0x07;
      if ((type & 0x80) == 0 || kind < 1 || kind > 3) continue;

      std::vector<uint8_t> body;
      int ft = ent[3], fs = ent[4];
      bool ended = false;
      while (ft != 0) {
        const uint8_t * sec = sector(ft, fs);
        if (sec == nullptr || !mark(ft, fs)) { bad_chains_++; ended = true; break; }
        if (sec[0] == 0) {
          /* Last sector: byte 1 is index of last used byte */
          const int last = sec[1];
          for (int i = 2; i <= last; i++) body.push_back(sec[i]);
          ft = 0;
        } else {
          for (int i = 2; i < 256; i++) body.push_back(sec[i]);
          ft = sec[0];
          fs = sec[1];
        }
      }
      (void)ended;
      names_.push_back(petscii_name(ent + 5, 16));
      data_.push_back(std::move(body));
      VFile f{ nullptr, nullptr, 0 };
      f.type = kind;
      f.blocks = static_cast<uint16_t>(ent[30] | (ent[31] << 8));
      table_.push_back(f);
    }
    dt = dir[0];
    ds = dir[1];
  }

  /* Pointers last: the vectors are filled now and stay put */
  for (size_t i = 0; i < table_.size(); i++) {
    table_[i].name = names_[i].c_str();
    table_[i].data = data_[i].data();
    table_[i].size = data_[i].size();
  }
  return true;
}

const VFile * D64Image::first_program(void) const
{
  for (const VFile & f : table_) if (f.type == 2 && f.size >= 2) return &f;
  return nullptr;
}

const VFile * D64Image::find_program(const char * pattern) const
{
  for (const VFile & f : table_) {
    if (f.type == 2 && f.size >= 2 && name_matches(pattern, f.name)) return &f;
  }
  return nullptr;
}

} /* namespace usbsid */

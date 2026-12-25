/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * drive1541.cpp
 * Commodore 1541 floppy drive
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

#include "drive1541.h"

#include <string.h>

namespace usbsid {

namespace {

/* GCR code for a nibble */
constexpr uint8_t kGcr[16] = {
  0x0a, 0x0b, 0x12, 0x13, 0x0e, 0x0f, 0x16, 0x17,
  0x09, 0x19, 0x1a, 0x1b, 0x0d, 0x1d, 0x1e, 0x15,
};

constexpr size_t kSyncBytes = 5;
constexpr size_t kHeaderGap = 9;
constexpr uint8_t kGapByte = 0x55;

/* 4 bytes in, 5 bytes out */
void gcr_group(const uint8_t * in, uint8_t * out)
{
  uint64_t bits = 0;
  for (int i = 0; i < 4; i++) {
    bits = (bits << 5) | kGcr[in[i] >> 4];
    bits = (bits << 5) | kGcr[in[i] & 0x0f];
  }
  for (int i = 0; i < 5; i++) out[i] = static_cast<uint8_t>(bits >> (32 - 8 * i));
}

} /* namespace */

int Drive1541::zone_of(int track)
{
  if (track < 18) return 3;
  if (track < 25) return 2;
  if (track < 31) return 1;
  return 0;
}

size_t Drive1541::track_bytes(int zone)
{
  static const size_t kBytes[4] = { 6250, 6666, 7142, 7692 };
  return kBytes[zone & 3];
}

Drive1541::Drive1541(Mos6526 & cia2, uint32_t c64_clock_hz)
  : cia2_(cia2), clock_hz_(c64_clock_hz), cpu_(*this, bus_)
{
  memset(ram_, 0, sizeof(ram_));
  memset(rom_, 0, sizeof(rom_));
  tracks_.resize(41);
  built_.assign(41, false);
}

bool Drive1541::load_rom(const uint8_t * data, size_t len)
{
  if (len != kRomSize) return false;
  memcpy(rom_, data, kRomSize);
  rom_ok_ = true;
  reset();
  return true;
}

void Drive1541::insert(const D64Image * image)
{
  image_ = image;
  light_open_ = (image == nullptr);
  pending_ = nullptr;
  for (size_t i = 0; i < built_.size(); i++) { built_[i] = false; tracks_[i].clear(); }
}

void Drive1541::swap(const D64Image * image)
{
  /* DOS notices a disk change from the write protect sensor, so the drive is empty for 0.4 s */
  insert(nullptr);
  light_open_ = true;
  light_timer_ = 400000;
  pending_ = image;
}

void Drive1541::reset(void)
{
  memset(ram_, 0, sizeof(ram_));
  via1_.reset();
  via2_.reset();
  bus_.reset();
  acc_ = 0;
  cycles_ = 0;
  pins_valid_ = false;
  motor_ = false;
  stepper_ = 0;
  pos_ = 0;
  byte_timer_ = 26;
  sync_ = false;
  last_byte_ = 0;
  latch_ = 0;
  if (rom_ok_) cpu_.reset();
}

data_t Drive1541::read(addr_t addr)
{
  if (addr & 0x8000) return rom_[addr & 0x3fff];
  /* Below $8000 only A11 and A12 matter for the VIAs, the rest mirrors the 2 KB RAM */
  if ((addr & 0x1800) == 0x1800) {
    return (addr & 0x0400) ? via2_.read(static_cast<uint8_t>(addr)) : via1_.read(static_cast<uint8_t>(addr));
  }
  return ram_[addr & 0x7ff];
}

data_t Drive1541::peek(addr_t addr) const
{
  if (addr & 0x8000) return rom_[addr & 0x3fff];
  if ((addr & 0x1800) == 0x1800) {
    return ((addr & 0x0400) ? via2_ : via1_).peek(static_cast<uint8_t>(addr));
  }
  return ram_[addr & 0x7ff];
}

void Drive1541::write(addr_t addr, data_t value)
{
  if (addr & 0x8000) return;
  if ((addr & 0x1800) == 0x1800) {
    if (addr & 0x0400) via2_.write(static_cast<uint8_t>(addr), value);
    else via1_.write(static_cast<uint8_t>(addr), value);
    return;
  }
  ram_[addr & 0x7ff] = value;
}

void Drive1541::tick(void)
{
  if (!rom_ok_) return;
  acc_ += 1000000;
  while (acc_ >= clock_hz_) {
    acc_ -= clock_hz_;
    step();
  }
}

void Drive1541::update_iec(void)
{
  /* C64 side: output bits that are set pull their line low (inverters) */
  const uint8_t ddr = cia2_.peek(2);
  const uint8_t pa = static_cast<uint8_t>(cia2_.peek(0) & ddr);
  const bool atn_c = (pa & 0x08) != 0;
  const bool clk_c = (pa & 0x10) != 0;
  const bool data_c = (pa & 0x20) != 0;

  /* Drive side: port B of VIA 1, DATA is also pulled by the ATN acknowledge gate */
  const uint8_t pb = static_cast<uint8_t>(via1_.pb_out() & via1_.ddrb());
  const bool data_d = (pb & 0x02) != 0;
  const bool clk_d = (pb & 0x08) != 0;
  const bool atna = (pb & 0x10) != 0;
  const bool data_gate = (atn_c != atna);

  const bool atn = !atn_c;
  const bool clk = !(clk_c || clk_d);
  const bool data = !(data_c || data_d || data_gate);

  if (pins_valid_ && atn == atn_line_ && clk == clk_line_ && data == data_line_) return;
  atn_line_ = atn;
  clk_line_ = clk;
  data_line_ = data;
  pins_valid_ = true;

  /* Drive inputs are inverted: 1 = line low. Device 8 leaves both jumpers open */
  via1_.set_pb_pins(static_cast<uint8_t>((data ? 0 : 0x01) | (clk ? 0 : 0x04) | (atn ? 0 : 0x80)));
  via1_.set_ca1(!atn);

  const uint8_t pins = static_cast<uint8_t>(0x3f | (clk ? 0x40 : 0) | (data ? 0x80 : 0));
  if (pins != c64_pa_in_) {
    c64_pa_in_ = pins;
    cia2_.set_port_a_input(pins);
  }
}

void Drive1541::step(void)
{
  update_iec();
  cpu_.tick();
  via1_.tick();
  via2_.tick();
  bus_.set_irq(IrqSource::Cia1, via1_.irq());
  bus_.set_irq(IrqSource::Cia2, via2_.irq());
  rotate();
  cycles_++;
}

void Drive1541::byte_ready(uint8_t value)
{
  latch_ = value;
  via2_.set_pa_pins(value);
  /* CA1 is the byte ready line, falling edge. The overflow input follows it while enabled */
  via2_.set_ca1(true);
  via2_.set_ca1(false);
  via2_.set_ca1(true);
  if (via2_.ca2_out()) {
    cpu_.p(static_cast<data_t>(cpu_.p() | kFlagV));
  }
}

void Drive1541::rotate(void)
{
  /* Port B of VIA 2: bits 0-1 stepper, 2 motor, 3 LED, 5-6 speed zone, 7 sync, 4 write protect */
  const uint8_t pb = via2_.pb_out();
  const uint8_t ddr = via2_.ddrb();
  const bool motor = (pb & ddr & 0x04) != 0;
  const uint8_t phase = static_cast<uint8_t>(pb & ddr & 0x03);
  if (phase != stepper_) {
    const uint8_t move = static_cast<uint8_t>((phase - stepper_) & 3);
    if (move == 1 && half_track_ < 2 * 40 - 1) half_track_++;
    else if (move == 3 && half_track_ > 0) half_track_--;
    stepper_ = phase;
  }
  motor_ = motor;

  if (light_open_ && light_timer_ != 0 && --light_timer_ == 0) {
    image_ = pending_;
    pending_ = nullptr;
    light_open_ = (image_ == nullptr);
  }

  /* Port B inputs, write protect sense reads low for a read only disk, sync is active low */
  uint8_t pins = 0xff;
  if (image_ != nullptr && !light_open_) pins = static_cast<uint8_t>(pins & ~0x10);
  if (sync_) pins = static_cast<uint8_t>(pins & ~0x80);
  via2_.set_pb_pins(pins);

  if (!motor_) return;
  if (--byte_timer_ != 0) return;
  const int zone = (pb >> 5) & 3;
  byte_timer_ = static_cast<uint32_t>(32 - 2 * zone);

  /* Byte under the head, odd half tracks and empty drives read as 0 */
  uint8_t value = 0;
  if ((half_track_ & 1) == 0 && image_ != nullptr && !light_open_) {
    const std::vector<uint8_t> & t = gcr_track(half_track_ / 2 + 1);
    if (!t.empty()) {
      if (pos_ >= t.size()) pos_ = 0;
      value = t[pos_++];
    }
  }
  /* Ten ones in a row make a sync mark, no byte is ready while it lasts */
  sync_ = (value == 0xff && last_byte_ == 0xff);
  last_byte_ = value;
  const bool read_mode = via2_.cb2_out();
  if (!sync_ && read_mode) byte_ready(value);
  else if (sync_) {
    latch_ = 0xff;
    via2_.set_pa_pins(0xff);
  }
}

const std::vector<uint8_t> & Drive1541::gcr_track(int track)
{
  static const std::vector<uint8_t> kNone;
  if (image_ == nullptr || track < 1 || track > image_->tracks() || track > 40) return kNone;
  if (!built_[static_cast<size_t>(track)]) build_track(track);
  return tracks_[static_cast<size_t>(track)];
}

void Drive1541::build_track(int track)
{
  std::vector<uint8_t> & out = tracks_[static_cast<size_t>(track)];
  const size_t len = track_bytes(zone_of(track));
  const int nsec = D64Image::sectors_on(track);
  out.assign(len, kGapByte);
  const size_t slot = len / static_cast<size_t>(nsec);
  const uint8_t id1 = image_->id1();
  const uint8_t id2 = image_->id2();

  for (int s = 0; s < nsec; s++) {
    uint8_t * p = out.data() + static_cast<size_t>(s) * slot;
    memset(p, 0xff, kSyncBytes);
    p += kSyncBytes;

    /* Header block: 8, checksum, sector, track, ID 2, ID 1, 15, 15 */
    uint8_t hdr[8] = {
      0x08, static_cast<uint8_t>(s ^ track ^ id2 ^ id1),
      static_cast<uint8_t>(s), static_cast<uint8_t>(track), id2, id1, 0x0f, 0x0f,
    };
    gcr_group(hdr, p);
    gcr_group(hdr + 4, p + 5);
    p += 10 + kHeaderGap;  /* The gap keeps the 0x55 fill */

    memset(p, 0xff, kSyncBytes);
    p += kSyncBytes;

    /* Data block: 7, 256 bytes, checksum, 0, 0 */
    const uint8_t * data = image_->sector(track, s);
    uint8_t blk[260];
    blk[0] = 0x07;
    uint8_t sum = 0;
    for (int i = 0; i < 256; i++) {
      blk[1 + i] = data != nullptr ? data[i] : 0;
      sum ^= blk[1 + i];
    }
    blk[257] = sum;
    blk[258] = 0;
    blk[259] = 0;
    for (int i = 0; i < 65; i++) gcr_group(blk + 4 * i, p + 5 * i);
  }
  built_[static_cast<size_t>(track)] = true;
}

} /* namespace usbsid */

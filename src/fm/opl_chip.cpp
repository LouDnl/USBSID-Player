/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * opl_chip.cpp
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
 */

#include "opl_chip.h"

#include <algorithm>
#include <cmath>

namespace usbsid {

namespace {
/* Samples rendered per call into the scratch buffer */
constexpr size_t kBlock = 1024;

#if defined(US_FM_YMFM) && US_FM_YMFM
/* OPL2 clock on a C64 cartridge is the NTSC color burst crystal (49716 Hz native rate) */
constexpr uint32_t kOplClock = 3579545;
#endif

/* FM-YAM digi mode, see opl_chip.h */
constexpr uint8_t kFmTestReg   = 0x01; /**< arms/disarms digi mode */
constexpr uint8_t kDigiArmValue = 0x04; /**< the value that arms it */
constexpr uint8_t kFmDigiAddrA = 0xa0;  /**< channel A's PCM port (normally F-Num-lo) */
constexpr uint8_t kFmDigiAddrB = 0xa1;  /**< channel B's PCM port */
/* Centers the byte on 128 (unsigned 8-bit PCM) and scales it to sit with a SID/FM peak */
constexpr int32_t kDigiScale = 32;

#if !(defined(US_FM_YMFM) && US_FM_YMFM)
/* Nuked native rate and the fixed point fraction of its rate ratio (opl3.c RSM_FRAC) */
constexpr int32_t kNukedNativeRate = 49716;
constexpr int kNukedRsmFrac = 10;
#endif

/** @brief Saturate to int16 */
int16_t clamp16(int32_t v)
{
  return static_cast<int16_t>((v > 32767) ? 32767 : (v < -32768) ? -32768 : v);
}

} /* namespace */

void OplChip::chip_reset_(void)
{
#if defined(US_FM_YMFM) && US_FM_YMFM
  chip_.reset();
  native_step_ = static_cast<double>(chip_.sample_rate(kOplClock)) /
                 static_cast<double>(sample_rate_);
  native_pos_ = 0.0;
  prev_ = next_ = 0;
#else
  OPL3_Reset(&chip_, static_cast<uint32_t>(sample_rate_));
#endif
}

void OplChip::chip_write_(uint8_t reg, uint8_t value)
{
#if defined(US_FM_YMFM) && US_FM_YMFM
  chip_.write_address(reg);
  chip_.write_data(value);
#else
  OPL3_WriteRegBuffered(&chip_, reg, value);
#endif
}

#if defined(US_FM_YMFM) && US_FM_YMFM
int32_t OplChip::chip_sample_(void)
{
  /* Linear interpolation between the two native samples around the output position */
  native_pos_ += native_step_;
  while (native_pos_ >= 1.0) {
    native_pos_ -= 1.0;
    ymfm::ym3812::output_data out;
    chip_.generate(&out, 1);
    prev_ = next_;
    next_ = ymfm::clamp(out.data[0], -32768, 32767);
  }
  return prev_ + static_cast<int32_t>(
    std::lround(static_cast<double>(next_ - prev_) * native_pos_));
}
#endif

void OplChip::configure(unsigned sample_rate)
{
  if (sample_rate == 0) return;
  sample_rate_ = sample_rate;
  chip_reset_();
  address_ = 0;
  writes_ = 0;
  clipped_ = 0;
  digi_armed_ = false;
  digi_value_[0] = digi_value_[1] = 0;
  /* Nuked writes stereo pairs, summed to mono in mix_into() */
  scratch_.assign(kBlock * 2, 0);
  ready_ = true;
}

void OplChip::set_rate(unsigned sample_rate)
{
  if (sample_rate == 0 || sample_rate == sample_rate_) return;
  sample_rate_ = sample_rate;
  if (!ready_) return;
#if defined(US_FM_YMFM) && US_FM_YMFM
  native_step_ = static_cast<double>(chip_.sample_rate(kOplClock)) /
                 static_cast<double>(sample_rate_);
#else
  chip_.rateratio = static_cast<int32_t>(
    (static_cast<int64_t>(sample_rate_) << kNukedRsmFrac) / kNukedNativeRate);
#endif
}

void OplChip::bus_write(uint8_t reg, uint8_t value)
{
  if (!ready_) return;
  if (reg == kFmAddressReg) { address_ = value; return; }
  if (reg != kFmDataReg) return;

  if (address_ == kFmTestReg) digi_armed_ = (value == kDigiArmValue);

  if (digi_armed_ && (address_ == kFmDigiAddrA || address_ == kFmDigiAddrB)) {
    const int32_t centered = static_cast<int32_t>(value) - 128;
    digi_value_[address_ - kFmDigiAddrA] = static_cast<int16_t>(centered * kDigiScale);
    writes_++;
    return;
  }

  chip_write_(address_, value);
  writes_++;
}

void OplChip::mix_into(int16_t * out, size_t count, int16_t * tap)
{
  if (!ready_ || out == nullptr || count == 0) return;

  if (digi_armed_) {
    /* Hold flat between writes (sample and hold, the stream runs at about 2.5kHz).
     * Synthesis is skipped while armed, SIDKick-pico does the same */
    const int32_t sample = static_cast<int32_t>(digi_value_[0]) +
                            static_cast<int32_t>(digi_value_[1]);
    const int32_t scaled = static_cast<int32_t>(std::lround(sample * gain_));
    if (tap != nullptr) std::fill(tap, tap + count, clamp16(scaled));
    for (size_t i = 0; i < count; i++) {
      int32_t v = static_cast<int32_t>(out[i]) + scaled;
      if (v > 32767) { v = 32767; clipped_++; }
      else if (v < -32768) { v = -32768; clipped_++; }
      out[i] = static_cast<int16_t>(v);
    }
    return;
  }

  size_t done = 0;
  while (done < count) {
    const size_t n = ((count - done) > kBlock) ? kBlock : (count - done);
#if defined(US_FM_YMFM) && US_FM_YMFM
    for (size_t i = 0; i < n; i++) {
      const int32_t scaled = static_cast<int32_t>(std::lround(chip_sample_() * gain_));
      if (tap != nullptr) tap[done + i] = clamp16(scaled);
      int32_t v = static_cast<int32_t>(out[done + i]) + scaled;
      if (v > 32767) { v = 32767; clipped_++; }
      else if (v < -32768) { v = -32768; clipped_++; }
      out[done + i] = static_cast<int16_t>(v);
    }
#else
    OPL3_GenerateStream(&chip_, scratch_.data(), static_cast<uint32_t>(n));
    for (size_t i = 0; i < n; i++) {
      /* Mono by summing the pair and halving, then gain_ */
      const int32_t mono = (static_cast<int32_t>(scratch_[i * 2]) +
                            static_cast<int32_t>(scratch_[i * 2 + 1])) / 2;
      const int32_t scaled = static_cast<int32_t>(std::lround(mono * gain_));
      if (tap != nullptr) tap[done + i] = clamp16(scaled);
      int32_t v = static_cast<int32_t>(out[done + i]) + scaled;
      if (v > 32767) { v = 32767; clipped_++; }
      else if (v < -32768) { v = -32768; clipped_++; }
      out[done + i] = static_cast<int16_t>(v);
    }
#endif
    done += n;
  }
}

void OplChip::reset(void)
{
  if (!ready_) return;
  /* Full re-reset, leaves no register behind */
  chip_reset_();
  address_ = 0;
  writes_ = 0;
  clipped_ = 0;
  digi_armed_ = false;
  digi_value_[0] = digi_value_[1] = 0;
}

} /* namespace usbsid */

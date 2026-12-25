/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * turbo.cpp
 * CPU turbo with the registers of an Ultimate 64, 1 to 64 MHz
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

#include "turbo.h"

#if US_TURBO

#include "core/bus.h"

namespace usbsid {

namespace {

enum : data_t {
  kSpeedMask  = 0x0f,
  kNoBadlines = 0x80,
  kEnable     = 0x01,
};

constexpr uint8_t kSuperCpuSpeed = 10; /* 20 MHz */
static_assert(kTurboSpeeds[kSuperCpuSpeed] == 20, "SuperCPU speed");

} /* namespace */

bool Turbo::configure(const TurboConfig & config)
{
  if (turbo_speed_index(config.mhz) < 0) return false;
  config_ = config;
  reset();
  return true;
}

void Turbo::reset(void)
{
  speed_ = static_cast<uint8_t>(turbo_speed_index(config_.mhz));
  badlines_ = config_.badlines;
  enabled_ = config_.mode != TurboMode::EnableBit;
  apply();
}

void Turbo::hold(bool on)
{
  held_ = on;
  apply();
}

void Turbo::apply(void)
{
  if (!running() || (speed_ == 0 && badlines_)) bus_.set_turbo(0, true);
  else bus_.set_turbo(kTurboSpeeds[speed_], badlines_);
}

data_t Turbo::io_read(addr_t addr) const
{
  if (addr == kAddrEnable) return static_cast<data_t>(enabled_ ? 0xff : 0xff & ~kEnable);
  return static_cast<data_t>(speed_ | (badlines_ ? 0 : kNoBadlines));
}

void Turbo::io_write(addr_t addr, data_t value)
{
  switch (addr) {
    case kAddrEnable:
      if (config_.mode != TurboMode::EnableBit) return;
      enabled_ = (value & kEnable) != 0;
      break;
    case kAddrSpeed:
      speed_ = value & kSpeedMask;
      badlines_ = (value & kNoBadlines) == 0;
      break;
    case kAddrNormal:
      speed_ = 0;
      break;
    case kAddrFast:
      speed_ = kSuperCpuSpeed;
      enabled_ = true;
      break;
    default:
      return;
  }
  apply();
}

} /* namespace usbsid */

#endif /* US_TURBO */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * reu.cpp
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

#include "reu.h"

#if US_REU

#include <algorithm>
#include <new>

#include "core/bus.h"
#include "core/debugger.h"
#include "mmu.h"
#include "mos6510.h"
#include "mos6569.h"

namespace usbsid {

namespace {

enum : uint8_t {
  kRegStatus  = 0x00,
  kRegCommand = 0x01,
  kRegC64Lo   = 0x02,
  kRegC64Hi   = 0x03,
  kRegReuLo   = 0x04,
  kRegReuHi   = 0x05,
  kRegReuBank = 0x06,
  kRegLenLo   = 0x07,
  kRegLenHi   = 0x08,
  kRegIrqMask = 0x09,
  kRegControl = 0x0a,
};

enum : data_t {
  /* status, bits 5 to 7 clear on read */
  kStatusIrq     = 0x80,
  kStatusEnd     = 0x40,
  kStatusFault   = 0x20,
  kStatusSize    = 0x10, /* 256 Kbit chips: 256 KB and up */
  /* command */
  kCmdExecute    = 0x80,
  kCmdAutoload   = 0x20,
  kCmdImmediate  = 0x10, /* Clear: start at a write to $ff00 */
  kCmdMode       = 0x03,
  /* interrupt mask */
  kIrqEnable     = 0x80,
  kIrqEnd        = 0x40,
  kIrqFault      = 0x20,
  /* address control */
  kFixC64        = 0x80,
  kFixReu        = 0x40,
};

constexpr data_t kIrqMaskUnused = 0x1f;
constexpr data_t kControlUnused = 0x3f;
constexpr data_t kBankUnused    = 0xf8;

constexpr addr_t kTriggerAddr = 0xff00;

/* REC counts 19 address bits, bank bits above them are a latch */
constexpr uint32_t kRecSpan = 0x80000;

/** @brief Replace one half of a 16 bit register */
uint16_t half(uint16_t old, bool high, data_t value)
{
  return static_cast<uint16_t>(high ? ((old & 0x00ff) | (value << 8)) : ((old & 0xff00) | value));
}

} /* namespace */

Reu::~Reu(void)
{
  bus_.set_irq(IrqSource::Reu, false);
}

bool Reu::configure(uint32_t kb, ReuImage image)
{
  if (!reu_size_valid(kb)) return false;
  const uint32_t size = kb << 10;
  if (image && image->size() > size) return false;
  if (size != size_) {
    std::unique_ptr<data_t[]> ram(new (std::nothrow) data_t[size]);
    if (!ram) return false;
    ram_ = std::move(ram);
  }
  size_ = size;
  wrap_ = std::min(size == 0x40000 ? kRecSpan : size, kRecSpan);
  span_ = std::max(size, wrap_);
  image_ = std::move(image);
  power_on();
  return true;
}

void Reu::power_on(void)
{
  /* Cells of a 1764: pairs of $ff and $00, inverted in every second page, in every second of
   * six blocks per 64 KB and in every second 128 KB */
  static constexpr uint8_t kBlocks[] = { 0x2a, 0x54, 0x80, 0xac, 0xd6 };
  const uint32_t period = std::min<uint32_t>(size_, 0x40000);
  for (uint32_t i = 0; i < period; i++) {
    const uint32_t page = (i >> 8) & 0xff;
    uint32_t flip = ((i + 1) >> 1) ^ page ^ (i >> 17);
    for (const uint8_t block : kBlocks) flip ^= (page >= block) ? 1 : 0;
    ram_[i] = (flip & 1) ? 0x00 : 0xff;
  }
  for (uint32_t have = period; have < size_; have *= 2) {
    std::copy_n(ram_.get(), have, ram_.get() + have);
  }
  if (image_) std::copy(image_->begin(), image_->end(), ram_.get());
  latch_ = 0xff;
  reset();
}

void Reu::reset(void)
{
  status_ = (size_ >= 0x40000) ? kStatusSize : 0;
  command_ = kCmdImmediate;
  irq_mask_ = 0;
  control_ = 0;
  now_ = written_ = Address();
  phase_ = Phase::Idle;
  bus_.set_irq(IrqSource::Reu, false);
}

/* ---- registers ---------------------------------------------------------- */

data_t Reu::io_read(addr_t addr)
{
  const data_t value = io_peek(addr);
  if ((addr & 0x1f) == kRegStatus) {
    status_ &= static_cast<data_t>(~(kStatusIrq | kStatusEnd | kStatusFault));
    bus_.set_irq(IrqSource::Reu, false);
  }
  return value;
}

data_t Reu::io_peek(addr_t addr) const
{
  switch (addr & 0x1f) {
    case kRegStatus:  return status_;
    case kRegCommand: return command_;
    case kRegC64Lo:   return static_cast<data_t>(now_.c64);
    case kRegC64Hi:   return static_cast<data_t>(now_.c64 >> 8);
    case kRegReuLo:   return static_cast<data_t>(now_.reu);
    case kRegReuHi:   return static_cast<data_t>(now_.reu >> 8);
    /* Bank latch of units above 512 KB cannot be read */
    case kRegReuBank: return static_cast<data_t>((now_.reu >> 16) | kBankUnused);
    case kRegLenLo:   return static_cast<data_t>(now_.length);
    case kRegLenHi:   return static_cast<data_t>(now_.length >> 8);
    case kRegIrqMask: return static_cast<data_t>(irq_mask_ | kIrqMaskUnused);
    case kRegControl: return static_cast<data_t>(control_ | kControlUnused);
    default:          return 0xff;
  }
}

void Reu::io_write(addr_t addr, data_t value)
{
  const uint8_t reg = addr & 0x1f;
  switch (reg) {
    case kRegCommand:
      command_ = value;
      if ((value & kCmdExecute) == 0) {
        phase_ = Phase::Idle;
      } else if ((value & kCmdImmediate) != 0) {
        start();
      } else {
        phase_ = Phase::Armed;
        ff00_next_ = false;
      }
      break;
    case kRegC64Lo:
    case kRegC64Hi:
      now_.c64 = written_.c64 = half(written_.c64, reg == kRegC64Hi, value);
      break;
    case kRegReuLo:
    case kRegReuHi:
      written_.reu = (written_.reu & 0xff0000) |
                     half(static_cast<uint16_t>(written_.reu), reg == kRegReuHi, value);
      now_.reu = (now_.reu & 0xff0000) | (written_.reu & 0xffff);
      break;
    case kRegReuBank: {
      const uint32_t bank = (value & (((span_ - 1) >> 16) | 0x07u)) << 16;
      written_.reu = (written_.reu & 0xffff) | bank;
      now_.reu = (now_.reu & 0xffff) | bank;
      break;
    }
    case kRegLenLo:
    case kRegLenHi:
      now_.length = written_.length = half(written_.length, reg == kRegLenHi, value);
      break;
    case kRegIrqMask:
      irq_mask_ = value;
      raise_irq();
      break;
    case kRegControl:
      control_ = value;
      break;
    default:
      break; /* Status is read only */
  }
}

/** @brief Interrupt for status bits that are set and enabled, only a status read takes it back */
void Reu::raise_irq(void)
{
  if ((irq_mask_ & kIrqEnable) == 0) return;
  if ((irq_mask_ & status_ & (kIrqEnd | kIrqFault)) == 0) return;
  status_ |= kStatusIrq;
  bus_.set_irq(IrqSource::Reu, true);
}

/* ---- expansion RAM ------------------------------------------------------ */

data_t Reu::load(uint32_t addr) const
{
  addr &= span_ - 1;
  return (addr < size_) ? ram_[addr] : latch_;
}

void Reu::store(uint32_t addr, data_t value)
{
  addr &= span_ - 1;
  if (addr < size_) ram_[addr] = value;
}

/* ---- transfer ----------------------------------------------------------- */

void Reu::start(void)
{
  mode_ = static_cast<Mode>(command_ & kCmdMode);
  left_ = (now_.length != 0) ? now_.length : 0x10000;
  second_half_ = failed_ = done_ = waiting_ = late_write_ = false;
  phase_ = Phase::First;
}

/** @brief Both addresses to the following byte */
void Reu::advance(void)
{
  if ((control_ & kFixC64) == 0) now_.c64 = static_cast<addr_t>(now_.c64 + 1);
  if ((control_ & kFixReu) == 0) {
    uint32_t low = (now_.reu & (kRecSpan - 1)) + 1;
    if (low == wrap_ || low == kRecSpan) low = 0;
    now_.reu = (now_.reu & ~(kRecSpan - 1)) | low;
  }
  --left_;
}

/** @brief Registers after a transfer */
void Reu::finish(data_t status)
{
  done_ = true;
  status_ |= status;
  command_ = static_cast<data_t>((command_ & ~kCmdExecute) | kCmdImmediate);
  if ((command_ & kCmdAutoload) != 0) {
    now_ = written_;
  } else {
    /* Counter stops at 1 */
    now_.length = static_cast<uint16_t>((left_ != 0) ? left_ : 1);
  }
  raise_irq();
}

/** @brief True while the VIC keeps the REC off the bus */
bool Reu::stalled(void)
{
  const bool ba = bus_.ba();
  if (waiting_) {
    if (!ba) return true;
    waiting_ = late_write_ = false;
    return false;
  }
  /* BA for sprite 0 falls too late for the REC in the cycle its DMA switches on */
  if (ba || (phase_ != Phase::First && vic_.sprite0_dma_began())) {
    late_write_ = false;
    return false;
  }
  if (phase_ == Phase::Write && !late_write_) {
    late_write_ = true;
    return false;
  }
  waiting_ = true;
  return true;
}

bool Reu::cycle(const Mos6510 & cpu)
{
  if (US_LIKELY(phase_ == Phase::Idle)) return false;

  if (phase_ == Phase::Armed) {
#if US_TURBO
    if (bus_.turbo_slots() != 0) {
      ff00_next_ = false;
      return false;
    }
#endif
    const bool written = ff00_next_ && cpu.operand_addr() == kTriggerAddr;
    ff00_next_ = cpu.operand_write_next();
    if (!written) return false;
    start();
  }

  if (done_) {
    /* A last write with BA low costs one more cycle once the VIC is done */
    if (phase_ == Phase::Write && late_write_ && !bus_.ba()) waiting_ = true;
    if (waiting_) {
      if (bus_.ba()) { waiting_ = false; phase_ = Phase::Read; }
      return true;
    }
    phase_ = Phase::Idle;
    return false;
  }

  if (!stalled()) transfer();
  return true;
}

#if US_TURBO
bool Reu::turbo_write(addr_t addr)
{
  if (phase_ != Phase::Armed || addr != kTriggerAddr) return false;
  start();
  return true;
}
#endif

data_t Reu::c64_read(void)
{
  const data_t value = mmu_.rec_read(now_.c64);
#if US_DEBUGGER
  if (US_UNLIKELY(bus_.debugger() != nullptr)) bus_.debugger()->dma(now_.c64, value, false);
#endif
  return value;
}

void Reu::c64_write(data_t value)
{
#if US_DEBUGGER
  if (US_UNLIKELY(bus_.debugger() != nullptr)) bus_.debugger()->dma(now_.c64, value, true);
#endif
  mmu_.rec_write(now_.c64, value);
}

/** @brief One cycle on the C64 bus */
void Reu::transfer(void)
{
  switch (mode_) {
    case Mode::ToReu:
      phase_ = Phase::Read;
      latch_ = c64_read();
      store(now_.reu, latch_);
      advance();
      break;

    case Mode::FromReu:
      phase_ = Phase::Write;
      latch_ = load(now_.reu);
      c64_write(latch_);
      advance();
      /* Byte after the last one is fetched too */
      if (left_ == 0) latch_ = load(now_.reu);
      break;

    case Mode::Swap: {
      if (!second_half_) {
        phase_ = Phase::Read;
        from_c64_ = c64_read();
        second_half_ = true;
        return;
      }
      phase_ = Phase::Write;
      const data_t value = load(now_.reu);
      store(now_.reu, from_c64_);
      c64_write(value);
      second_half_ = false;
      advance();
      break;
    }

    case Mode::Verify: {
      phase_ = Phase::Read;
      const bool same = c64_read() == load(now_.reu);
      if (failed_) {
        /* Cycle after a difference looks at the following byte, which can still end the block */
        finish(static_cast<data_t>(kStatusFault | ((left_ == 1 && same) ? kStatusEnd : 0)));
        return;
      }
      advance();
      if (!same) {
        if (left_ == 0) finish(kStatusFault | kStatusEnd);
        failed_ = true;
        return;
      }
      break;
    }
  }
  if (left_ == 0) finish(kStatusEnd);
}

} /* namespace usbsid */

#endif /* US_REU */

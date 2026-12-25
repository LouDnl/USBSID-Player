/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * mmu.cpp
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

#include "mmu.h"

#include "mos6526.h"
#include "mos6569.h"
#include "mos6581_8580.h"
#include "reu.h"
#include "turbo.h"
#include "cart/uci.h"

#include "util/logging.h"

namespace usbsid {

namespace {
/* Cartridge zones with no cartridge in the port read as open bus */
constexpr data_t kOpenBus = 0xff;
} /* namespace */

Mmu::Mmu(Ram & ram, Mos906114Pla & pla)
  : ram_(ram), pla_(pla)
{
  reset();
}

void Mmu::reset(void)
{
  /* All inputs after reset, LORAM HIRAM CHAREN read high (mode 31) */
  port_dir_  = 0x00;
  port_data_ = 0x00;
  vic_bank_  = 0;
  update_banks();
}

data_t Mmu::port_read(void) const
{
  const data_t driven = static_cast<data_t>(port_data_ & port_dir_);
  const data_t floating =
    static_cast<data_t>(kPortInputHigh & static_cast<data_t>(~port_dir_));
  return static_cast<data_t>(driven | floating);
}

void Mmu::update_banks(void)
{
  /* PLA sees the pin level, pull up for an input bit */
  pla_.update(port_read(), pla_.game(), pla_.exrom());
}

data_t Mmu::read_rom(Bank bank, addr_t addr) const
{
  switch (bank) {
    /* Absent BASIC or character ROM reads the RAM underneath */
    case Bank::Basic:
      if (US_UNLIKELY(roms.basic == nullptr)) return ram_.read(addr);
      return roms.basic[addr - kAddrBasicFirstPage];
    case Bank::Kernal:
      return roms.kernal[addr - kAddrKernalFirstPage];
    case Bank::CharRom:
      if (US_UNLIKELY(roms.chargen == nullptr)) return ram_.read(addr);
      return roms.chargen[addr - kAddrCharsFirstPage];
    default:
      return kOpenBus;
  }
}

/**
 * @brief The IO block, a chip only answers if fitted, otherwise the access falls through to the RAM underneath
 * Unmapped IO1 and IO2 return the byte on the VIC bus
 */
data_t Mmu::read_io(addr_t addr)
{
  switch (addr & 0x0f00) {
    case 0x0000: case 0x0100: case 0x0200: case 0x0300: /* $d000-$d3ff VIC */
#if US_TURBO
      if (US_UNLIKELY(turbo_ != nullptr) && turbo_->answers(addr)) return turbo_->io_read(addr);
#endif
      return (vic_ != nullptr) ? vic_->io_read(addr) : ram_.read(addr);
    case 0x0400: case 0x0500: case 0x0600: case 0x0700: /* $d400-$d7ff SID */
      return (sid_ != nullptr) ? sid_->io_read(addr) : ram_.read(addr);
    case 0x0800: case 0x0900: case 0x0a00: case 0x0b00: /* $d800-$dbff color */
      /* color RAM is 4 bits wide, nothing drives the upper nybble: VIC bus byte shows there */
#if US_VIC_ROW
      if (vic_ != nullptr) return static_cast<data_t>(ram_.read_color(addr) | (vic_->bus_byte(*this) & 0xf0));
#endif
      return ram_.read_color(addr);
    case 0x0c00:                                        /* $dc00-$dcff CIA1 */
      return (cia1_ != nullptr) ? cia1_->io_read(addr) : ram_.read(addr);
    case 0x0d00:                                        /* $dd00-$ddff CIA2 */
      return (cia2_ != nullptr) ? cia2_->io_read(addr) : ram_.read(addr);
    case 0x0e00:                                        /* $de00-$deff IO1 */
      if (io1_ != nullptr) return io1_->io_read(addr);
      return (vic_ != nullptr) ? vic_->bus_byte(*this) : ram_.read(addr);
    default:                                            /* $df00-$dfff IO2 */
      if (io2_ != nullptr && io2_->answers(addr)) return io2_->io_read(addr);
#if US_REU
      if (reu_ != nullptr && reu_->answers(addr)) return reu_->io_read(addr);
#endif
#if US_UCI
      if (US_UNLIKELY(uci_ != nullptr) && uci_->answers(addr)) return uci_->io_read(addr);
#endif
      return (vic_ != nullptr) ? vic_->bus_byte(*this) : ram_.read(addr);
  }
}

void Mmu::write_io(addr_t addr, data_t value)
{
  switch (addr & 0x0f00) {
    case 0x0000: case 0x0100: case 0x0200: case 0x0300:
#if US_TURBO
      if (US_UNLIKELY(turbo_ != nullptr)) turbo_->io_write(addr, value);
#endif
      if (vic_ != nullptr) vic_->io_write(addr, value);
      else ram_.write(addr, value);
      break;
    case 0x0400: case 0x0500: case 0x0600: case 0x0700:
      if (sid_ != nullptr) sid_->io_write(addr, value);
      else ram_.write(addr, value);
      break;
    case 0x0800: case 0x0900: case 0x0a00: case 0x0b00:
      ram_.write_color(addr, value);
      break;
    case 0x0c00:
      if (cia1_ != nullptr) cia1_->io_write(addr, value);
      else ram_.write(addr, value);
      break;
    case 0x0d00:
      if (cia2_ != nullptr) cia2_->io_write(addr, value);
      else ram_.write(addr, value);
      break;
    case 0x0e00:
      if (io1_ != nullptr) io1_->io_write(addr, value);
      else ram_.write(addr, value);
      break;
    default:
#if US_REU
      if (reu_ != nullptr && reu_->answers(addr) && !(io2_ != nullptr && io2_->answers(addr))) {
        reu_->io_write(addr, value);
        break;
      }
#endif
#if US_UCI
      if (US_UNLIKELY(uci_ != nullptr) && uci_->answers(addr) && !(io2_ != nullptr && io2_->answers(addr))) {
        uci_->io_write(addr, value);
        break;
      }
#endif
      if (io2_ != nullptr) io2_->io_write(addr, value);
      else ram_.write(addr, value);
      break;
  }
}

data_t Mmu::read(addr_t addr)
{
  /* 6510 port is handled first */
  if (US_UNLIKELY(addr <= kAddrMemoryLayout)) {
    return (addr == kAddrDataDirection) ? port_dir_ : port_read();
  }

  const Bank bank = pla_.bank_for_page(static_cast<uint8_t>(addr >> 12));
  switch (bank) {
    case Bank::Ram: {
      const data_t value = ram_.read(addr);
      US_LOG_IF(read_writes, "[R] $%04x:%02x ram\n", addr, value);
      return value;
    }
    case Bank::Io:      return read_io(addr);
    case Bank::Basic:
    case Bank::Kernal:
    case Bank::CharRom: {
      const data_t value = read_rom(bank, addr);
      US_LOG_IF(rom_rw, "[R] $%04x:%02x %s\n", addr, value,
                (bank == Bank::Basic) ? "basic"
                : (bank == Bank::Kernal) ? "kernal" : "chargen");
      US_LOG_IF(read_writes, "[R] $%04x:%02x rom\n", addr, value);
      return value;
    }
    case Bank::CartLo:
    case Bank::CartHi:
    case Bank::Open:
    default:
      /* No cartridge support, open bus */
      return kOpenBus;
  }
}

#if US_DEBUGGER
data_t Mmu::peek(addr_t addr)
{
  if (addr <= kAddrMemoryLayout) return (addr == kAddrDataDirection) ? port_dir_ : port_read();
  const Bank bank = pla_.bank_for_page(static_cast<uint8_t>(addr >> 12));
  if (bank == Bank::Ram) return ram_.read(addr);
  return (bank == Bank::Io) ? peek_io(addr) : read_rom(bank, addr);
}

data_t Mmu::peek_io(addr_t addr)
{
  const auto floating = [&]() { return (vic_ != nullptr) ? vic_->peek_bus_byte(*this) : ram_.read(addr); };
  switch (addr & 0x0f00) {
    case 0x0000: case 0x0100: case 0x0200: case 0x0300:
      if (turbo_ != nullptr && turbo_->answers(addr)) return turbo_->io_read(addr);
      return (vic_ != nullptr) ? vic_->io_peek(addr) : ram_.read(addr);
    case 0x0400: case 0x0500: case 0x0600: case 0x0700:
      return (sid_ != nullptr) ? sid_->io_peek(addr) : ram_.read(addr);
    case 0x0800: case 0x0900: case 0x0a00: case 0x0b00:
      return static_cast<data_t>(ram_.read_color(addr) | (vic_ != nullptr ? floating() & 0xf0 : 0));
    case 0x0c00:
      return (cia1_ != nullptr) ? cia1_->io_peek(addr) : ram_.read(addr);
    case 0x0d00:
      return (cia2_ != nullptr) ? cia2_->io_peek(addr) : ram_.read(addr);
    case 0x0e00:
      return (io1_ != nullptr) ? io1_->io_peek(addr) : floating();
    default:
      if (io2_ != nullptr && io2_->answers(addr)) return io2_->io_peek(addr);
      if (reu_ != nullptr && reu_->answers(addr)) return reu_->io_peek(addr);
      if (uci_ != nullptr && uci_->answers(addr)) return uci_->io_peek(addr);
      return floating();
  }
}
#endif

void Mmu::write(addr_t addr, data_t value)
{
  if (US_UNLIKELY(addr <= kAddrMemoryLayout)) {
    if (addr == kAddrDataDirection) {
      port_dir_ = value;
    } else {
      port_data_ = value;
    }
    US_LOG_IF(pla, "[PLA] $%04x:%02x port, new mode %02x\n", addr, value,
              port_read());
    /* RAM underneath keeps a copy, VIC reads it as RAM */
    ram_.dma_write(addr, value);
    update_banks();
    return;
  }

  const Bank bank = pla_.bank_for_page(static_cast<uint8_t>(addr >> 12));
  if (bank == Bank::Io) {
    write_io(addr, value);
    return;
  }

  /* Writes always land in the RAM underneath (write through KERNAL ROM) */
  US_LOG_IF(read_writes, "[W] $%04x:%02x ram\n", addr, value);
  ram_.write(addr, value);
}

data_t Mmu::vic_read(addr_t addr) const
{
  const addr_t base = static_cast<addr_t>(vic_bank_ << 14);
  const addr_t full = static_cast<addr_t>(base | (addr & 0x3fff));

  /* The character generator appears at $1000-$1fff of the two even banks */
  if (vic_reads_chargen(addr)) {
    return roms.chargen[(addr & 0x0fff)];
  }
  return ram_.dma_read(full);
}

#if US_VIC_ROW
void Mmu::vic_read_block(addr_t addr, data_t * to, size_t n) const
{
  for (size_t i = 0; i < n; i++) to[i] = vic_read(static_cast<addr_t>(addr + i));
}
#endif

} /* namespace usbsid */

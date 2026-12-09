/*
 * Motorola 68B50 ACIA emulation
 * (for Midi and or Uart communication)
 * Copyright (c) 2025, LouD <emudore@mail.loudai.nl>
 *
 * MC68B50.cpp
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

#include "MC68B50.h"

#if defined(EMBEDDED) && EMBEDDED
extern "C" {
  #include "globals.h"
  #include "pico/util/queue.h"  /* Inter core queue */
  #include "midi.h"
  extern queue_t c64midi_queue;
}
#endif

namespace usbsid {

MC68B50::MC68B50(Bus & bus)
  : bus_(bus)
{
  reset();
}

void MC68B50::reset(void)
{
  regs_[STATUS] = TDRE; /* Set TDRE default to empty */
  regs_[CONTROL] = 0;   /* Receive interrupt off */
  update_irq();
}

void MC68B50::update_irq(void)
{
  const bool raise = (regs_[CONTROL] & INTEN) && (regs_[STATUS] & RDRF);
  if (raise) regs_[STATUS] |= IRQ;
  else regs_[STATUS] &= ~IRQ;
  bus_.set_irq(IrqSource::Expansion, raise);
}

/**
 * @brief Read a byte from the MC6850 readable registers
 * (Datel/Kerberos, see ACIARegisters_all_unused for other brands)
 */
data_t MC68B50::io_read(addr_t addr)
{
  const uint8_t r = static_cast<uint8_t>(addr & 0x0f);
  data_t retval = 0;
  switch (r) {
    case CONTROL: /* $de04 ~ control register ~ write only */
      break;
    case STATUS:  /* $de06 ~ status register  ~ read only */
#if !(defined(EMBEDDED) && EMBEDDED)
      /* Poll loop gets next host byte on STATUS read, not one per frame */
      if (!(regs_[STATUS] & RDRF)) process_midi();
#endif
      retval = regs_[STATUS];
      break;
    case TXDR:    /* $de05 ~ TX register      ~ write only */
      break;
    case RXDR:    /* $de07 ~ RX register      ~ read only */
      regs_[STATUS] &= ~RDRF; /* Clear RDRF and IRQ on read */
      update_irq();
      retval = regs_[RXDR];
      break;
    default:      /* default always returns whatever was last written */
      retval = regs_[r];
      break;
  }
  return retval;
}

/**
 * @brief Write a byte to the MC6850 writeable registers (Datel/Kerberos)
 */
void MC68B50::io_write(addr_t addr, data_t value)
{
  const uint8_t r = static_cast<uint8_t>(addr & 0x0f);
  switch (r) {
    case CONTROL: /* $de04 ~ control register ~ write only */
      /* Only master reset (both counter divide bits set) matters for the Cynthcart 8N1 setup */
      if ((value & CR0CR1SEL) == RES) reset();
      regs_[CONTROL] = value;
      update_irq(); /* CR7 may be enabled with a byte already waiting */
      return;
    case STATUS:  /* $de06 ~ status register  ~ read only */
      return;
    case TXDR:    /* $de05 ~ TX register      ~ write only */
      regs_[TXDR] = value;
      return;
    case RXDR:    /* $de07 ~ RX register      ~ read only */
      return;
    default:      /* default always writes to the scratch register */
      regs_[r] = value;
      return;
  }
}

inline void MC68B50::process_midi(void)
{
  if (regs_[STATUS] & RDRF) return; /* data already waiting to be read */

  #if defined(EMBEDDED) && EMBEDDED
  /* Lock free check, runs every instruction. Remove below takes the lock */
  if (queue_get_level_unsafe(&c64midi_queue) != 0) {
    c64midi_queue_entry_t cq_entry;
    if (queue_try_remove(&c64midi_queue, &cq_entry)) {
      regs_[RXDR] = cq_entry.data;       /* Add data to the RXDR */
      regs_[STATUS] |= RDRF;             /* Data available */
      update_irq();
    }
  }
  #else
  /* Host: one byte per MIDI byte time at most */
  if (rx_queue_ == nullptr) return;
  if (rx_started_ && bus_.cycles() - rx_at_ < kRxByteCycles) return;
  uint8_t byte = 0;
  if (!rx_queue_->pop(byte)) return;
  rx_at_ = bus_.cycles();
  rx_started_ = true;
  regs_[RXDR] = byte;
  regs_[STATUS] |= RDRF;
  update_irq();
  #endif
}

/**
 * @brief Drain one queued MIDI byte if there is room
 */
void MC68B50::emulate(void)
{
  process_midi();
}

} /* namespace usbsid */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * machine.cpp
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

#include "machine.h"

#if US_REU
#include <utility>
#endif

namespace usbsid {

Machine::Machine(void)
  : mmu_(ram_, pla_), cpu_(mmu_, bus_),
    cia1_(bus_, CiaLine::Irq), cia2_(bus_, CiaLine::Nmi),
    vic_(bus_, VideoModel::Pal6569), light_pen_(vic_), keyboard_(cia1_), sid_(bus_, null_sid_)
{
  bus_.attach_cpu(&cpu_);
  /* Direct calls by real type, 4 per cycle */
  bus_.attach_fast(&vic_, &cia1_, &cia2_, &cpu_);
  cpu_.attach_mmu(&mmu_);
  bus_.attach_cia1(&cia1_);
  bus_.attach_cia2(&cia2_);
  bus_.attach_vic(&vic_);
  mmu_.attach_cia1(&cia1_);
  mmu_.attach_cia2(&cia2_);
  mmu_.attach_vic(&vic_);
#if US_VIC_ROW
  vic_.attach_mmu(&mmu_);
#endif
  mmu_.attach_sid(&sid_);
  sid_.attach_pla(&pla_);
  /* FM/OPL addresses are in the second expansion IO page */
  mmu_.attach_io2(&sid_);
  cia2_.set_port_observer(this);
  cia1_.set_port_observer(&light_pen_);
  vic_.set_frame_observer(&sid_);
  set_video_model(VideoModel::Pal6569);
  power_on();
}

void Machine::set_video_model(VideoModel model)
{
  vic_.set_model(model);
  /* CIAs divide the system clock down to the TOD tick */
  cia1_.set_clock_hz(vic_.timing().clock_hz);
  cia2_.set_clock_hz(vic_.timing().clock_hz);
}

void Machine::cia_port_changed(uint8_t port, data_t value)
{
  /* CIA2 port A bits 0 and 1 select the 16 KB VIC bank, inverted (%11 = bank 0) */
  if (port == 0) {
    mmu_.set_vic_bank(static_cast<uint8_t>(~value & 0x03));
  }
}

#if US_REU
bool Machine::set_reu(uint32_t kb, ReuImage image)
{
  const bool same = reu_ && reu_->size_kb() == kb;
  if (!same) {
    bus_.attach_reu(nullptr);
    mmu_.attach_reu(nullptr);
    reu_.reset();
  }
  if (kb == 0) return true;
  if (!reu_) reu_.reset(new Reu(bus_, mmu_, vic_));
  if (!reu_->configure(kb, std::move(image))) {
    bus_.attach_reu(nullptr);
    mmu_.attach_reu(nullptr);
    reu_.reset();
    return false;
  }
  bus_.attach_reu(reu_.get());
  mmu_.attach_reu(reu_.get());
  return true;
}

bool Machine::reu_hidden(void) const
{
  uint8_t chip = 0;
  return reu_ && sid_.translate(0xdf00, chip) != kSidNotMapped;
}
#endif

#if US_TURBO
bool Machine::set_turbo(const TurboConfig & config)
{
  if (!turbo_.configure(config)) return false;
  mmu_.attach_turbo(turbo_.has_registers() ? &turbo_ : nullptr);
  return true;
}
#endif

#if US_UCI
bool Machine::set_uci(const UciConfig & config)
{
  bus_.attach_uci(nullptr);
  bus_.set_irq(IrqSource::Uci, false);
  mmu_.attach_uci(nullptr);
  uci_.reset();
  if (!config.on) return true;
  uci_.reset(new Uci(bus_, sid_, turbo_));
  if (!uci_->configure(config)) { uci_.reset(); return false; }
  mmu_.attach_uci(uci_.get());
  return true;
}

bool Machine::uci_hidden(void) const
{
  uint8_t chip = 0;
  return uci_ && sid_.translate(0xdf1c, chip) != kSidNotMapped;
}
#endif

void Machine::power_on(void)
{
  ram_.reset();
  pla_.reset();
  mmu_.reset();
  bus_.reset(); /* Also resets the cpu */
#if US_REU
  if (reu_) reu_->power_on();
#endif
#if US_TURBO
  turbo_.reset();
#endif
#if US_UCI
  if (uci_) uci_->power_on();
#endif
#if US_DEBUGGER
  debugger_.restart();
#endif
}

void Machine::reset(void)
{
  pla_.reset();
  mmu_.reset();
  cia1_.reset();
  cia2_.reset();
  vic_.reset();
  sid_.reset();
#if US_REU
  if (reu_) reu_->reset();
#endif
#if US_TURBO
  turbo_.reset();
#endif
#if US_UCI
  if (uci_) uci_->reset();
#endif
  cpu_.reset();
}

void Machine::run(cycle_t cycles)
{
  bus_.run(cycles);
}

#if US_DEBUGGER
bool Machine::run_until(cycle_t end)
{
  if (US_UNLIKELY(debugger_.armed() || bus_.held())) return bus_.run_debug(debugger_, end);
  if (bus_.cycles() < end) bus_.run(end - bus_.cycles());
  return true;
}

bool Machine::finish_instruction(void)
{
  while (!cpu_.instruction_done() && !debugger_.halted()) {
    debugger_.settle();
    bus_.run_debug(debugger_, bus_.cycles() + 1);
  }
  return !debugger_.stopped();
}

void Machine::debug_write(addr_t addr, data_t value)
{
  if (mmu_.is_io(addr)) {
    debug_write_io(addr, value);
    return;
  }
  mmu_.write(addr, value);
  if (reu_ && reu_->turbo_write(addr)) cpu_.restart_cycle();
}

void Machine::debug_write_io(addr_t addr, data_t value)
{
  cpu_.restart_cycle();
  mmu_.poke_io(addr, value);
}
#endif

void Machine::step_instruction(void)
{
  do {
    bus_.tick();
  } while (!cpu_.instruction_done());
}

} /* namespace usbsid */

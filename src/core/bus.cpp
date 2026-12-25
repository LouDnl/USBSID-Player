/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * bus.cpp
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

#include "bus.h"
#include "util/profile.h"

#include "mos6510.h"
#include "mos6526.h"
#include "mos6569.h"
#include "debugger.h"

namespace usbsid {

Bus::Bus(void)
{
}

void Bus::attach_vic(ClockedDevice * vic)
{
  vic_ = vic;
}

void Bus::attach_cia1(ClockedDevice * cia1)
{
  cia1_ = cia1;
}

void Bus::attach_cia2(ClockedDevice * cia2)
{
  cia2_ = cia2;
}

void Bus::attach_cpu(ClockedDevice * cpu)
{
  cpu_ = cpu;
}

void Bus::reset(void)
{
  cycles_    = 0;
  irq_lines_ = 0;
  nmi_lines_ = 0;
  nmi_edge_  = false;
#if US_DEBUGGER
  held_ = in_cycle_ = false;
#endif
  set_ba(true);

  /* Reset in tick order */
  if (vic_  != nullptr) vic_->reset();
  if (cia1_ != nullptr) cia1_->reset();
  if (cia2_ != nullptr) cia2_->reset();
  if (cpu_  != nullptr) cpu_->reset();
}

void Bus::attach_fast(Mos6569 * vic, Mos6526 * cia1, Mos6526 * cia2,
                      Mos6510 * cpu)
{
  fast_vic_ = vic;
  fast_cia1_ = cia1;
  fast_cia2_ = cia2;
  fast_cpu_ = cpu;
  vic_wake_ = 1;
  cia1_wake_ = 1;
  cia2_wake_ = 1;
}

void Bus::cia_rescheduled(const Mos6526 * who)
{
  if (who == fast_cia1_) cia1_wake_ = 1;
  else if (who == fast_cia2_) cia2_wake_ = 1;
}

/* One PHI2 cycle, direct calls by real type when a whole machine is attached
   (indirect calls predict badly on Cortex-M33) */
#if defined(US_PROFILE) && US_PROFILE
Profile profile;
#endif

/** @brief VIC and CIA part of a cycle */
US_ALWAYS_INLINE void Bus::wake_chips(void)
{
  if (US_UNLIKELY(--vic_wake_ == 0)) {
    US_PROF(woke_vic);
    fast_vic_->catch_up(cycles_ + 1);
    vic_wake_ = fast_vic_->cycles_to_event();
  }

  /* CIAs are only looked at when an event is due, reads catch them up */
  if (US_UNLIKELY(--cia1_wake_ == 0)) {
    US_PROF(woke_cia1);
    fast_cia1_->catch_up(cycles_ + 1);
    cia1_wake_ = fast_cia1_->cycles_to_event();
  }
  if (US_UNLIKELY(--cia2_wake_ == 0)) {
    US_PROF(woke_cia2);
    fast_cia2_->catch_up(cycles_ + 1);
    cia2_wake_ = fast_cia2_->cycles_to_event();
  }
}

void Bus::tick(void)
{
  in_cycle_ = true;
  US_PROF(ticks);

  if (US_LIKELY(fast_cpu_ != nullptr)) {
    wake_chips();
    fast_cpu_->tick();
    if (US_UNLIKELY(extra_ != nullptr)) extra_->tick();
    ++cycles_;
    in_cycle_ = false;
    return;
  }

  /* One chip at a time */
  if (vic_ != nullptr)  vic_->tick();
  if (cia1_ != nullptr) cia1_->tick();
  if (cia2_ != nullptr) cia2_->tick();
  if (cpu_ != nullptr)  cpu_->tick();
  if (extra_ != nullptr) extra_->tick();
  ++cycles_;
  in_cycle_ = false;
}

void Bus::run(cycle_t n)
{
  while (n-- != 0) {
    tick();
  }
}

#if US_DEBUGGER
bool Bus::run_debug(Debugger & debugger, cycle_t end)
{
  debugger.begin();
  debugger_ = &debugger;
  update_watch();
  bool on = true;
  while (cycles_ < end) {
    if (!held_) {
      in_cycle_ = true;
      wake_chips();
    }
    held_ = false;
    if (US_UNLIKELY(fast_cpu_->jammed())) debugger.jammed(*fast_cpu_);
    else fast_cpu_->tick();
    if (US_UNLIKELY(debugger.halted())) {
      held_ = true;
      on = false;
      break;
    }
    if (extra_ != nullptr) extra_->tick();
    ++cycles_;
    in_cycle_ = false;
    if (!debugger.armed()) break;
  }
  debugger_ = nullptr;
  update_watch();
  if (on && cycles_ < end) run(end - cycles_);
  return on;
}
#endif

} /* namespace usbsid */

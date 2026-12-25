/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * input_state.h
 * Keys, joysticks and RESTORE held by an interactive frontend,
 * put on a machine once per frame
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

#pragma once
#ifndef _US_IO_INPUT_STATE_H_
#define _US_IO_INPUT_STATE_H_

#include <cstdint>

#include "keyboard.h"
#include "machine.h"
#include "types.h"

namespace usbsid {

/* Joystick bits as on a CIA port, set = pressed */
constexpr uint8_t kJoyUp    = 0x01;
constexpr uint8_t kJoyDown  = 0x02;
constexpr uint8_t kJoyLeft  = 0x04;
constexpr uint8_t kJoyRight = 0x08;
constexpr uint8_t kJoyFire  = 0x10;

/**
 * @brief Input held between frames
 *
 * Collect changes at any moment, apply() puts them on the machine before a frame.
 * A press shorter than a frame stays down for one whole frame. Not thread safe
 */
class InputState
{
  public:
    /**
     * @brief Hold a key or let it go, repeated presses count once
     *
     * With key.shift set left Shift is down as long as any such key is, or Shift itself.
     * A shifted and a plain key on one matrix place are held apart
     */
    void set_key(KeyPos key, bool pressed)
    {
      if (key.row > 7 || key.col > 7) return;
      const uint64_t bit = place(key);
      const int s = key.shift ? 1 : 0;
      if (pressed) {
        tapped_[s] |= bit & ~held_[s];
        held_[s] |= bit;
      } else {
        held_[s] &= ~bit;
      }
    }

    /**
     * @brief Take over all bits of one joystick
     *
     * @param port  1 ($dc01) or 2 ($dc00)
     * @param bits  kJoyUp to kJoyFire
     */
    void set_joystick(uint8_t port, uint8_t bits)
    {
      if (port < 1 || port > 2) return;
      const int p = port - 1;
      bits &= 0x1f;
      /* A short press ends when its axis moves again */
      if (bits & (kJoyUp | kJoyDown)) joy_tapped_[p] &= static_cast<uint8_t>(~(kJoyUp | kJoyDown));
      if (bits & (kJoyLeft | kJoyRight)) joy_tapped_[p] &= static_cast<uint8_t>(~(kJoyLeft | kJoyRight));
      joy_tapped_[p] = static_cast<uint8_t>(joy_tapped_[p] | (bits & ~joy_[p]));
      joy_[p] = bits;
    }

    /** @brief Press RESTORE, an NMI in the following frame */
    void press_restore(void) { restore_ = true; }

    /** @brief Let everything up, RESTORE included */
    void release_all(void)
    {
      held_[0] = held_[1] = 0;
      joy_[0] = joy_[1] = 0;
      drop_taps();
    }

    /** @brief Forget short presses and RESTORE that no frame has seen, held ones stay */
    void drop_taps(void)
    {
      tapped_[0] = tapped_[1] = 0;
      joy_tapped_[0] = joy_tapped_[1] = 0;
      restore_ = false;
    }

    /**
     * @brief Put state on CIA1 and the NMI line, call before each frame
     *
     * Held keys are set again every frame, typed text (Keyboard::type) lets shared keys go
     */
    void apply(Machine & machine)
    {
      Mos6526 & cia = machine.cia1();
      const uint64_t shifted = held_[1] | tapped_[1];
      uint64_t want = held_[0] | tapped_[0] | shifted;
      if (shifted != 0) want |= place(kKeyLShift);
      const uint64_t touch = want | down_;
      if (touch != 0) {
        for (uint8_t i = 0; i < 64; i++) {
          if ((touch >> i) & 1) {
            cia.set_key(static_cast<uint8_t>(i >> 3), static_cast<uint8_t>(i & 7), ((want >> i) & 1) != 0);
          }
        }
      }
      down_ = want;

      /* Port 1 shares its lines with matrix columns, port 2 with rows */
      cia.set_port_b_input(static_cast<data_t>(~(joy_[0] | joy_tapped_[0])));
      cia.set_port_a_input(static_cast<data_t>(~(joy_[1] | joy_tapped_[1])));

      /* Edge stays latched until the CPU takes it, none while CIA2 holds this line */
      if (restore_) {
        machine.bus().set_nmi(NmiSource::Restore, true);
        machine.bus().set_nmi(NmiSource::Restore, false);
      }
      drop_taps();
    }

  private:
    static constexpr uint64_t place(KeyPos key) { return uint64_t{1} << (key.row * 8 + key.col); }

    uint64_t held_[2] = { 0, 0 };    /* plain keys, keys with Shift */
    uint64_t tapped_[2] = { 0, 0 };  /* pressed since the last frame */
    uint64_t down_ = 0;              /* set on CIA1 by apply() */
    uint8_t joy_[2] = { 0, 0 };      /* port 1, port 2 */
    uint8_t joy_tapped_[2] = { 0, 0 };
    bool restore_ = false;
};

} /* namespace usbsid */

#endif /* _US_IO_INPUT_STATE_H_ */

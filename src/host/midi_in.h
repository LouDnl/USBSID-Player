/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * midi_in.h
 * Host MIDI input for command line C64 screen builds (--midi-in): RtMidiIn
 * port feeding MidiRxQueue, drained by emulated Datel MIDI cartridge (MC68B50)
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
#ifndef _US_HOST_MIDI_IN_H_
#define _US_HOST_MIDI_IN_H_

#include <cstdlib>
#include <string>
#include <vector>

#include "cart/midi_rx_queue.h"

class RtMidiIn;

namespace usbsid {

/**
 * @brief Pick port for --midi-in PORT, no RtMidi needed
 *
 * All digits: port index. Otherwise first port whose name holds PORT
 *
 * @return port index, -1 if nothing matches
 */
inline int midi_port_match(const std::vector<std::string> & names, const char * spec)
{
  if (spec == nullptr || spec[0] == '\0') return -1;
  bool digits = true;
  for (const char * c = spec; *c != '\0'; c++) {
    if (*c < '0' || *c > '9') { digits = false; break; }
  }
  if (digits) {
    const unsigned long idx = strtoul(spec, nullptr, 10);
    return (idx < names.size()) ? static_cast<int>(idx) : -1;
  }
  for (size_t i = 0; i < names.size(); i++) {
    if (names[i].find(spec) != std::string::npos) return static_cast<int>(i);
  }
  return -1;
}

/**
 * @brief One RtMidiIn port pushing every received byte into a MidiRxQueue
 *
 * Sysex kept, MIDI clock and active sensing ignored (RtMidi defaults for those two)
 */
class MidiIn
{
  public:
    MidiIn(void) = default;
    ~MidiIn(void);
    MidiIn(const MidiIn &) = delete;
    MidiIn & operator=(const MidiIn &) = delete;

    /** @brief Names of every MIDI input port, index is port number */
    static std::vector<std::string> port_names(void);
    /** @brief Print input ports for --midi-in list */
    static void list_ports(void);

    /** @brief Open port index, bytes go into queue; false on failure */
    bool open(int port, MidiRxQueue & queue);
    void close(void);

    const std::string & name(void) const { return name_; }

  private:
    RtMidiIn * in_ = nullptr;
    std::string name_;
};

} /* namespace usbsid */

#endif /* _US_HOST_MIDI_IN_H_ */

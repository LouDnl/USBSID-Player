/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * midi_in.cpp
 * Host MIDI input for command line C64 screen builds (--midi-in)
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

#include <cstdio>

#include "RtMidi.h"
#include "midi_in.h"
#include "midi_system.h"

namespace usbsid {

namespace {

/* RtMidi input thread: one complete message per call, running status already expanded */
void on_midi(double, std::vector<unsigned char> * message, void * user)
{
  if (message == nullptr || message->empty() || user == nullptr) return;
  static_cast<MidiRxQueue *>(user)->push(message->data(), message->size());
}

/* Errors go to stderr through RtMidi's own default, nothing thrown in this vendored copy */

} /* namespace */

MidiIn::~MidiIn(void)
{
  close();
}

std::vector<std::string> MidiIn::port_names(void)
{
  std::vector<std::string> names;
  if (!midi_system()) return names;
  RtMidiIn probe;
  const unsigned int n = probe.getPortCount();
  for (unsigned int i = 0; i < n; i++) names.push_back(probe.getPortName(i));
  return names;
}

void MidiIn::list_ports(void)
{
  const std::vector<std::string> names = port_names();
  std::fprintf(stdout, "Available Midi input ports: %zu\n", names.size());
  for (size_t i = 0; i < names.size(); i++)
    std::fprintf(stdout, "  Port %zu : %s\n", i, names[i].c_str());
}

bool MidiIn::open(int port, MidiRxQueue & queue)
{
  close();
  if (port < 0 || !midi_system()) return false;
  in_ = new RtMidiIn(RtMidi::UNSPECIFIED, "USBSID-Player", 1024);
  if (static_cast<unsigned int>(port) >= in_->getPortCount()) { close(); return false; }
  name_ = in_->getPortName(static_cast<unsigned int>(port));
  /* Callback before open: no byte waits in RtMidi's own queue */
  in_->setCallback(on_midi, &queue);
  in_->ignoreTypes(false, true, true);
  in_->openPort(static_cast<unsigned int>(port), "Datel MIDI in");
  if (!in_->isPortOpen()) { close(); return false; }
  return true;
}

void MidiIn::close(void)
{
  if (in_ == nullptr) return;
  if (in_->isPortOpen()) in_->closePort();
  delete in_;
  in_ = nullptr;
}

} /* namespace usbsid */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * midi_system.h
 * Check for a MIDI system before RtMidi is used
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
#ifndef _US_SID_MIDI_SYSTEM_H_
#define _US_SID_MIDI_SYSTEM_H_

#if defined(__LINUX_ALSA__)
#include <alsa/asoundlib.h>
#endif

namespace usbsid {

/** @brief False when RtMidi cannot be used: it crashes without an ALSA sequencer */
inline bool midi_system(void)
{
#if defined(__LINUX_ALSA__)
  snd_seq_t * seq = nullptr;
  if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, SND_SEQ_NONBLOCK) < 0) return false;
  snd_seq_close(seq);
#endif
  return true;
}

} /* namespace usbsid */

#endif /* _US_SID_MIDI_SYSTEM_H_ */

/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_midi_in.cpp
 * --midi-in without RtMidi: MidiRxQueue into MC68B50 (Datel layout) status and
 * data reads, byte pacing, back pressure, receive IRQ, full queue drops, port match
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
#include <cstring>
#include <string>
#include <vector>

#include "core/bus.h"
#include "cart/MC68B50.h"
#include "cart/midi_rx_queue.h"
#include "host/midi_in.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

constexpr addr_t kControl = 0xde04;
constexpr addr_t kStatus  = 0xde06;
constexpr addr_t kData    = 0xde07;
constexpr data_t kRdrf = 0x01;
constexpr data_t kTdre = 0x02;
constexpr data_t kIrq  = 0x80;
constexpr uint8_t kExpansion = static_cast<uint8_t>(IrqSource::Expansion);

void test_receive_polled(void)
{
  Bus bus;
  MC68B50 acia(bus);
  MidiRxQueue queue;

  US_CHECK_EQ_U(acia.io_read(kStatus), kTdre, "no source: status TDRE only");
  acia.set_rx_queue(&queue);
  US_CHECK_EQ_U(acia.io_read(kStatus), kTdre, "empty queue: RDRF clear");

  const uint8_t note[3] = { 0x90, 0x3c, 0x64 };
  US_CHECK_EQ_U(queue.push(note, 3), 0, "push 3: none dropped");
  bus.cycles(1000);

  /* Frame boundary drain */
  acia.emulate();
  US_CHECK_EQ_U(acia.io_read(kStatus) & kRdrf, kRdrf, "emulate: RDRF set");
  US_CHECK_EQ_U(acia.io_read(kStatus) & kIrq, 0, "CR7 clear: no IRQ bit");
  US_CHECK_EQ_U(bus.irq_sources() & kExpansion, 0, "CR7 clear: IRQ line low");
  US_CHECK_EQ_U(acia.io_read(kData), 0x90, "first byte 0x90");
  US_CHECK_EQ_U(acia.io_read(kStatus) & kRdrf, 0, "same cycle: next byte waits");

  /* Next byte arrives on STATUS read after one byte time */
  bus.cycles(1000 + 319);
  US_CHECK_EQ_U(acia.io_read(kStatus) & kRdrf, 0, "319 cycles: still waiting");
  bus.cycles(1000 + 320);
  US_CHECK_EQ_U(acia.io_read(kStatus) & kRdrf, kRdrf, "320 cycles: status read pulls byte");

  /* Back pressure: unread byte stays, rest stays queued, no overrun bit */
  bus.cycles(50000);
  acia.emulate();
  US_CHECK_EQ_U(queue.size(), 1, "RDRF set: third byte still queued");
  US_CHECK_EQ_U(acia.io_read(kStatus) & 0x20, 0, "no RO bit");
  US_CHECK_EQ_U(acia.io_read(kData), 0x3c, "second byte 0x3c");
  bus.cycles(60000);
  US_CHECK_EQ_U(acia.io_read(kStatus) & kRdrf, kRdrf, "third byte loaded");
  US_CHECK_EQ_U(acia.io_read(kData), 0x64, "third byte 0x64");
  bus.cycles(70000);
  US_CHECK_EQ_U(acia.io_read(kStatus) & kRdrf, 0, "queue drained: RDRF clear");
  US_CHECK_EQ_U(queue.size(), 0, "queue empty");
}

void test_receive_irq(void)
{
  Bus bus;
  MC68B50 acia(bus);
  MidiRxQueue queue;
  acia.set_rx_queue(&queue);

  acia.io_write(kControl, 0x03);  /* master reset */
  acia.io_write(kControl, 0x95);  /* CR7 receive IRQ, 8N1, divide 16 */
  const uint8_t b = 0xf8;
  queue.push(&b, 1);
  bus.cycles(5000);
  acia.emulate();
  US_CHECK_EQ_U(bus.irq_sources() & kExpansion, kExpansion, "CR7 set: IRQ line high");
  US_CHECK_EQ_U(acia.io_read(kStatus) & (kIrq | kRdrf), kIrq | kRdrf, "status IRQ and RDRF");
  US_CHECK_EQ_U(acia.io_read(kData), 0xf8, "byte 0xf8");
  US_CHECK_EQ_U(bus.irq_sources() & kExpansion, 0, "data read: IRQ line low");
  US_CHECK_EQ_U(acia.io_read(kStatus) & kIrq, 0, "data read: IRQ bit clear");
}

void test_irq_enable_late(void)
{
  Bus bus;
  MC68B50 acia(bus);
  MidiRxQueue queue;
  acia.set_rx_queue(&queue);

  const uint8_t b = 0x90;
  queue.push(&b, 1);
  bus.cycles(5000);
  acia.emulate();
  US_CHECK_EQ_U(bus.irq_sources() & kExpansion, 0, "CR7 clear: IRQ line low");
  acia.io_write(kControl, 0x95);
  US_CHECK_EQ_U(bus.irq_sources() & kExpansion, kExpansion, "CR7 enabled late: IRQ line high");
  US_CHECK_EQ_U(acia.io_read(kStatus) & kIrq, kIrq, "CR7 enabled late: IRQ bit");
  acia.io_write(kControl, 0x15);
  US_CHECK_EQ_U(bus.irq_sources() & kExpansion, 0, "CR7 disabled: IRQ line low");
  acia.io_write(kControl, 0x95);
  acia.io_write(kControl, 0x03);  /* master reset */
  US_CHECK_EQ_U(bus.irq_sources() & kExpansion, 0, "master reset: IRQ line low");
  US_CHECK_EQ_U(acia.io_read(kStatus), kTdre, "master reset: status TDRE only");
}

void test_queue_full(void)
{
  MidiRxQueue queue;
  std::vector<uint8_t> bytes(MidiRxQueue::kSize + 5, 0x42);
  US_CHECK_EQ_U(queue.push(bytes.data(), bytes.size()), 5, "5 over size dropped");
  US_CHECK_EQ_U(queue.dropped(), 5, "dropped count 5");
  US_CHECK_EQ_U(queue.received(), MidiRxQueue::kSize + 5, "received counts dropped too");
  US_CHECK_EQ_U(queue.size(), MidiRxQueue::kSize, "ring full");
  uint8_t v = 0;
  US_CHECK(queue.pop(v) && v == 0x42, "pop oldest");
  const uint8_t one = 0x43;
  US_CHECK_EQ_U(queue.push(&one, 1), 0, "room for one again");
  US_CHECK_EQ_U(queue.dropped(), 5, "dropped count unchanged");
}

void test_port_match(void)
{
  const std::vector<std::string> names = {
    "Midi Through:Midi Through Port-0 14:0",
    "Launchpad Mini:Launchpad Mini MIDI 1 24:0",
  };
  US_CHECK_EQ_U(static_cast<unsigned>(midi_port_match(names, "1")), 1, "index 1");
  US_CHECK_EQ_U(static_cast<unsigned>(midi_port_match(names, "0")), 0, "index 0");
  US_CHECK(midi_port_match(names, "2") == -1, "index out of range");
  US_CHECK_EQ_U(static_cast<unsigned>(midi_port_match(names, "Launchpad")), 1, "name part");
  US_CHECK_EQ_U(static_cast<unsigned>(midi_port_match(names, "Port-0")), 0, "first name hit");
  US_CHECK(midi_port_match(names, "nope") == -1, "no name hit");
  US_CHECK(midi_port_match(names, "") == -1, "empty spec");
  US_CHECK(midi_port_match(names, nullptr) == -1, "nullptr spec");
}

} /* namespace */

int us_test_midi_in(void)
{
  US_TEST_BEGIN("host/midi_in");

  test_receive_polled();
  test_receive_irq();
  test_irq_enable_late();
  test_queue_full();
  test_port_match();

  US_TEST_END("host/midi_in");
}

US_TEST_MAIN(us_test_midi_in)

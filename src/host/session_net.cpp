/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session_net.cpp
 * See session_net.h.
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

#include "session_net.h"

namespace usbsid {

NetSessionSink::NetSessionSink(std::string host, uint16_t port, uint8_t sids,
                               uint32_t max_bytes, uint32_t batch_cycles)
  : host_(std::move(host)), port_(port), sids_(sids)
{
  /* Limits must be set before connect() starts the sender thread */
  if (max_bytes > 0) net_.set_max_packet_bytes(max_bytes);
  if (batch_cycles > 0) net_.set_max_batch_cycles(batch_cycles);
}

NetSessionSink::~NetSessionSink(void)
{
  net_.disconnect();
}

bool NetSessionSink::attach(Machine & machine)
{
  if (!net_.is_connected() && !net_.connect(host_.c_str(), port_)) return false;
  /* The server takes the access cycle off every delay, idle frames are sent as time */
  machine.sid().config().access_overhead = 0;
  machine.sid().config().render_idle = true;
  machine.set_sid_backend(net_);
  return true;
}

bool NetSessionSink::prepare(Machine & machine, const SidFile * tune)
{
  /* A program has no chip count, Session::begin set it from the PRG/P00 options */
  const uint8_t cfg_chips = machine.sid().config().count;
  const uint8_t chips = (sids_ > 0) ? sids_
                      : static_cast<uint8_t>((tune != nullptr) ? tune->sid_count : cfg_chips);
  net_.set_sid_count(chips);
  net_.configure_tune(machine.vic().timing().clock_hz > 1000000,
                      (tune != nullptr) ? tune->sid_model : SidModel::Unknown);
  return net_.is_connected();
}

bool NetSessionSink::frame_done(const std::atomic<bool> & stopping)
{
  /* Server backpressure is the clock */
  net_.wait_for_room(stopping);
  return net_.is_connected();
}

} /* namespace usbsid */

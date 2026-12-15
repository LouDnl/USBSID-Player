/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_netdevice.cpp
 * The Network SID Device client backend against a loopback NSD v5 server.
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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "net_compat.h"
#include "sid_netdevice.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

/* Loopback NSD v5 server posing as USBSID-Pico (or as name): answers every request OK,
   records each TRY_WRITE (5) and TRY_WRITE_EX (19) payload in packets and every request in all */
struct FakeNsd {
  struct Packet { uint8_t cmd; uint8_t sid; std::vector<uint8_t> payload; };
  const char * name = "USBSID-Pico";
  net_sock_t listen_fd = kNetInvalidSock;
  uint16_t port = 0;
  std::thread th;
  std::mutex mu;
  std::vector<Packet> packets;
  std::vector<Packet> all;
  std::atomic<int> reply_ms{0}; /* Delay TRY_WRITE / TRY_WRITE_EX replies, ms: raise client round trip */
  size_t max_payload = 65535; /* Answer ERROR (2) to larger TRY_WRITE / TRY_WRITE_EX */
  uint8_t max_sids = 255; /* TRY_SET_SID_COUNT above this answers ERROR (2) */

  bool start(void)
  {
    if (!net_startup()) return false;
    listen_fd = net_socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd == kNetInvalidSock) return false;
    if (!net_listen_loopback(listen_fd, &port)) return false;
    th = std::thread([this] { serve(); });
    return true;
  }
  static bool rd(net_sock_t fd, uint8_t * b, size_t n)
  {
    size_t got = 0;
    while (got < n) {
      const net_ssize_t r = net_recv(fd, b + got, n - got);
      if (r <= 0) return false;
      got += static_cast<size_t>(r);
    }
    return true;
  }
  void serve(void)
  {
    const net_sock_t fd = net_accept(listen_fd);
    if (fd == kNetInvalidSock) return;
    net_nosigpipe(fd);
    for (;;) {
      uint8_t h[4];
      if (!rd(fd, h, 4)) break;
      std::vector<uint8_t> pl(static_cast<size_t>((h[2] << 8) | h[3]));
      if (!pl.empty() && !rd(fd, pl.data(), pl.size())) break;
      /* Assign temporaries, GCC 16 -O3 flags assign() into an empty vector with a false -Wnonnull */
      using Bytes = std::vector<uint8_t>;
      Bytes resp;
      switch (h[0]) {
        case 7:  resp = Bytes{ 4, 5 }; break;                  /* version 5 */
        case 10: resp = Bytes{ 5, 1 }; break;                  /* one config */
        case 11: resp = Bytes{ 6, 0 };                         /* model, name */
                 for (const char * c = name; *c; c++) resp.push_back(static_cast<uint8_t>(*c));
                 resp.push_back(0);
                 break;
        case 1:  resp = Bytes{ static_cast<uint8_t>(h[1] > max_sids ? 2 : 0) }; break;
        case 5:
        case 19: resp = Bytes{ static_cast<uint8_t>(pl.size() > max_payload ? 2 : 0) }; break;
        default: resp = Bytes{ 0 }; break;
      }
      {
        std::lock_guard<std::mutex> lock(mu);
        if (h[0] == 5 || h[0] == 19) packets.push_back({ h[0], h[1], pl });
        all.push_back({ h[0], h[1], pl });
      }
      if ((h[0] == 5 || h[0] == 19) && reply_ms > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(reply_ms));
      if (net_send(fd, resp.data(), resp.size()) <= 0) break;
    }
    net_close(fd);
  }
  size_t count(void)
  {
    std::lock_guard<std::mutex> lock(mu);
    return packets.size();
  }
  void stop(void)
  {
    net_close(listen_fd);
    if (th.joinable()) th.join();
  }
};

/* Once FM is in use on a v5 server, SID writes join the FM writes in
 * one TRY_WRITE_EX stream, a packet ends on size or time only. */
int test_netdevice_ex_stream(void)
{
  FakeNsd srv;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  US_CHECK(be.protocol_version() == 5, "v5 server");
  be.set_sid_count(2);

  be.write(0x0000, 0x11, 10);       /* before FM: plain TRY_WRITE */
  be.write(0x01e0, 0x22, 100);      /* FM index port: arms the stream */
  be.write(0x01f0, 0x33, 100);      /* FM data port */
  be.write(0x0004, 0x41, 100);      /* SID, below 256 */
  be.write(0x0020, 0x42, 200);      /* SID 2, below 256 */
  be.write(0x0004, 0x43, 5000);     /* long gap, stays in the same packet */
  be.write(0x0004, 0x44, 10);
  be.send_pending();

  for (int i = 0; i < 200 && srv.count() < 3; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  be.disconnect();
  srv.stop();

  std::vector<FakeNsd::Packet> ex, plain;
  for (const FakeNsd::Packet & p : srv.packets) (p.cmd == 19 ? ex : plain).push_back(p);
  US_CHECK_EQ_U(plain.size(), 1, "one TRY_WRITE packet (pre-FM)");
  US_CHECK_EQ_U(ex.size(), 1, "one TRY_WRITE_EX packet");
  if (ex.size() == 1) {
    US_CHECK_EQ_U(ex[0].payload.size(), 6 * 5, "FM index + data + 4 SID writes in one packet");
    if (ex[0].payload.size() == 30) {
      const std::vector<uint8_t> & b = ex[0].payload;
      US_CHECK_EQ_U((b[2] << 8) | b[3], 0xdf40, "FM index port address");
      US_CHECK_EQ_U(b[4], 0x22, "FM register number");
      US_CHECK_EQ_U((b[7] << 8) | b[8], 0xdf50, "FM data port address");
      US_CHECK_EQ_U(b[9], 0x33, "FM data value");
      US_CHECK_EQ_U((b[12] << 8) | b[13], 0x0004, "SID 1 address verbatim");
      US_CHECK_EQ_U((b[17] << 8) | b[18], 0x0020, "SID 2 address verbatim");
      US_CHECK_EQ_U((b[22] << 8) | b[23], 0x0004, "long gap entry address");
      US_CHECK_EQ_U((b[20] << 8) | b[21], 5000, "long gap delay kept");
    }
  }
  return 0;
}

/* Software server, multi-SID: each chip gets a center position and a model after the count,
   sid-device mixes 2+ chips silent without a position ~ chip N keeps N in the TRY_WRITE register byte */
int test_netdevice_software_multisid(void)
{
  FakeNsd srv;
  srv.name = "reSID Device (6581)";
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  be.set_sid_count(3);
  be.reset();
  be.write(0x0018, 0x0f, 10);       /* chip 0 volume */
  be.write(0x0038, 0x0f, 10);       /* chip 1 volume */
  be.write(0x0058, 0x0f, 10);       /* chip 2 volume */
  be.send_pending();

  for (int i = 0; i < 200 && srv.count() < 1; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  be.disconnect();
  srv.stop();

  /* Last TRY_SET_SID_COUNT before the writes, and what follows it */
  size_t last_count = srv.all.size();
  for (size_t i = 0; i < srv.all.size(); i++) if (srv.all[i].cmd == 1) last_count = i;
  US_CHECK(last_count < srv.all.size(), "TRY_SET_SID_COUNT sent");
  if (last_count >= srv.all.size()) return 0;
  US_CHECK_EQ_U(srv.all[last_count].sid, 3, "count in sid number");
  unsigned pos_mask = 0, model_mask = 0;
  for (size_t i = last_count + 1; i < srv.all.size(); i++) {
    const FakeNsd::Packet & p = srv.all[i];
    if (p.cmd == 1) break;
    if (p.cmd == 12 && p.payload.size() == 1 && p.payload[0] == 0) pos_mask |= 1u << p.sid;
    if (p.cmd == 14 && p.payload.size() == 1) model_mask |= 1u << p.sid;
  }
  US_CHECK_EQ_U(pos_mask, 0x7, "SET_SID_POSITION center for chips 0-2");
  US_CHECK_EQ_U(model_mask, 0x7, "TRY_SET_SID_MODEL for chips 0-2");
  US_CHECK_EQ_U(srv.packets.size(), 1, "one TRY_WRITE packet");
  if (srv.packets.size() == 1 && srv.packets[0].payload.size() == 12) {
    const std::vector<uint8_t> & b = srv.packets[0].payload;
    US_CHECK_EQ_U(b[2], 0x18, "chip 0 register byte");
    US_CHECK_EQ_U(b[6], 0x38, "chip 1 register byte");
    US_CHECK_EQ_U(b[10], 0x58, "chip 2 register byte");
  } else {
    US_CHECK(false, "TRY_WRITE packet holds 3 quads");
  }
  return 0;
}

/* Server that refuses counts above N: the count steps down 8, 4, 1 and sid_count() ends at what was
   accepted ~ writes to refused chips are dropped */
int test_netdevice_count_fallback(void)
{
  FakeNsd srv;
  srv.name = "reSID Device (6581)";
  srv.max_sids = 4;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  be.set_sid_count(10);
  for (int i = 0; i < 200 && be.sid_count() > 4; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  US_CHECK_EQ_U(be.sid_count(), 4, "sid_count dropped to the accepted 4");
  be.write(0x0018, 0x0f, 10);       /* chip 0 */
  be.write(0x0098, 0x0f, 10);       /* chip 4: dropped */
  be.write(0x0138, 0x0f, 10);       /* chip 9: dropped */
  be.send_pending();
  for (int i = 0; i < 200 && srv.count() < 1; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  be.disconnect();
  srv.stop();

  std::vector<uint8_t> counts;
  unsigned pos_mask = 0;
  for (const FakeNsd::Packet & p : srv.all) {
    if (p.cmd == 1 && p.sid > 1) counts.push_back(p.sid); /* skip the connect() count of 1 */
    if (p.cmd == 12) pos_mask |= 1u << p.sid;
  }
  US_CHECK_EQ_U(counts.size(), 3, "count tried 10, 8, 4");
  if (counts.size() == 3) {
    US_CHECK_EQ_U(counts[0], 10, "first try the real count");
    US_CHECK_EQ_U(counts[1], 8, "then 8");
    US_CHECK_EQ_U(counts[2], 4, "then 4, accepted");
  }
  US_CHECK_EQ_U(pos_mask, 0xf, "positions only for chips 0-3");
  US_CHECK_EQ_U(srv.packets.size(), 1, "only the chip 0 write went out");
  return 0;
}

/* Write n chip 0 quads with counting data, 1 cycle delay each, send and wait for arrival */
static void nd_burst(NetworkSidBackend & be, FakeNsd & srv, unsigned n)
{
  for (unsigned i = 0; i < n; i++) be.write(static_cast<addr_t>(i % 25), static_cast<data_t>(i & 0xff), 1);
  be.send_pending();
  for (int i = 0; i < 300; i++) {
    size_t bytes = 0;
    { std::lock_guard<std::mutex> lock(srv.mu); for (const FakeNsd::Packet & p : srv.packets) bytes += p.payload.size(); }
    if (bytes >= n * 4) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

/* Check default cap of 1020 B: 400 quads split into 255 + 145, order and data kept */
int test_netdevice_packet_default(void)
{
  FakeNsd srv;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  US_CHECK_EQ_U(be.max_packet_bytes(), 1020, "default cap 1020");
  be.set_sid_count(1);
  nd_burst(be, srv, 400);
  be.disconnect();
  srv.stop();

  size_t big = 0, total = 0;
  unsigned idx = 0;
  bool ok = true;
  for (const FakeNsd::Packet & p : srv.packets) {
    if (p.payload.size() > 1020) big++;
    for (size_t o = 0; o + 3 < p.payload.size(); o += 4, idx++)
      if (p.payload[o + 3] != (idx & 0xff)) ok = false;
    total += p.payload.size();
  }
  US_CHECK_EQ_U(big, 0, "no packet above 1020 B");
  US_CHECK_EQ_U(total, 1600, "all 400 quads arrived");
  US_CHECK(ok, "data in order");
  return 0;
}

/* Check clamp to 1020..16384 B and TRY_WRITE packets of 16384 B at upper cap */
int test_netdevice_packet_large(void)
{
  FakeNsd srv;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  be.set_max_packet_bytes(100);
  US_CHECK_EQ_U(be.max_packet_bytes(), 1020, "clamped up to 1020");
  be.set_max_packet_bytes(70000);
  US_CHECK_EQ_U(be.max_packet_bytes(), 16384, "clamped down to 16384");
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  US_CHECK_EQ_U(be.max_packet_bytes(), 16384, "connect() keeps cap");
  be.set_sid_count(1);
  nd_burst(be, srv, 9000);
  be.disconnect();
  srv.stop();

  size_t largest = 0, total = 0;
  unsigned idx = 0;
  bool ok = true;
  for (const FakeNsd::Packet & p : srv.packets) {
    largest = std::max(largest, p.payload.size());
    if (p.payload.size() % 4) ok = false;
    for (size_t o = 0; o + 3 < p.payload.size(); o += 4, idx++)
      if (p.payload[o + 3] != (idx & 0xff)) ok = false;
    total += p.payload.size();
  }
  US_CHECK_EQ_U(largest, 16384, "largest packet is 16384 B");
  US_CHECK_EQ_U(total, 36000, "all 9000 quads arrived");
  US_CHECK(ok, "data in order, whole quads");
  return 0;
}

/* Check EX stream at 16384 B cap: packets hold at most 16380 B (3276 entries), order kept */
int test_netdevice_packet_large_ex(void)
{
  FakeNsd srv;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  be.set_max_packet_bytes(16384);
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  be.set_sid_count(1);
  be.write(0x01e0, 0x01, 10);       /* Arm EX stream via FM index port */
  const unsigned n = 8000;
  for (unsigned i = 0; i < n; i++) be.write(static_cast<addr_t>(0x0004), static_cast<data_t>(i & 0xff), 1);
  be.send_pending();
  for (int i = 0; i < 300; i++) {
    size_t bytes = 0;
    { std::lock_guard<std::mutex> lock(srv.mu); for (const FakeNsd::Packet & p : srv.packets) if (p.cmd == 19) bytes += p.payload.size(); }
    if (bytes >= (n + 1) * 5) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  be.disconnect();
  srv.stop();

  size_t largest = 0, total = 0;
  unsigned idx = 0;
  bool ok = true;
  for (const FakeNsd::Packet & p : srv.packets) {
    if (p.cmd != 19) continue;
    largest = std::max(largest, p.payload.size());
    if (p.payload.size() % 5) ok = false;
    for (size_t o = 0; o + 4 < p.payload.size(); o += 5, idx++)
      if (idx > 0 && p.payload[o + 4] != ((idx - 1) & 0xff)) ok = false;
    total += p.payload.size();
  }
  US_CHECK_EQ_U(largest, 16380, "largest EX packet is 16380 B");
  US_CHECK_EQ_U(total, (n + 1) * 5, "all EX entries arrived");
  US_CHECK(ok, "EX data in order, whole entries");
  return 0;
}

/* Queue 40 single quad requests against 40 ms replies, then write 8000 quads of 20 cycles
 * Grow batch time toward 4 x round trip (160000 cycles at 40 ms), up to configured ceiling
 * Count data up over warm up and burst */
static void nd_slow_server_run(NetworkSidBackend & be, FakeNsd & srv)
{
  const unsigned warm = 40, burst = 8000;
  srv.reply_ms = 40;
  for (unsigned i = 0; i < warm; i++) {
    be.write(static_cast<addr_t>(0), static_cast<data_t>(i & 0xff), 1);
    be.send_pending();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  for (unsigned i = warm; i < warm + burst; i++)
    be.write(static_cast<addr_t>(0), static_cast<data_t>(i & 0xff), 20);
  be.send_pending();
  for (int i = 0; i < 1000; i++) {
    size_t bytes = 0;
    { std::lock_guard<std::mutex> lock(srv.mu); for (const FakeNsd::Packet & p : srv.packets) bytes += p.payload.size(); }
    if (bytes >= (warm + burst) * 4) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

/* Collect largest and total payload bytes, return false on partial quad or wrong order */
static bool nd_scan(FakeNsd & srv, size_t & largest, size_t & total)
{
  bool ok = true;
  unsigned idx = 0;
  largest = total = 0;
  for (const FakeNsd::Packet & p : srv.packets) {
    largest = std::max(largest, p.payload.size());
    if (p.payload.size() % 4) ok = false;
    for (size_t o = 0; o + 3 < p.payload.size(); o += 4, idx++)
      if (p.payload[o + 3] != (idx & 0xff)) ok = false;
    total += p.payload.size();
  }
  return ok;
}

/* Check default ceiling of 45000 cycles: 20 cycle quads end batch at 2250 (9000 B) despite slow replies */
int test_netdevice_batch_default(void)
{
  FakeNsd srv;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  be.set_max_packet_bytes(16384);
  US_CHECK_EQ_U(be.max_batch_cycles(), 45000, "default batch ceiling 45000");
  be.set_max_batch_cycles(10);
  US_CHECK_EQ_U(be.max_batch_cycles(), 4096, "clamped up to 4096");
  be.set_max_batch_cycles(0);
  US_CHECK_EQ_U(be.max_batch_cycles(), 45000, "0 selects default 45000");
  be.set_max_batch_cycles(900000);
  US_CHECK_EQ_U(be.max_batch_cycles(), 200000, "clamped down to 200000");
  be.set_max_batch_cycles(45000);
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  be.set_sid_count(1);
  nd_slow_server_run(be, srv);
  be.disconnect();
  srv.stop();
  size_t largest, total;
  const bool ok = nd_scan(srv, largest, total);
  US_CHECK(largest <= 2250 * 4, "batch capped at 45000 cycles (9000 B)");
  US_CHECK_EQ_U(total, 8040 * 4, "all quads arrived");
  US_CHECK(ok, "data in order, whole quads");
  return 0;
}

/* Check ceiling of 200000 cycles with 16384 B cap: largest request above 9000 B, within cap, order kept */
int test_netdevice_batch_large(void)
{
  FakeNsd srv;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  be.set_max_packet_bytes(16384);
  be.set_max_batch_cycles(200000);
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  US_CHECK_EQ_U(be.max_batch_cycles(), 200000, "connect() keeps ceiling");
  be.set_sid_count(1);
  nd_slow_server_run(be, srv);
  be.disconnect();
  srv.stop();
  size_t largest, total;
  const bool ok = nd_scan(srv, largest, total);
  US_CHECK(largest > 9000, "request above default ceiling size of 9000 B");
  US_CHECK(largest <= 16384, "request within 16384 B");
  US_CHECK_EQ_U(total, 8040 * 4, "all quads arrived");
  US_CHECK(ok, "data in order, whole quads");
  return 0;
}

/* Check RTT update: 1/8 EMA by default, peak taken at once only with fast_attack */
int test_netdevice_rtt_attack(void)
{
  /* Match plain 1/8 average without fast_attack */
  uint32_t r = 1000;
  r = NetworkSidBackend::next_rtt_us(r, 60000, false);
  US_CHECK_EQ_U(r, 1000 + 60000 / 8 - 1000 / 8, "default: slow sample moves 1/8");
  r = NetworkSidBackend::next_rtt_us(r, 200, false);
  US_CHECK_EQ_U(r, 8375 + 200 / 8 - 8375 / 8, "default: fast sample decays 1/8");
  /* Take peak at once with fast_attack, then decay by 1/8 */
  r = NetworkSidBackend::next_rtt_us(1000, 60000, true);
  US_CHECK_EQ_U(r, 60000, "attack: slow sample taken at once");
  r = NetworkSidBackend::next_rtt_us(r, 200, true);
  US_CHECK_EQ_U(r, 60000 + 200 / 8 - 60000 / 8, "attack: fast sample decays 1/8");
  US_CHECK_EQ_U(NetworkSidBackend::next_rtt_us(5000, 5000, true), 5000 + 5000 / 8 - 5000 / 8, "attack: equal sample is plain EMA");

  /* Measure one 60 ms reply: raised ceiling lifts rtt_us() to sample, default moves it by 1/8 */
  for (int raised = 0; raised < 2; raised++) {
    FakeNsd srv;
    US_CHECK(srv.start(), "fake server starts");
    NetworkSidBackend be;
    if (raised) be.set_max_batch_cycles(200000);
    US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
    be.set_sid_count(1);
    srv.reply_ms = 60;
    be.write(0x0000, 0x01, 1);
    be.send_pending();
    /* Poll until slow sample lands: 1/8 of 60 ms is 7.5 ms */
    for (int i = 0; i < 500 && be.rtt_us() < 7000; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const uint32_t after = be.rtt_us();
    be.disconnect();
    srv.stop();
    if (raised) {
      US_CHECK(after >= 60000, "raised ceiling: rtt jumps to 60 ms sample");
    } else {
      /* Stay below half of shortest sample, tolerates replies up to 4x late */
      US_CHECK(after >= 7000, "default ceiling: slow sample counted");
      US_CHECK(after < 60000 / 2, "default ceiling: rtt moves by fraction of sample");
    }
  }
  return 0;
}

/* Check ERROR on oversized TRY_WRITE: request dropped and reported, link stays up */
int test_netdevice_write_refused(void)
{
  for (int large = 0; large < 2; large++) {
    FakeNsd srv;
    srv.max_payload = 1024;
    US_CHECK(srv.start(), "fake server starts");
    NetworkSidBackend be;
    if (large) be.set_max_packet_bytes(2048);
    US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
    be.set_sid_count(1);
    nd_burst(be, srv, 1200);
    if (large) {
      for (int i = 0; i < 300 && !be.write_refused(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    US_CHECK(be.write_refused() == (large != 0), "refusal reported only above server limit");
    US_CHECK(be.is_connected(), "link stays up");
    be.disconnect();
    srv.stop();
  }
  return 0;
}

/* Check idle wait of $ffff cycles with batch above 65535 cycles: TRY_DELAY goes out at once */
int test_netdevice_idle_raised(void)
{
  FakeNsd srv;
  US_CHECK(srv.start(), "fake server starts");
  NetworkSidBackend be;
  be.set_max_batch_cycles(200000);
  US_CHECK(be.connect("127.0.0.1", srv.port), "connects");
  be.set_sid_count(1);
  srv.reply_ms = 60;
  be.write(0x0000, 0x01, 1);
  be.send_pending();
  for (int i = 0; i < 500 && be.rtt_us() < 60000; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  US_CHECK(be.rtt_us() >= 60000, "round trip lifts batch above 65535 cycles");
  be.wait(0xffff);
  size_t delays = 0;
  for (int i = 0; i < 300 && delays == 0; i++) {
    {
      std::lock_guard<std::mutex> lock(srv.mu);
      for (const FakeNsd::Packet & p : srv.all)
        if (p.cmd == 4 && p.payload == std::vector<uint8_t>{ 0xff, 0xff }) delays++;
    }
    if (delays == 0) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  be.disconnect();
  srv.stop();
  US_CHECK_EQ_U(delays, 1, "one TRY_DELAY of $ffff cycles");
  return 0;
}

} /* namespace */

int us_test_netdevice(void)
{
  US_TEST_BEGIN("netdevice");

  test_netdevice_ex_stream();
  test_netdevice_software_multisid();
  test_netdevice_count_fallback();
  test_netdevice_packet_default();
  test_netdevice_packet_large();
  test_netdevice_packet_large_ex();
  test_netdevice_batch_default();
  test_netdevice_batch_large();
  test_netdevice_rtt_attack();
  test_netdevice_write_refused();
  test_netdevice_idle_raised();

  US_TEST_END("netdevice");
}

US_TEST_MAIN(us_test_netdevice)

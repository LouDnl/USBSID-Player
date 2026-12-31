/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * sid_usbsid.cpp
 *
 * Call sequence:
 * initialise with buffering and cycled writes, reset the chips, then feed
 * cycled writes and flush at the end of every frame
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

#if defined(RING_OVERRIDE) && RING_OVERRIDE
#include <cstdlib>
#endif
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
#include <chrono>
#include <thread>
#endif

#include "sid_usbsid.h"
#include "util/logging.h"

namespace usbsid {

namespace {

#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
/* Longest ring drain wait of paused read */
constexpr int kDrainTimeoutMs = 2000;
/* Driver default of minimum ring head to tail distance */
constexpr int kRingDiffBytes = 64;

#endif
/**
 * @brief SIDs a socket holds, parsed from a raw GetSocketConfig() reply
 *
 * Same decoding as USBSID_Class::USBSID_GetSocketNumSIDS()
 *
 * @param cfg     SOCKET_BUFFER_SIZE byte socket config reply
 * @param socket  1 or 2
 * Return 0, 1 or 2
 */
int socket_num_sids(const uint8_t * cfg, int socket)
{
  const uint8_t b = cfg[(socket == 1) ? 2 : 5];
  if (((b & 0xf0) >> 4) != 1) return 0;
  return ((b & 0x0f) == 1) ? 2 : 1;
}

} /* namespace */

UsbSidBackend::UsbSidBackend(void)
{
  for (int16_t & slot : chip_to_logical_) slot = -1;
  UsbSidBackend::set_backend_type(SidBackendType::USB);
}

UsbSidBackend::~UsbSidBackend(void)
{
  close();
}

bool UsbSidBackend::open(const std::vector<std::string> & board_order)
{
  return open_impl(board_order, false);
}

bool UsbSidBackend::open_sync(const std::vector<std::string> & board_order)
{
  return open_impl(board_order, true);
}

bool UsbSidBackend::open_impl(const std::vector<std::string> & board_order, bool sync)
{
  if (open_) return true;

  /* One empty serial opens a single board by the driver default target (index 0) without probing all boards */
  const std::vector<std::string> targets =
    board_order.empty() ? std::vector<std::string>{ std::string() } : board_order;
  /* Normal: threaded with cycles, ring buffer and cycle exact write path
   * Sync: unthreaded, cycled, blocking writes in order, working reads */
#ifdef USBSID_HARDSID
  /* A HardSID has no blocking writes and no SID reads */
  if (sync) {
    for (const std::string & t : targets) if (is_hardsid(t)) return false;
  }
#endif
  if (!manager_.OpenAll(targets, !sync, true)) return false;
  open_ = true;
  sync_ = sync;
  single_ = (manager_.BoardCount() == 1);
#ifdef USBSID_HARDSID
  owed_.assign(static_cast<size_t>(manager_.BoardCount()), 0);
  /* Address the chosen sockets of a HardSID by logical map */
  if (is_hardsid(manager_.Boards().front().serial)) single_ = false;
#endif
  int ring_bytes = 65536; /* Default to max size 64KB required for a tune like MUSICIANS/A/Andy/Justinblue_tune_6.sid */
  if (!sync_) {
    manager_.SetBufferSizeAll(ring_bytes);
    manager_.ResetRingBufferAll();
    manager_.RestartRingBufferAll();
  }

#if defined(RING_OVERRIDE) && RING_OVERRIDE
  /* Gated build flag test to allow USBSID-Pico driver ring buffer overrides for testing */
  if (!sync_)
  {
    ring_bytes = 65536;
    if (const char * env = std::getenv("USPLAYER_RING_BYTES")) {
      const int v = std::atoi(env);
      if (v > 0) ring_bytes = v;
    }
    for (int i = 0; i < manager_.BoardCount(); i++) {
      USBSID_NS::USBSID_Class * b = manager_.Board(i);
      if (!b) continue;
      b->USBSID_DisableThread();
      b->USBSID_SetBufferSize(ring_bytes);
      b->USBSID_EnableThread();
    }
  }
#endif

#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
  ring_bytes_ = ring_bytes;
  /* Record empty ring free bytes per board for drain check of paused reads */
  ring_empty_free_.assign(static_cast<size_t>(manager_.BoardCount()), 0);
  if (!sync_) {
    std::vector<bool> seen(ring_empty_free_.size(), false);
    const auto & lmap = manager_.LogicalMap();
    for (size_t i = 0; i < lmap.size(); i++) {
      const size_t b = static_cast<size_t>(lmap[i].board_index);
      if (b >= seen.size() || seen[b]) continue;
      seen[b] = true;
      ring_empty_free_[b] = manager_.RingFreeBytes(static_cast<int>(i));
    }
  }

#endif
  const auto & board = manager_.Boards().front();
  if (board.socketconfig_valid) {
    sids_one_ = socket_num_sids(board.socketconfig, 1);
    sids_two_ = socket_num_sids(board.socketconfig, 2);
    /* Byte 10: bit 1 flipped, bit 2 mixed */
    pairs_share_socket_ = sids_one_ == 2 && sids_two_ == 2 &&
                          (board.socketconfig[10] & 0x06) == 0x06;
  }
  pcb_version_ = board.pcbversion;
  if (single_) {
    num_sids_ = board.numsids;
    fmopl_sid_ = board.fmoplsid;
    fmopl_board_ = (fmopl_sid_ >= 1) ? 1 : -1;
  } else {
    num_sids_ = manager_.TotalSIDs();
    find_first_fmopl();
  }

  manager_.ResetAllRegistersAll();
  manager_.StartAll();
  return true;
}

void UsbSidBackend::close(void)
{
  if (!open_) return;
  if (!sync_) manager_.FlushAll();
  manager_.ResetAllRegistersAll();
  manager_.StartAll();
  manager_.CloseAll();
  mirror_.stop();
  pairs_share_socket_ = false;
  open_ = false;
  sync_ = false;
  single_ = true;
  num_sids_ = sids_one_ = sids_two_ = 0;
  fmopl_sid_ = fmopl_board_ = pcb_version_ = -1;
}

/**
 * @brief Several boards, point fmopl_sid_ at the FM/OPL of the first board that has one
 *
 * Logical slots run board by board in open order (--boards order)
 * A board whose FM/OPL SID number has no slot in the map is skipped
 */
void UsbSidBackend::find_first_fmopl(void)
{
  fmopl_sid_ = fmopl_board_ = -1;
  const auto & map = manager_.LogicalMap();
  for (size_t i = 0; i < map.size(); i++) {
    if (!slot_is_fmopl(static_cast<int>(i))) continue;
    fmopl_sid_ = static_cast<int>(i) + 1;
    fmopl_board_ = map[i].board_index + 1;
    return;
  }
}

void UsbSidBackend::set_clock_rate(uint32_t hz)
{
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
  if (hz != 0) clock_hz_ = hz;
#endif
  if (!open_) return;
  /* Hold the SIDs in reset while the clock changes, a board skips the device write when its rate is unchanged */
  manager_.SetClockRateAll(static_cast<long>(hz), true);
}

/**
 * @brief Map a tune register to a logical SID and board register, see the header
 *
 * kFmOplParkBase (mos6581_8580.cpp) is chip index kMaxSids, one past the last
 * real chip, its block starts at kChipLimit. Without --select-sids it is dropped
 * With it fmopl_sid is -1 on the SID side, every FM/OPL write is parked and
 * the park goes to the slot named by the fm entry (fm_slot_, checked by set_sid_select())
 *
 * One board: slots map onto its four sockets (register < 0x80) whatever the socket config says
 * Several boards: slots follow manager_.LogicalMap(), only the SIDs each board has configured
 */
bool UsbSidBackend::remap(addr_t reg, int & logical_sid, uint8_t & board_reg) const
{
  constexpr addr_t kChipLimit = static_cast<addr_t>(kMaxSids) * 0x20;
  int target;
  if (reg >= kChipLimit) {
    if (!select_active_ || fm_slot_ < 0 || reg >= kChipLimit + 0x20) return false;
    target = fm_slot_;
  } else {
    const int chip = static_cast<int>(reg >> 5);
    target = select_active_ ? chip_to_logical_[chip] : chip;
  }
  if (target < 0) return false;

  const auto & map = manager_.LogicalMap();
  if (single_) {
    if (target >= 4 || map.empty()) return false;
    logical_sid = 0;
    board_reg = static_cast<uint8_t>((target * 0x20) + (reg & 0x1f));
    return true;
  }

  if (static_cast<size_t>(target) >= map.size()) return false;
  logical_sid = target;
  board_reg = static_cast<uint8_t>((map[static_cast<size_t>(target)].local_slot * 0x20)
                                   + (reg & 0x1f));
  return true;
}

bool UsbSidBackend::slot_is_fmopl(int slot) const
{
  if (!open_ || slot < 0) return false;
  const auto & boards = manager_.Boards();
  if (single_) return !boards.empty() && boards.front().fmoplsid == slot + 1;

  const auto & map = manager_.LogicalMap();
  if (static_cast<size_t>(slot) >= map.size()) return false;
  const auto & entry = map[static_cast<size_t>(slot)];
  if (entry.board_index < 0 || static_cast<size_t>(entry.board_index) >= boards.size()) {
    return false;
  }
  return boards[static_cast<size_t>(entry.board_index)].fmoplsid == entry.local_slot + 1;
}

bool UsbSidBackend::set_sid_select(const uint8_t * tune_sids, uint8_t count)
{
  for (int16_t & slot : chip_to_logical_) slot = -1;
  fm_slot_ = -1;
  select_active_ = (count > 0);
  bool fm_ok = true;
  const int total = num_slots();
  const uint8_t slots = (count > total) ? static_cast<uint8_t>(total) : count;
  for (uint8_t slot = 0; slot < slots; slot++) {
    const uint8_t tune_sid = tune_sids[slot];
    if (tune_sid == kSelectFmOpl) {
      if (slot_is_fmopl(slot)) fm_slot_ = slot;
      else fm_ok = false;
      continue;
    }
    if (tune_sid < 1 || tune_sid > kMaxSids) continue;
    chip_to_logical_[tune_sid - 1] = static_cast<int16_t>(slot);
  }
  return fm_ok;
}

void UsbSidBackend::write(addr_t reg, data_t value, uint16_t cycles)
{
  if (!open_) return;
  mirror_.write(reg, value, cycles,
                [this](addr_t r, data_t v, uint16_t c) { send(r, v, c); });
}

#ifdef USBSID_HARDSID
std::string UsbSidBackend::hardsid_name(const std::string & serial)
{
  if (serial.compare(8, 5, "uplay") == 0) {
    return "HardSID UPlay, socket " + ((serial.size() > 14) ? serial.substr(14) : std::string("1"));
  }
  const std::string sockets = (serial.size() > 11) ? serial.substr(11) : std::string("1,2,3,4");
  return ((sockets.size() == 1) ? "HardSID 4U, socket " : "HardSID 4U, sockets ") + sockets;
}

void UsbSidBackend::owe_hardsid(int except_board, uint16_t cycles)
{
  const auto & map = manager_.LogicalMap();
  for (size_t i = 0; i < map.size(); i++) {
    const int board = map[i].board_index;
    if (map[i].local_slot != 0 || board == except_board || manager_.Board(board) != nullptr) continue;
    uint32_t & owed = owed_[static_cast<size_t>(board)];
    owed += cycles + 1u;
    /* Register $1f does not exist, only its delay is kept */
    if (owed > 0x8000) {
      manager_.WriteRingCycled(static_cast<int>(i), 0x1f, 0, static_cast<uint16_t>(owed - 1));
      owed = 0;
    }
  }
}

#endif
void UsbSidBackend::send(addr_t reg, data_t value, uint16_t cycles)
{
  int logical_sid;
  uint8_t board_reg;
#ifdef USBSID_HARDSID
  if (!remap(reg, logical_sid, board_reg)) {
    owe_hardsid(-1, cycles);
    return;
  }
#else
  if (!remap(reg, logical_sid, board_reg)) return;
#endif
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
  if (!sync_) {
    if (cycles_since_baseline_ == 0) baseline_time_ = std::chrono::steady_clock::now();
    cycles_since_baseline_ += cycles;
  }
  ++writes_since_read_;
#endif
  /* Mos6581_8580::io_write() logs the tune line, this logs the board line */
  if (!single_) {
    US_LOG_IF(sid_rw, "  -> board %d sid %d $%02x:%02x\n",
              manager_.LogicalMap()[static_cast<size_t>(logical_sid)].board_index + 1,
              (board_reg >> 5) + 1, board_reg, value);
  }
  if (sync_) {
    /* Write in order, blocking, no ring: board waits delta before write */
    const int board = manager_.LogicalMap()[static_cast<size_t>(logical_sid)].board_index;
    USBSID_NS::USBSID_Class * dev = manager_.Board(board);
    if (dev) dev->USBSID_WriteCycled(board_reg, value, cycles);
    return;
  }
#ifdef USBSID_HARDSID
  const int target = manager_.LogicalMap()[static_cast<size_t>(logical_sid)].board_index;
  owe_hardsid(target, cycles);
  uint32_t & owed = owed_[static_cast<size_t>(target)];
  const uint32_t total = owed + cycles;
  cycles = static_cast<uint16_t>((total > 0xffff) ? 0xffff : total);
  owed = total - cycles;
#endif
  /* Straight through, access_overhead is already subtracted upstream (cycles_since_last_event()) */
  manager_.WriteRingCycled(logical_sid, board_reg, value, cycles);
}

data_t UsbSidBackend::read(addr_t reg, uint16_t cycles)
{
  if (!open_) return 0;
  int logical_sid;
  uint8_t board_reg;
  if (!remap(reg, logical_sid, board_reg)) return 0;
  if (sync_) {
    /* Read in order after cycled writes: block, wait delta first */
    const int board = manager_.LogicalMap()[static_cast<size_t>(logical_sid)].board_index;
    USBSID_NS::USBSID_Class * dev = manager_.Board(board);
    if (!dev) return 0;
    unsigned char buf[3] = { 0, board_reg, 0 };
    return dev->USBSID_Read(buf, cycles);
  }
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
  if (pause_reads_) return read_paused(logical_sid, board_reg);
#endif
  return manager_.Read(logical_sid, board_reg);
}

#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
/**
 * @brief Read one register from board with running ring thread
 *
 * Drain ring, wait for board to replay written cycles, settle, stop driver
 * thread, read with no delay, restore ring and diff sizes, restart thread
 * Break cycle delta chain across read: later writes carry own delta
 *
 * @param logical_sid  SID selecting board
 * @param board_reg    register on that board
 * @return value read, 0 without device, 0xff with read_failed() set when ring
 *         does not drain within kDrainTimeoutMs
 */
data_t UsbSidBackend::read_paused(int logical_sid, uint8_t board_reg)
{
  const int board = manager_.LogicalMap()[static_cast<size_t>(logical_sid)].board_index;
  USBSID_NS::USBSID_Class * dev = manager_.Board(board);
  if (!dev) return 0;
  const int empty = ring_empty_free_[static_cast<size_t>(board)];

  const int free_before = manager_.RingFreeBytes(logical_sid);
  dev->USBSID_Flush();
  const auto t0 = std::chrono::steady_clock::now();
  while (manager_.RingFreeBytes(logical_sid) < empty) {
    if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(kDrainTimeoutMs)) {
      read_failed_ = true;
      if (trace_) printf("READ reg=$%02x -> $ff (ring did not drain in %d ms, free %d of %d)\n",
                         board_reg, kDrainTimeoutMs, manager_.RingFreeBytes(logical_sid), empty);
      return 0xff;
    }
    dev->USBSID_Flush();  /* one packet per flush */
    std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  const long drain_ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() - t0).count());
  const int free_after = manager_.RingFreeBytes(logical_sid);
  /* Wait out cycles written since last read: board still replays sent packets
   * cycle timed after drain, read must not overtake replay */
  long catchup_ms = 0;
  if (cycles_since_baseline_ != 0) {
    const auto target = baseline_time_ + std::chrono::nanoseconds(
      static_cast<long long>(cycles_since_baseline_ * 1000000000ull / clock_hz_));
    const auto before = std::chrono::steady_clock::now();
    if (target > before) std::this_thread::sleep_until(target);
    catchup_ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - before).count());
  }
  cycles_since_baseline_ = 0;
  std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms_));

  dev->USBSID_DisableThread();
  unsigned char buf[3] = { 0, board_reg, 0 };
  data_t value = dev->USBSID_Read(buf, 0);
  const data_t first = value;
  data_t second = value;
  /* Read verdict register three times: expose bogus answer as difference */
  const bool twice = (board_reg & 0x1f) == 0x1c;
  if (twice) {
    for (int n = 0; n < 2; n++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms_ / 2));
      buf[0] = 0; buf[1] = board_reg; buf[2] = 0;
      value = dev->USBSID_Read(buf, 0);
      if (n == 0) second = value;
    }
  }
  /* Set ring and diff sizes again: thread stop resets both to driver defaults */
  dev->USBSID_SetBufferSize(ring_bytes_);
  dev->USBSID_SetDiffSize(kRingDiffBytes);
  dev->USBSID_EnableThread();

  if (trace_) {
    if (twice) printf("READ reg=$%02x -> $%02x then $%02x then $%02x", board_reg, first, second, value);
    else       printf("READ reg=$%02x -> $%02x", board_reg, value);
    printf(" (%ld ms drain, %ld ms catch-up, settle %d ms, ring free %d/%d of %d, %u writes since last read)\n",
           drain_ms, catchup_ms, settle_ms_, free_before, free_after, empty, writes_since_read_);
  }
  if (twice && (first != second || second != value)) {
    printf("  warning  : reads of $%02x differ ($%02x then $%02x then $%02x), answer is unreliable\n",
           board_reg, first, second, value);
  }
  writes_since_read_ = 0;
  return value;
}

#endif
/**
 * @brief Count a gap too long to carry with a write
 *
 * Not waited on purpose. USBSID_WaitForCycle() spins on the clock and the
 * pacer already holds playback to real time frame by frame, the wait would
 * be served twice and a silent stretch takes twice as long
 * Coma Light 13 (a couple of seconds of unpacking) fell over a second behind,
 * then the pacer sprinted and buried the driver ring buffer, heard as a crackle when the digi starts
 *
 * Dropping the gap costs nothing, the device paces from the deltas it gets
 * and waits for the following write
 */
void UsbSidBackend::wait(uint16_t cycles)
{
  waited_ += cycles;
}

int UsbSidBackend::pace_shift_us(void)
{
#ifdef USBSID_HARDSID
  if (!open_) return 0;
  /* 1 percent of the buffer error per frame, at most 0.5 percent of a PAL frame */
  const double us = manager_.HardSIDLead() * 10.0;
  return static_cast<int>((us > 100.0) ? 100.0 : ((us < -100.0) ? -100.0 : us));
#else
  return 0;
#endif
}

void UsbSidBackend::flush(void)
{
  if (!open_ || sync_) return;
  manager_.FlushAll();
}

void UsbSidBackend::reset(void)
{
  mirror_.reset();
  if (!open_) return;
  /* Sync mode has no ring to empty. Reset the registers unless the caller wants program writes only */
  if (sync_) {
    if (!sync_reset_) return;
    manager_.ResetAllRegistersAll();
    manager_.StartAll();
    manager_.UnMuteAll();
    return;
  }
  /* Throw the queue away before resetting
   * The two calls below go through USBSID_SingleWrite() which bypasses the
   * driver ring and overtakes the queued writes
   * Otherwise the board is reset and then plays the backlog, up to
   * ring_size / 4 writes (2048 at default size) with their cycle delays
   * A stop or subtune change keeps making noise for tens of seconds
   * The writes belong to an abandoned tune */
  manager_.ResetRingBufferAll();
  manager_.ResetAllRegistersAll();
  manager_.StartAll();
  manager_.UnMuteAll();
}

void UsbSidBackend::mute(bool muted)
{
  if (!open_) return;
  if (muted) manager_.MuteAll();
  else       manager_.UnMuteAll();
}

} /* namespace usbsid */

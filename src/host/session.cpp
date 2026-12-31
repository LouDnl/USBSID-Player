/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session.cpp
 * See header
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

#include "session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#include "prgfile.h"
#include "vic_timing.h"
#if US_SESSION_DISK
#include "d64.h"
#include "vdrive.h"
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#include "drive1541.h"
#endif
#endif

namespace usbsid {

namespace {

/* Idle engine (paused, ended) sleep between command checks */
constexpr auto kIdleWait = std::chrono::milliseconds(20);
/* Engine sleep step while callers wait for lock */
constexpr auto kYieldStep = std::chrono::microseconds(100);
#if US_DEBUGGER
/* Longest wait of a snapshot for engine, output may block it */
constexpr auto kDebugReadWait = std::chrono::milliseconds(100);
/* Cycles a snapshot moves on in the frame, prime to visit all of them */
constexpr uint32_t kDebugSpotStep = 7919;
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
/* Frames before the end of a seek that line capture needs for a finished picture */
constexpr uint64_t kSeekPictureFrames = 3;
#endif

/** @brief Writes from a seek go nowhere */
NullSidBackend & seek_backend(void)
{
  static NullSidBackend backend;
  return backend;
}

/** @brief True for a PSID or RSID header */
bool is_sid_file(const data_t * bytes, size_t len)
{
  return len >= 4 && (bytes[0] == 'P' || bytes[0] == 'R') &&
         bytes[1] == 'S' && bytes[2] == 'I' && bytes[3] == 'D';
}

#if US_SESSION_DISK
/** @brief Read a D64, empty with error for other images */
std::shared_ptr<D64Image> parse_disk(const data_t * bytes, size_t len, std::string & error)
{
  if (bytes == nullptr || len == 0) {
    error = "no file";
    return nullptr;
  }
  const bool g64 = len >= 8 && memcmp(bytes, "GCR-1541", 8) == 0;
  const bool d71 = len == 349696 || len == 351062;
  const bool d81 = len == 819200 || len == 822400;
  if (g64 || d71 || d81) {
    error = std::string(g64 ? "G64" : d71 ? "D71" : "D81") + " images are not supported, D64 only";
    return nullptr;
  }
  std::shared_ptr<D64Image> image = std::make_shared<D64Image>();
  if (!image->parse(bytes, len, error)) return nullptr;
  return image;
}

/** @brief True for a directory entry that can be started */
bool is_program(const VFile & f) { return f.type == 2 && f.size > 2; }

void describe_disk(const D64Image & image, SessionDisk & out)
{
  out.name = image.name();
  out.id = image.id();
  out.free_blocks = image.free_blocks();
  out.files.clear();
  for (const VFile & f : image.files()) {
    out.files.push_back({ f.name, f.type, f.blocks, is_program(f) });
  }
}

/** @brief Entry of a disk without a chosen program */
constexpr size_t kNoProgram = static_cast<size_t>(-1);

/** @brief 10 REM, ends at BASIC with a drive attached */
constexpr data_t kIdleProgram[] = { 0x01, 0x08, 0x07, 0x08, 0x0a, 0x00, 0x8f, 0x00, 0x00, 0x00 };

/** @brief Longest start load at full speed, 5 minutes of PAL frames: 64 KB takes under 3 */
constexpr uint64_t kFastLoadFrames = 15000;

/**
 * @brief True once BASIC reports READY. below the LOADING of a LOAD
 *
 * Keys typed during a serial transfer get lost, following line waits for this
 */
bool load_done(Ram & ram)
{
  /* Screen codes of LOADING and READY. */
  static const data_t kLoading[] = { 12, 15, 1, 4, 9, 14, 7 };
  static const data_t kReady[] = { 18, 5, 1, 4, 25, 46 };
  const auto row_starts = [&ram](unsigned row, const data_t * text, size_t len) {
    for (size_t i = 0; i < len; i++) {
      if (ram.dma_read(static_cast<addr_t>(0x0400 + row * 40 + i)) != text[i]) return false;
    }
    return true;
  };
  bool loading = false;
  for (unsigned row = 0; row < 25; row++) {
    if (loading && row_starts(row, kReady, sizeof(kReady))) return true;
    if (row_starts(row, kLoading, sizeof(kLoading))) loading = true;
  }
  return false;
}

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
/** @brief Cycles a 1541 runs alone, its DOS starts up in about a second */
constexpr uint64_t kDriveWarmUp = 2000000;

/**
 * @brief Keys that name a file in a LOAD line
 *
 * Characters without a key, and those a drive reads as syntax, become a ? wildcard
 */
void type_name(const std::string & name, std::deque<KeyPos> & out)
{
  for (const char c : name) {
    const uint8_t u = static_cast<uint8_t>(c);
    const bool shifted = (u >= 0xc1 && u <= 0xda);
    const bool plain = u >= 0x20 && u <= 0x5f && strchr("\",:=*?", c) == nullptr;
    KeyPos key;
    if (shifted && key_for_char(static_cast<char>(u - 0x80), key)) key.shift = true;
    else if (!plain || !key_for_char(c, key)) key_for_char('?', key);
    out.push_back(key);
  }
}

void type_line(const std::string & text, std::deque<KeyPos> & out)
{
  for (const char c : text) {
    KeyPos key;
    if (key_for_char(c, key)) out.push_back(key);
  }
}
#endif
#endif

} /* namespace */

Session::Session(void)
  : machine_(new Machine()), player_(*machine_), rom_store_(new RomStore())
{
}

Session::~Session(void)
{
  stop();
  if (sink_) sink_->detach(*machine_);
}

void Session::set_sink(std::unique_ptr<SessionSink> sink)
{
  stop();
  std::lock_guard<std::mutex> lk(lock_);
  if (sink_) {
    sink_->detach(*machine_);
    /* Machine must not keep backend of a sink about to be destroyed */
    machine_->set_sid_backend(seek_backend());
  }
  sink_ = std::move(sink);
  update_status();
}

void Session::set_options(const SessionOptions & options)
{
  run_or_queue([this, options](void) { options_ = options; }, true);
}

void Session::set_roms(const data_t * basic, const data_t * kernal, const data_t * chargen)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  rom_store_->set(basic, kernal, chargen);
  custom_roms_ = true;
}

void Session::default_roms(void)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  custom_roms_ = false;
}

void Session::set_song_lengths(const char * text, size_t len)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  lengths_db_.assign(text, text + ((text != nullptr) ? len : 0));
}

bool Session::load(const data_t * bytes, size_t len, uint16_t song)
{
  stop();
  std::lock_guard<std::mutex> lk(lock_);
  loaded_ = false;
  ended_ = failed_ = false;
  error_[0] = 0;
  lengths_ = SongLengths{};
  release_disk();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  blank_picture();
#endif
  if (bytes == nullptr || len == 0) {
    fail("no file");
    update_status();
    return false;
  }

  bytes_.assign(bytes, bytes + len);
  is_sid_ = is_sid_file(bytes_.data(), bytes_.size());
  start_song_ = song;

  if (!load_file(song)) {
    fail(is_sid_ ? "not a valid SID file" : "not a valid program");
    update_status();
    return false;
  }

  if (is_sid_ && !lengths_db_.empty()) {
    char key[33];
    songlengths_key(bytes_.data(), bytes_.size(), key);
    lengths_ = songlengths_lookup(lengths_db_.data(), lengths_db_.size(), key);
  }
  loaded_ = true;
  frame_ = song_frame0_ = 0;
  anchor_shown(0);
  update_status();
  return true;
}

#if US_SESSION_DISK
bool Session::read_disk(const data_t * bytes, size_t len, SessionDisk & out, std::string & error)
{
  const std::shared_ptr<D64Image> image = parse_disk(bytes, len, error);
  if (!image) return false;
  describe_disk(*image, out);
  return true;
}

bool Session::load_disk(const data_t * bytes, size_t len, const char * name)
{
  std::string error;
  std::shared_ptr<D64Image> image = parse_disk(bytes, len, error);
  size_t entry = 0;
  if (image) {
    const VFile * f = (name != nullptr) ? image->find_program(name) : image->first_program();
    entry = (f != nullptr) ? static_cast<size_t>(f - image->files().data()) : image->files().size();
  }
  return load_disk_program(std::move(image), entry, name == nullptr, error);
}

bool Session::load_disk_entry(const data_t * bytes, size_t len, size_t entry)
{
  std::string error;
  std::shared_ptr<D64Image> image = parse_disk(bytes, len, error);
  return load_disk_program(std::move(image), entry, false, error);
}

bool Session::load_disk_idle(const data_t * bytes, size_t len)
{
  std::string error;
  std::shared_ptr<D64Image> image = parse_disk(bytes, len, error);
  return load_disk_program(std::move(image), kNoProgram, false, error);
}

/** @brief Take one program of an image as loaded file, or none, empty image fails with error */
bool Session::load_disk_program(std::shared_ptr<D64Image> image, size_t entry, bool first,
                                const std::string & error)
{
  stop();
  std::lock_guard<std::mutex> lk(lock_);
  loaded_ = false;
  ended_ = failed_ = false;
  error_[0] = 0;
  lengths_ = SongLengths{};
  release_disk();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  blank_picture();
#endif
  if (!image) {
    fail(error.c_str());
    update_status();
    return false;
  }
  const bool idle = (entry == kNoProgram);
  if (!idle && (entry >= image->files().size() || !is_program(image->files()[entry]))) {
    fail(first ? "the disk holds no program" : "no such program on the disk");
    update_status();
    return false;
  }
  if (idle) {
    bytes_.assign(kIdleProgram, kIdleProgram + sizeof(kIdleProgram));
  } else {
    const VFile & f = image->files()[entry];
    bytes_.assign(f.data, f.data + f.size);
  }
  is_sid_ = false;
  start_song_ = 0;
  if (!load_file(0)) {
    fail("not a valid program");
    update_status();
    return false;
  }
  boot_disk_ = disk_ = std::move(image);
  disk_entry_ = entry;
  disk_first_ = first;
  disk_idle_ = idle;
  ++disk_serial_;
  loaded_ = true;
  frame_ = song_frame0_ = 0;
  anchor_shown(0);
  update_status();
  return true;
}

bool Session::insert_disk(const data_t * bytes, size_t len)
{
  std::string error;
  std::shared_ptr<D64Image> image = parse_disk(bytes, len, error);
  if (!image) return false;
  {
    const std::unique_lock<std::mutex> lk = lock_as_caller();
    if (!boot_disk_ || !running_) return false;
  }
  run_or_queue([this, image](void) {
    if (!player_.playing()) return;
    /* Drive lets go of old image before it goes */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    if (drive1541_) drive1541_->swap(image.get());
#endif
    if (vdrive_) {
      vdrive_->set_disk(image->files().data(), image->files().size(), image->name(), image->id(),
                        static_cast<int>(image->free_blocks()));
    }
    disk_ = image;
    ++disk_serial_;
  });
  return true;
}

bool Session::disk(SessionDisk & out) const
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  if (!disk_) return false;
  describe_disk(*disk_, out);
  return true;
}

void Session::set_drive(SessionDrive drive, const data_t * rom, size_t len)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  drive_choice_ = drive;
  drive_rom_.clear();
  if (rom != nullptr && len == kSessionDriveRomSize) drive_rom_.assign(rom, rom + len);
}
#endif

bool Session::play(void)
{
  stop();
  {
    std::lock_guard<std::mutex> lk(lock_);
    if (!begin()) {
      update_status();
      return false;
    }
    stopping_ = false;
    running_ = true;
    update_status();
  }
  thread_ = std::thread(&Session::engine, this);
  return true;
}

void Session::stop(void)
{
  if (running_) {
    stopping_ = true;
    wake_.notify_all();
    join();
  }
  std::lock_guard<std::mutex> lk(lock_);
  /* Under lock: a concurrent call queues behind the waiting commands */
  running_ = false;
  for (const Command & command : commands_) {
    if (command.keep) command.run();
  }
  commands_.clear();
  drop_input();
  if (sink_ && player_.playing()) {
    sink_->silence(*machine_);
    sink_->stopped();
  }
  player_.stop();
  detach_drive();
  paused_ = false;
#if US_DEBUGGER
  debug_quiet_ = false;
  machine_->debugger().restart();
#endif
  seek_to_ = 0;
  update_status();
}

void Session::pause(bool paused)
{
  run_or_queue([this, paused](void) {
    if (!player_.playing() || paused == paused_ || ended_ || failed_) return;
    shown_frames(); /* Freeze the shown time */
    paused_ = paused;
    /* Held engine pauses a program, Player::pause() types RUN/STOP and breaks it */
    if (!player_.is_prg()) player_.pause(paused);
#if US_DEBUGGER
    if (debug_quiet_) return; /* Output is held already */
#endif
    sink_->paused(paused);
    if (paused) {
      sink_->silence(*machine_);
    } else {
      /* A seek in progress restores at its end */
      if (seek_to_ == 0) sink_->restore(*machine_);
      input_.drop_taps(); /* Short presses of the pause */
      pacer_.rebase(frame_);
      anchor_shown(shown_last_);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
      tap_break_ = true;
#endif
    }
  });
}

void Session::next_subtune(void)
{
  run_or_queue([this](void) {
    if (!player_.playing() || player_.songs() <= 1) return;
    player_.next_subtune();
    after_song_start();
  });
}

void Session::previous_subtune(void)
{
  run_or_queue([this](void) {
    if (!player_.playing() || player_.songs() <= 1) return;
    player_.previous_subtune();
    after_song_start();
  });
}

void Session::select_song(uint16_t song)
{
  run_or_queue([this, song](void) {
    if (!player_.playing() || (player_.is_prg() && !player_.is_basic_tune())) return;
    if (player_.restart_song(song)) after_song_start();
  });
}

void Session::seek(uint32_t ms)
{
  run_or_queue([this, ms](void) {
    if (!player_.playing() || ended_ || failed_ || pacer_.frame_rate() <= 0.0) return;
    if (!sink_->can_seek()) return;
    const uint64_t target = song_frame0_ +
      static_cast<uint64_t>(static_cast<double>(ms) * pacer_.frame_rate() / 1000.0);
    if (target <= frame_) return;
    start_seek(target);
  });
}

void Session::set_fast_forward(bool on)
{
  run_or_queue([this, on](void) {
    const bool active = seek_to_ != 0 && fast_forward_;
    if (on == active) return;
    if (!on) {
      seek_to_ = frame_ + 1;
      return;
    }
    if (!player_.playing() || ended_ || failed_ || !sink_->can_seek()) return;
#if US_SESSION_DISK
    if (seek_to_ != 0 && fast_load_) return;
#endif
    const uint32_t length = song_length_ms();
    const uint64_t end = (length == 0) ? UINT64_MAX
      : song_frame0_ + static_cast<uint64_t>(static_cast<double>(length) * pacer_.frame_rate() / 1000.0);
    if (end <= frame_) return;
    start_seek(end);
    fast_forward_ = true;
  });
}

/** @brief Run silent and without pacing up to a frame (lock held) */
void Session::start_seek(uint64_t target)
{
  if (seek_to_ == 0) {
    sink_->silence(*machine_);
    SidBackend * quiet = sink_->seek_backend();
    machine_->set_sid_backend(quiet != nullptr ? *quiet : seek_backend());
  }
  seek_to_ = target;
  fast_forward_ = false;
#if US_SESSION_DISK
  fast_load_ = false;
#endif
}

void Session::set_mute(uint8_t chip, uint8_t voice, bool muted)
{
  if (chip < 1 || chip > kMaxSids || voice > 3) return;
  run_or_queue([this, chip, voice, muted](void) {
    const uint8_t c = static_cast<uint8_t>(chip - 1);
    if (voice == 0) {
      if (muted) chip_mute_ = static_cast<uint16_t>(chip_mute_ | (1u << c));
      else chip_mute_ = static_cast<uint16_t>(chip_mute_ & ~(1u << c));
      machine_->sid().set_chip_mute(chip, muted);
    } else {
      const uint8_t bit = static_cast<uint8_t>(1u << (voice - 1));
      if (muted) voice_mute_[c] = static_cast<uint8_t>(voice_mute_[c] | bit);
      else voice_mute_[c] = static_cast<uint8_t>(voice_mute_[c] & ~bit);
      machine_->sid().set_voice_mute(chip, voice, muted);
    }
    if (sink_) sink_->mute(chip, voice, muted);
  }, true);
}

void Session::set_vic_chip(VideoModel model)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  vic_chip_ = model;
}

void Session::set_key(KeyPos key, bool pressed)
{
  run_or_queue([this, key, pressed](void) {
    if (player_.playing()) input_.set_key(key, pressed);
  });
}

void Session::press_restore(void)
{
  run_or_queue([this](void) {
    if (player_.playing()) input_.press_restore();
  });
}

void Session::set_joystick(uint8_t port, uint8_t bits)
{
  run_or_queue([this, port, bits](void) {
    if (player_.playing()) input_.set_joystick(port, bits);
  });
}

void Session::release_input(void)
{
  run_or_queue([this](void) {
#if US_SESSION_DISK
    /* Start of a disk program stays in the keyboard queue */
    if (starting_) {
      input_.release_all();
      typing_.clear();
      return;
    }
#endif
    drop_input();
  });
}

void Session::type_text(const std::string & text)
{
  run_or_queue([this, text](void) {
    if (player_.playing()) typing_ += text;
  });
}

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
void Session::set_picture(bool on)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  picture_on_ = on;
  if (!on) blank_picture();
}

bool Session::picture(uint8_t * frame, uint64_t & count) const
{
  const std::lock_guard<std::mutex> lk(picture_lock_);
  if (picture_.empty() || count == picture_count_) return false;
  memcpy(frame, picture_.data(), picture_.size());
  count = picture_count_;
  return true;
}

void Session::set_tap(std::shared_ptr<SessionTap> tap)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  tap_ = std::move(tap);
  wake_.notify_all();
}
#endif

void Session::set_engine_thread_setup(std::function<void(void)> setup)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  thread_setup_ = std::move(setup);
}

SessionStatus Session::status(void) const
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  SessionStatus s = status_;
  /* Engine can block in frame_done(), keep the shown time moving */
  if (s.playing && !s.paused && sink_ && sink_->lags_audio() && s.frame_rate > 0.0) {
    s.elapsed_ms = static_cast<uint32_t>(1000.0 * static_cast<double>(shown_frames()) /
                                         s.frame_rate);
  }
  return s;
}

#if US_DEBUGGER
/* ---- memory viewer and debugger ----------------------------------------- */

void Session::debug_read(DebugSnapshot * snapshot, DebugRead * blocks, size_t count) const
{
  std::unique_lock<std::mutex> lk = lock_as_caller();
  if (snapshot != nullptr && debug_moving()) {
    const std::shared_ptr<DebugRequest> request = std::make_shared<DebugRequest>();
    request->snapshot = snapshot;
    request->blocks = blocks;
    request->count = count;
    std::future<void> served = request->served.get_future();
    debug_requests_.push_back(request);
    lk.unlock();
    if (served.wait_for(kDebugReadWait) == std::future_status::ready) return;
    lk = lock_as_caller();
    const auto it = std::find(debug_requests_.begin(), debug_requests_.end(), request);
    if (it == debug_requests_.end()) return;
    debug_requests_.erase(it);
  }
  debug_fill(snapshot, blocks, count);
}

/** @brief True while engine runs frame after frame (lock held) */
bool Session::debug_moving(void) const
{
  return running_ && !stopping_ && player_.playing() && !paused_ && !ended_ && !failed_ &&
         !machine_->debugger().stopped();
}

/** @brief Answer waiting snapshots from current state (lock held) */
void Session::serve_debug_reads(void)
{
  for (const std::shared_ptr<DebugRequest> & r : debug_requests_) {
    debug_fill(r->snapshot, r->blocks, r->count);
    r->served.set_value();
  }
  debug_requests_.clear();
}

/** @brief Cycles into the frame for following snapshot, another one each time (lock held) */
cycle_t Session::debug_spot(void)
{
  debug_spot_ = (debug_spot_ + kDebugSpotStep) % vic_cycles_per_frame(machine_->video_model());
  return debug_spot_;
}

/** @brief Copy state and blocks (lock held) */
void Session::debug_fill(DebugSnapshot * snapshot, DebugRead * blocks, size_t count) const
{
#if US_SESSION_DISK && defined(US_C64_DISPLAY) && US_C64_DISPLAY
  Drive1541 * const drive = drive1541_.get();
#endif
  if (snapshot != nullptr) {
    *snapshot = DebugSnapshot();
    snapshot->stopped = machine_->debugger().stopped();
    snapshot->stop = machine_->debugger().stop();
    debug_inspect(*machine_, *snapshot);
#if US_SESSION_DISK && defined(US_C64_DISPLAY) && US_C64_DISPLAY
    if (drive != nullptr) {
      snapshot->drive = true;
      snapshot->drive_cpu = drive->cpu().inspect();
      snapshot->drive_half_track = static_cast<uint8_t>(drive->half_track());
      snapshot->drive_motor = drive->motor();
      snapshot->drive_led = drive->led();
    }
#endif
  }
  for (size_t i = 0; i < count; i++) {
    DebugRead & b = blocks[i];
    b.got = 0;
    if (b.to == nullptr) continue;
    if (b.memory != DebugMemory::Drive) {
      b.got = debug_copy(*machine_, b.memory, b.address, b.to, b.len);
      continue;
    }
#if US_SESSION_DISK && defined(US_C64_DISPLAY) && US_C64_DISPLAY
    if (drive == nullptr) continue;
    for (; b.got < b.len && b.address + b.got < 0x10000; b.got++) {
      b.to[b.got] = drive->peek(static_cast<addr_t>(b.address + b.got));
    }
#endif
  }
}

size_t Session::debug_read(DebugMemory memory, uint32_t address, data_t * to, size_t len) const
{
  DebugRead block;
  block.memory = memory;
  block.address = address;
  block.to = to;
  block.len = len;
  debug_read(nullptr, &block, 1);
  return block.got;
}

bool Session::debug_write(DebugMemory memory, uint32_t address, const data_t * bytes, size_t len)
{
  uint32_t first = 0, end = 0x10000;
  switch (memory) {
    case DebugMemory::Cpu:
    case DebugMemory::Ram:   break;
    case DebugMemory::Io:    first = 0xd000; end = 0xe000; break;
    case DebugMemory::Reu:   end = 0x1000000; break;
    case DebugMemory::Drive: end = 0x8000; break;
    default: return false;
  }
  if (bytes == nullptr || address < first || address >= end) return false;
  std::vector<data_t> copy(bytes, bytes + std::min<size_t>(len, end - address));
  run_or_queue([this, memory, address, copy = std::move(copy)](void) { debug_store(memory, address, copy); });
  return true;
}

/** @brief Write between two instructions (lock held) */
void Session::debug_store(DebugMemory memory, uint32_t address, const std::vector<data_t> & bytes)
{
  if (debug_ready()) machine_->finish_instruction();
  else if (memory == DebugMemory::Cpu || memory == DebugMemory::Io) return;
  for (size_t i = 0; i < bytes.size(); i++) {
    const uint32_t at = address + static_cast<uint32_t>(i);
    const addr_t addr = static_cast<addr_t>(at);
    switch (memory) {
      case DebugMemory::Cpu: machine_->debug_write(addr, bytes[i]); break;
      case DebugMemory::Io:  machine_->debug_write_io(addr, bytes[i]); break;
      case DebugMemory::Ram: machine_->ram().dma_write(addr, bytes[i]); break;
      case DebugMemory::Reu:
        if (machine_->reu() != nullptr && at < machine_->reu()->size_kb() << 10) machine_->reu()->ram()[at] = bytes[i];
        break;
      case DebugMemory::Drive:
#if US_SESSION_DISK && defined(US_C64_DISPLAY) && US_C64_DISPLAY
        if (drive1541_) drive1541_->write(addr, bytes[i]);
#endif
        break;
      default: break;
    }
  }
}

void Session::debug_set_register(DebugRegister reg, uint16_t value)
{
  run_or_queue([this, reg, value](void) {
    if (!debug_ready()) return;
    machine_->finish_instruction();
    Mos6510 & cpu = machine_->cpu();
    const data_t byte = static_cast<data_t>(value);
    switch (reg) {
      case DebugRegister::Pc: cpu.jump(value); break;
      case DebugRegister::A:  cpu.a(byte); break;
      case DebugRegister::X:  cpu.x(byte); break;
      case DebugRegister::Y:  cpu.y(byte); break;
      case DebugRegister::Sp: cpu.sp(byte); break;
      case DebugRegister::P:  cpu.p(byte); break;
    }
  });
}

void Session::debug_break(void)
{
  run_or_queue([this](void) {
    if (!debug_ready() || machine_->debugger().stopped()) return;
    leave_pause();
    machine_->debugger().break_now();
  });
}

void Session::debug_run(DebugRun how, uint16_t where)
{
  run_or_queue([this, how, where](void) {
    if (!debug_ready()) return;
    Debugger & debugger = machine_->debugger();
    leave_pause();
    if (how != DebugRun::Continue && !debugger.stopped() && !machine_->finish_instruction()) return;
    debugger.go(how, where);
    debug_frames_ = 0;
    if (how == DebugRun::Continue) resume_output();
  });
}

uint32_t Session::debug_add(const DebugBreakpoint & point)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  return machine_->debugger().add(point);
}

bool Session::debug_change(uint32_t id, const DebugBreakpoint & point)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  return machine_->debugger().change(id, point);
}

bool Session::debug_enable(uint32_t id, bool on)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  return machine_->debugger().enable(id, on);
}

bool Session::debug_remove(uint32_t id)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  return machine_->debugger().remove(id);
}

void Session::debug_clear(void)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  machine_->debugger().clear();
}

std::vector<DebugBreakpointState> Session::debug_breakpoints(void) const
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  return machine_->debugger().breakpoints();
}

/** @brief Debugger stopped the machine: silence output, show what is drawn (lock held) */
void Session::enter_stop(void)
{
  debug_stops_ = machine_->debugger().stop().count;
  if (!debug_quiet_) {
    shown_frames(); /* Freeze the shown time */
    debug_quiet_ = true;
    sink_->paused(true);
  }
  machine_->sid().backend().flush();
  sink_->silence(*machine_);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (!picture_on_) return;
  const std::lock_guard<std::mutex> lk(picture_lock_);
  if (machine_->vic().frame_so_far(picture_)) ++picture_count_;
#endif
}

/** @brief Hand a paused session over to the debugger, output stays silent (lock held) */
void Session::leave_pause(void)
{
  if (!paused_) return;
  paused_ = false;
  if (!player_.is_prg()) player_.pause(false);
  debug_quiet_ = true;
  debug_frames_ = 0;
}

/** @brief Sound, pacing and shown time go on after a stop (lock held) */
void Session::resume_output(void)
{
  if (!debug_quiet_) return;
  sink_->paused(false);
  /* A seek in progress restores at its end */
  if (seek_to_ == 0) sink_->restore(*machine_);
  input_.drop_taps();
  pacer_.rebase(frame_);
  anchor_shown(shown_last_);
  debug_quiet_ = false;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  tap_break_ = true;
#endif
}
#endif

/* ---- engine ------------------------------------------------------------- */

void Session::engine(void)
{
  if (thread_setup_) thread_setup_();

  std::unique_lock<std::mutex> lk(lock_);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  std::shared_ptr<SessionTap> tap;  /* the one sink_ knows */
  tap_break_ = true;
#endif
  while (!stopping_) {
    while (!commands_.empty()) {
      std::function<void(void)> command = std::move(commands_.front().run);
      commands_.pop_front();
      command();
    }
    if (stopping_) break;

#if US_DEBUGGER
    if (machine_->debugger().stopped() && machine_->debugger().stop().count != debug_stops_) enter_stop();
    const bool halted = machine_->debugger().stopped();
#else
    constexpr bool halted = false;
#endif
    if (paused_ || ended_ || failed_ || halted || !player_.playing()) {
      update_status();
#if US_DEBUGGER
      serve_debug_reads();
#endif
      wake_.wait_for(lk, kIdleWait);
      continue;
    }

#if US_DEBUGGER
    if (!player_.frame_open())
#endif
    apply_input();
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    if (tap != tap_) {
      tap = tap_;
      sink_->set_audio_tap(tap.get());
      tap_break_ = true;
    }
    update_capture();
#endif
    sink_->frame_begin();
#if US_DEBUGGER
    if (!debug_requests_.empty()) {
      if (!player_.debug_frame_part(debug_spot())) continue;
      serve_debug_reads();
    }
    if (!player_.debug_frame()) continue;
    const bool quiet = debug_quiet_;
#else
    player_.run_frame();
    constexpr bool quiet = false;
#endif
    ++frame_;
#if US_SESSION_DISK
    if (vdrive_) vdrive_->refresh();
#endif

    const bool seeking = (seek_to_ != 0);
#if US_SESSION_DISK
    const bool fast_load = seeking && fast_load_;
    if (fast_load && fast_load_over()) seek_to_ = frame_;
#else
    constexpr bool fast_load = false;
    (void)fast_load; /* Read by the picture only */
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /* A seek shows its last frame only, a start load and fast forward all of them */
    if (picture_on_ && (!seeking || fast_load || fast_forward_ || frame_ >= seek_to_)) publish_picture();
    if (tap && !seeking && !quiet) {
      const VideoModel model = machine_->video_model();
      tap->frame({ machine_->vic().line_frame(), machine_->vic().timing().clock_hz,
                   vic_cycles_per_frame(model), model, tap_break_ });
      tap_break_ = false;
    }
#endif
    if (seeking) {
      if (frame_ >= seek_to_) finish_seek();
#if US_DEBUGGER
    } else if (quiet) {
      sink_->silence(*machine_);
      if (++debug_frames_ >= 2) resume_output();
#endif
    } else {
      const uint32_t length = song_length_ms();
      const double rate = pacer_.frame_rate();
      const bool advance = has_following_song();
      /* Last song on a lagging sink ends on the shown time, queued tail plays out */
      const bool shown_end = !advance && sink_->lags_audio();
      const uint64_t played = shown_end ? shown_frames() : frame_ - song_frame0_;
      if (length > 0 && rate > 0.0 &&
          1000.0 * static_cast<double>(played) / rate >=
          static_cast<double>(length)) {
        if (advance) {
          player_.next_subtune();
          after_song_start();
        } else {
          ended_ = true;
          sink_->silence(*machine_);
          sink_->stopped();
        }
      }
    }
    update_status();

    lk.unlock();
    bool ok = true;
    if (!seeking && !quiet) {
      ok = sink_->frame_done(stopping_);
      if (ok && sink_->wall_clock() && !stopping_) {
        pacer_.shift(sink_->pace_shift_us());
        pacer_.wait_for_frame(frame_);
      }
    }
    /* Hand lock to waiting callers: mutex is unfair, frame_done() may not block */
    while (waiters_.load() > 0 && !stopping_) std::this_thread::sleep_for(kYieldStep);
    lk.lock();
    if (!ok) fail("the output stopped working");
  }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (tap) sink_->set_audio_tap(nullptr);
#endif
#if US_DEBUGGER
  serve_debug_reads();
#endif
  update_status();
}

void Session::join(void)
{
  if (thread_.joinable()) thread_.join();
}

/** @brief Take lock_ from outside engine, engine yields until it is held */
std::unique_lock<std::mutex> Session::lock_as_caller(void) const
{
  ++waiters_;
  std::unique_lock<std::mutex> lk(lock_);
  --waiters_;
  return lk;
}

void Session::run_or_queue(std::function<void(void)> command, bool keep)
{
  const std::unique_lock<std::mutex> lk = lock_as_caller();
  if (running_) {
    commands_.push_back({ std::move(command), keep });
    wake_.notify_all();
  } else {
    command();
    update_status();
  }
}

/** @brief Set up machine, output and tune for play(), false with error_ set on refusal (lock held) */
bool Session::begin(void)
{
  ended_ = failed_ = false;
  error_[0] = 0;
  paused_ = false;
#if US_DEBUGGER
  debug_quiet_ = false;
#endif
  seek_to_ = 0;
  frame_ = song_frame0_ = 0;
  anchor_shown(0);

  if (!loaded_) { fail("nothing loaded"); return false; }
  if (!sink_) { fail("no output chosen"); return false; }
  detach_drive();
#if US_SESSION_DISK
  if (boot_disk_ && !prepare_disk()) return false;
#endif

  machine_->mmu().roms = custom_roms_ ? rom_store_->roms() : Roms{};
#if US_REU
  if (!machine_->set_reu(options_.reu_kb, options_.reu_image)) {
    fail("cannot fit the RAM expansion");
    return false;
  }
#else
  if (options_.reu_kb != 0) { fail("no RAM expansion in this build"); return false; }
#endif
#if US_TURBO
  if (!machine_->set_turbo(options_.turbo)) { fail("no such turbo speed"); return false; }
#else
  if (options_.turbo.mode != TurboMode::Off) { fail("no CPU turbo in this build"); return false; }
#endif
#if US_UCI
  if (!machine_->set_uci(options_.uci)) { fail("cannot open the folder for UCI"); return false; }
#endif
  if (!sink_->attach(*machine_)) { fail("the output is not available"); return false; }

  if (!load_file(start_song_)) { fail("cannot load the file"); return false; }

  if (!is_sid_) {
    /* A program carries no setup: it never inherits count, bases or clock from the last tune */
    SidConfig & cfg = machine_->sid().config();
    const uint8_t n = session_prg_sid_count(options_.prg_sids);
    cfg.count = n;
    for (uint8_t i = 0; i < kMaxSids; i++) {
      cfg.base[i] = (i >= n) ? 0
                  : session_sid_base_valid(options_.prg_base[i]) ? options_.prg_base[i]
                  : session_default_sid_base(i);
    }
    if (vic_chip_ == VideoModel::Count) {
      machine_->set_video_model(options_.prg_video == 2 ? VideoModel::Ntsc6567R8
                                                        : VideoModel::Pal6569);
    }
  }

  sink_->set_file(bytes_.data(), bytes_.size(), is_sid_);
  if (!sink_->prepare(*machine_, is_sid_ ? &player_.tune() : nullptr)) {
    fail("the output cannot play this file");
    return false;
  }

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  update_capture(); /* A program runs its first frames in init_prg() */
#endif
#if US_SESSION_DISK
  /* Simple drive goes in before RUN, a program can load while init_prg() still runs. A 1541
   * boots beside an idle program and is attached afterwards */
  const bool hooked = boot_disk_ && drive_choice_ == SessionDrive::Simple;
  player_.set_booted_hook(hooked ? +[](void * self) { static_cast<Session *>(self)->attach_drive(); }
                                 : nullptr, this);
#endif
  const bool started = player_.is_prg() ? player_.init_prg() : player_.init_tune(0);
  if (!started) {
    fail(player_.needs_roms() ? "needs the C64 BASIC and KERNAL ROMs" : "cannot start");
    return false;
  }
#if US_SESSION_DISK
  if (boot_disk_ && !hooked) attach_drive();
#endif

  pacer_.start(vic_cycles_per_frame(machine_->video_model()),
               machine_->vic().timing().clock_hz);
  after_song_start();
#if US_SESSION_DISK
  begin_fast_load();
#endif
  return true;
}

/** @brief Parse file bytes on the chosen VIC chip (lock held) */
bool Session::load_file(uint16_t song)
{
  const bool chosen = (vic_chip_ != VideoModel::Count);
  player_.keep_video_model(chosen);
  if (chosen) machine_->set_video_model(vic_chip_);
  return is_sid_ ? player_.load_sid(bytes_.data(), bytes_.size(), song)
                 : player_.load_prg(bytes_.data(), bytes_.size());
}

/** @brief Hand held input and waiting text to the machine before a frame (lock held) */
void Session::apply_input(void)
{
  input_.apply(*machine_);
#if US_SESSION_DISK
  while (!start_keys_.empty() && player_.tap_key(start_keys_.front())) start_keys_.pop_front();
  if (!start_keys_.empty()) return; /* typed text follows */
  /* A program that starts itself never gets there, its second line stays untyped */
  if (!loaded_keys_.empty() && !player_.typing() && load_done(machine_->ram())) {
    start_keys_.swap(loaded_keys_);
    return;
  }
  if (starting_ && !player_.typing()) starting_ = false;
#endif
  size_t done = 0;
  while (done < typing_.size()) {
    KeyPos key;
    if (key_for_char(typing_[done], key) && !player_.tap_key(key)) break; /* queue full */
    ++done;
  }
  if (done != 0) typing_.erase(0, done);
}

/** @brief Let all input up, text in the keyboard queue included (lock held) */
void Session::drop_input(void)
{
  input_.release_all();
  typing_.clear();
#if US_SESSION_DISK
  start_keys_.clear();
  loaded_keys_.clear();
  starting_ = false;
#endif
  machine_->keyboard().reset();
}

/** @brief Take drive off machine, disk in it is loaded one again (lock held) */
void Session::detach_drive(void)
{
#if US_SESSION_DISK
  if (vdrive_) {
    machine_->mmu().attach_io1(nullptr);
    vdrive_.reset();
  }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (drive1541_) {
    machine_->bus().attach_extra(nullptr);
    drive1541_.reset();
  }
#endif
  if (disk_ != boot_disk_) {
    disk_ = boot_disk_;
    ++disk_serial_;
  }
#endif
}

/** @brief Forget loaded disk (lock held) */
void Session::release_disk(void)
{
  detach_drive();
#if US_SESSION_DISK
  if (disk_) ++disk_serial_;
  boot_disk_.reset();
  disk_.reset();
#endif
}

#if US_SESSION_DISK
/** @brief Check drive and output, set file bytes of the chosen drive (lock held) */
bool Session::prepare_disk(void)
{
  if (!sink_->takes_disk()) {
    fail("D64 disks are not served to this output");
    return false;
  }
  if (drive_choice_ == SessionDrive::Simple) {
    if (disk_idle_) {
      bytes_.assign(kIdleProgram, kIdleProgram + sizeof(kIdleProgram));
    } else {
      const VFile & f = boot_disk_->files()[disk_entry_];
      bytes_.assign(f.data, f.data + f.size);
    }
    return true;
  }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (drive_rom_.empty()) {
    fail("the 1541 needs its 16 KB DOS ROM");
    return false;
  }
  /* Drive loads program: boot to BASIC with an empty one, then type LOAD */
  bytes_.assign(kIdleProgram, kIdleProgram + sizeof(kIdleProgram));
  return true;
#else
  fail("the 1541 is not part of this build");
  return false;
#endif
}

/** @brief Put chosen drive with loaded disk on a booted machine (lock held) */
void Session::attach_drive(void)
{
  start_keys_.clear();
  loaded_keys_.clear();
  starting_ = !disk_idle_;
  const D64Image & image = *disk_;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  if (drive_choice_ == SessionDrive::Drive1541) {
    /* Own 6502 and DOS, wired to CIA2 by the bus clock */
    drive1541_.reset(new Drive1541(machine_->cia2(), machine_->vic().timing().clock_hz));
    drive1541_->load_rom(drive_rom_.data(), drive_rom_.size());
    drive1541_->insert(&image);
    drive1541_->warm_up(kDriveWarmUp);
    machine_->bus().attach_extra(drive1541_.get());

    if (disk_idle_) return;
    const VFile & f = image.files()[disk_entry_];
    type_line("load\"", start_keys_);
    if (disk_first_) type_line("*", start_keys_);
    else type_name(f.name, start_keys_);
    type_line("\",8,1\n", start_keys_);
    PrgFile program;
    if (prgfile_parse(f.data, f.size, program) && !program.is_basic()) {
      const unsigned entry = program.has_sys_stub ? program.sys_addr : program.load_addr;
      type_line("sys" + std::to_string(entry) + "\n", loaded_keys_);
    } else {
      type_line("run\n", loaded_keys_);
    }
    return;
  }
#endif
  vdrive_.reset(new VirtualDrive(machine_->ram(), machine_->mmu().io1(), image.files().data(),
                                 image.files().size(), image.name(), image.id()));
  vdrive_->set_disk(image.files().data(), image.files().size(), image.name(), image.id(),
                    static_cast<int>(image.free_blocks()));
  machine_->mmu().attach_io1(vdrive_.get());
  /* KERNAL has booted: vectors are set. Programs read device they came from in $ba */
  vdrive_->install();
  machine_->ram().dma_write(0x00ba, 8);
}

/** @brief Run typed LOAD of a 1541 at full speed, a 1541 loads about 400 bytes a second (lock held) */
void Session::begin_fast_load(void)
{
  if (!options_.disk_fast_load || loaded_keys_.empty() || !sink_->can_seek()) return;
  start_seek(frame_ + kFastLoadFrames);
  fast_load_ = true;
}

/** @brief True once program is in memory, runs by itself or its start was dropped (lock held) */
bool Session::fast_load_over(void)
{
  if (loaded_keys_.empty()) return true;
  /* Self starting program: runs from RAM or takes over the KERNAL interrupt */
  const addr_t pc = machine_->cpu().pc();
  if ((pc >= 0x0100 && pc < 0xa000) || (pc >= 0xc000 && pc < 0xe000)) return true;
  return machine_->ram().dma_read(0x0314) != 0x31 || machine_->ram().dma_read(0x0315) != 0xea;
}
#endif

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
/**
 * @brief Switch line capture as picture and seek need it (lock held)
 *
 * A tune seeks without it until shortly before the end. A program keeps it, sprite
 * collisions depend on it
 */
void Session::update_capture(void)
{
  const bool skipping = seek_to_ > frame_ + kSeekPictureFrames && !fast_forward_ && !player_.is_prg();
  const bool want = (picture_on_ || tap_) && !skipping;
  if (machine_->vic().line_capture() != want) vic_line_capture(*machine_, want);
}

/** @brief Hand over the captured frame, none while capture has not finished one (lock held) */
void Session::publish_picture(void)
{
  const uint8_t * lines = machine_->vic().line_frame();
  if (lines == nullptr) return;
  const std::lock_guard<std::mutex> lk(picture_lock_);
  picture_.assign(lines, lines + static_cast<size_t>(kVicFrameW) * kVicFrameH);
  ++picture_count_;
}

/** @brief Replace a picture handed over earlier by a black one (lock held) */
void Session::blank_picture(void)
{
  const std::lock_guard<std::mutex> lk(picture_lock_);
  if (picture_.empty()) return;
  std::fill(picture_.begin(), picture_.end(), static_cast<uint8_t>(0));
  ++picture_count_;
}
#endif

/** @brief Song (re)started, clock from zero, mutes back on (lock held) */
void Session::after_song_start(void)
{
  song_frame0_ = frame_;
  ended_ = false;
  anchor_shown(0);
  if (seek_to_ != 0) {
    seek_to_ = 0;
    machine_->set_sid_backend(sink_->backend());
  }
#if US_DEBUGGER
  const bool held = paused_ || debug_quiet_;
  debug_quiet_ = false;
#else
  const bool held = paused_;
#endif
  if (held) {
    paused_ = false;
    sink_->paused(false);
    sink_->restore(*machine_);
  }
  apply_mutes();
  const bool plain_prg = player_.is_prg() && !player_.is_basic_tune();
  sink_->song_started(plain_prg ? 0 : player_.song(), song_length_ms(), has_following_song());
  pacer_.rebase(frame_);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  tap_break_ = true;
#endif
}

/** @brief True when session plays a further song after this one (lock held) */
bool Session::has_following_song(void) const
{
  return options_.auto_advance && !player_.is_prg() && player_.song() < player_.songs();
}

/** @brief Restore the kept mutes after an init */
void Session::apply_mutes(void)
{
  for (uint8_t c = 0; c < kMaxSids; c++) {
    const uint8_t chip = static_cast<uint8_t>(c + 1);
    if (chip_mute_ & (1u << c)) {
      machine_->sid().set_chip_mute(chip, true);
      sink_->mute(chip, 0, true);
    }
    for (uint8_t v = 0; v < 3; v++) {
      if (voice_mute_[c] & (1u << v)) {
        machine_->sid().set_voice_mute(chip, static_cast<uint8_t>(v + 1), true);
        sink_->mute(chip, static_cast<uint8_t>(v + 1), true);
      }
    }
  }
}

/** @brief Seek reached its frame, writes go out again (lock held) */
void Session::finish_seek(void)
{
  seek_to_ = 0;
#if US_SESSION_DISK
  /* Clock starts with the program */
  if (fast_load_) song_frame0_ = frame_;
  fast_load_ = false;
#endif
  machine_->set_sid_backend(sink_->backend());
#if US_DEBUGGER
  if (!debug_quiet_)
#endif
  sink_->restore(*machine_);
  pacer_.rebase(frame_);
  anchor_shown(frame_ - song_frame0_);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  tap_break_ = true;
#endif
}

/** @brief Length of the current song in ms, 0 for no limit (lock held) */
uint32_t Session::song_length_ms(void) const
{
  if (!options_.use_song_lengths || player_.is_prg()) return 0;
  const uint16_t song = player_.song();
  uint32_t ms = lengths_.valid ? lengths_.for_song(song) : 0;
  if (ms == 0 && player_.tune().has_embedded_song_lengths) {
    ms = player_.tune().embedded_song_length_ms(song);
  }
  return (ms > 0) ? ms : options_.default_song_ms;
}

void Session::fail(const char * message)
{
  failed_ = true;
  snprintf(error_, sizeof(error_), "%s", message);
}

/**
 * @brief Song frames to show as elapsed time (lock held)
 *
 * Lagging outputs (server queue) show the wall clock since the last anchor,
 * clamped to the emulated frames and never going back, paused it stands still
 * and during a seek and after the end it follows the emulation.
 * Other outputs show the emulated frames
 */
uint64_t Session::shown_frames(void) const
{
  const uint64_t emu = frame_ - song_frame0_;
  const double rate = pacer_.frame_rate();
  if (!sink_ || !sink_->lags_audio() || rate <= 0.0) return emu;
  if (ended_ || seek_to_ != 0) { shown_last_ = emu; return emu; }
  if (paused_) return shown_last_;
#if US_DEBUGGER
  if (debug_quiet_) return shown_last_;
#endif
  const double secs = std::chrono::duration<double>(
    std::chrono::steady_clock::now() - shown_t0_).count();
  uint64_t v = shown_base_ + static_cast<uint64_t>(secs * rate);
  if (v > emu) v = emu;
  if (v < shown_last_) v = shown_last_;
  shown_last_ = v;
  return v;
}

/** @brief Restart the shown clock from a song frame count (lock held) */
void Session::anchor_shown(uint64_t shown)
{
  shown_base_ = shown;
  shown_last_ = shown;
  shown_t0_ = std::chrono::steady_clock::now();
}

/** @brief Copy the state into status_ (lock held) */
void Session::update_status(void)
{
  SessionStatus & s = status_;
  s.loaded = loaded_;
  s.playing = running_ && player_.playing() && !ended_ && !failed_;
  s.paused = paused_;
  s.seeking = (seek_to_ != 0);
  s.fast_forward = s.seeking && fast_forward_;
#if US_SESSION_DISK
  s.fast_loading = s.seeking && fast_load_;
#endif
  s.ended = ended_;
  s.failed = failed_;
  s.is_prg = player_.is_prg();
  s.needs_roms = loaded_ && player_.needs_roms();
  s.stuck_without_roms = player_.stuck_without_roms();
  const bool plain_prg = player_.is_prg() && !player_.is_basic_tune();
  s.song = plain_prg ? 0 : player_.song();
  s.songs = plain_prg ? 0 : player_.songs();
  s.frame_rate = pacer_.frame_rate();
  s.elapsed_ms = (s.frame_rate > 0.0)
    ? static_cast<uint32_t>(1000.0 * static_cast<double>(shown_frames()) / s.frame_rate)
    : 0;
  s.length_ms = loaded_ ? song_length_ms() : 0;
  s.frames = frame_;
  s.clock_hz = machine_->vic().timing().clock_hz;
  s.video_model = machine_->video_model();
  s.sid_count = machine_->sid().config().count;
  s.chip_mute = chip_mute_;
  memcpy(s.voice_mute, voice_mute_, sizeof(s.voice_mute));
  s.lag_us = pacer_.lag_us();
  s.resyncs = pacer_.resyncs();
  s.underruns = sink_ ? sink_->underruns() : 0;
  s.clipped = sink_ ? sink_->clipped() : 0;
#if US_SESSION_DISK
  s.disk = static_cast<bool>(boot_disk_);
  bool drive_1541 = false;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  drive_1541 = static_cast<bool>(drive1541_);
#endif
  s.drive_1541 = drive_1541;
  s.disk_serial = disk_serial_;
  s.file_calls = vdrive_ ? vdrive_->calls() : 0;
  s.disk_files = disk_ ? static_cast<uint16_t>(disk_->files().size()) : 0;
  snprintf(s.disk_name, sizeof(s.disk_name), "%s", disk_ ? disk_->name() : "");
#endif
#if US_DEBUGGER
  s.debug_stopped = machine_->debugger().stopped();
  s.debug_stops = machine_->debugger().stop().count;
#endif
  snprintf(s.sink, sizeof(s.sink), "%s", sink_ ? sink_->name() : "");
  snprintf(s.error, sizeof(s.error), "%s", error_);
}

} /* namespace usbsid */

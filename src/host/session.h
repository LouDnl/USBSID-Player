/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * session.h
 * Playback session for interactive frontends (Android, GUIs)
 * Machine and player run on an engine thread, commands are taken between
 * frames and a status snapshot is reported. A SessionSink decides where the
 * writes go and what paces the frames (phone audio, board, network, none)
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
#ifndef _US_HOST_SESSION_H_
#define _US_HOST_SESSION_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "input_state.h"
#include "machine.h"
#include "pacing.h"
#include "player.h"
#include "rom.h"
#include "sid_backend.h"
#include "sidfile.h"
#include "songlengths.h"
#include "types.h"
#include "vic_timing.h"
/* D64 disks, needs d64.cpp and vdrive.cpp of the build, drive1541.cpp with US_C64_DISPLAY */
#ifndef US_SESSION_DISK
#define US_SESSION_DISK 0
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
#include "vic_render.h"
#endif

namespace usbsid {

class D64Image;
class Drive1541;
class VirtualDrive;

/** @brief Size of a 1541 DOS ROM */
constexpr size_t kSessionDriveRomSize = 16384;

/** @brief Drive a D64 is served by */
enum class SessionDrive : uint8_t {
  Simple,     /* KERNAL level, loads at once, fastloaders do not work */
  Drive1541,  /* emulated 1541 with its DOS ROM, needs US_C64_DISPLAY */
};

/** @brief One directory entry of a disk */
struct SessionDiskFile {
  std::string name;      /* PETSCII */
  uint8_t type = 2;      /* 1 SEQ, 2 PRG, 3 USR */
  uint16_t blocks = 0;
  bool program = false;  /* can be started */
};

/** @brief Directory of a disk */
struct SessionDisk {
  std::string name;  /* PETSCII */
  std::string id;    /* PETSCII */
  unsigned free_blocks = 0;
  std::vector<SessionDiskFile> files;  /* in directory order */
};

/** @brief Play time of a song with unknown length, 0 for no limit */
constexpr uint32_t kSessionDefaultSongMs = 5u * 60u * 1000u;

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
/** @brief One emulated frame, as a SessionTap gets it */
struct SessionFrame {
  const uint8_t * picture;    /* kVicFrameW * kVicFrameH color indices, nullptr without one */
  uint32_t clock_hz;          /* clock_hz / cycles_per_frame is exact frame rate */
  uint32_t cycles_per_frame;
  VideoModel model;           /* VIC chip in use */
  bool after_break;           /* first one after a start, pause, seek or song change */
};

/**
 * @brief Takes every emulated frame and, from a sink with synthesis, its samples
 *
 * For a recording. Calls come from engine thread and must not block: a call waiting on a
 * disk, a pipe or a lock held over one stalls playback. Frames of a seek are not handed
 * over, a paused session hands over none
 */
class SessionTap
{
  public:
    virtual ~SessionTap(void) = default;

    /** @brief One frame is emulated, called with session lock held: copy and return */
    virtual void frame(const SessionFrame & frame) = 0;

    /**
     * @brief Samples of synthesis for the frame handed over last, before the device
     *
     * @param samples   interleaved, valid during call
     * @param frames    sample frames
     * @param channels  1 or 2
     * @param rate      sample frames per second
     */
    virtual void audio(const int16_t * samples, size_t frames, unsigned channels, unsigned rate)
    {
      (void)samples; (void)frames; (void)channels; (void)rate;
    }
};
#endif

/**
 * @brief Where the register writes go and what paces the frames
 *
 * Calls come from the engine thread, or from the caller thread while no engine runs
 */
class SessionSink
{
  public:
    virtual ~SessionSink(void) = default;

    /** @brief Short name for status and logs */
    virtual const char * name(void) const = 0;

    /** @brief The backend the machine writes to */
    virtual SidBackend & backend(void) = 0;

    /**
     * @brief Become the machine backend before a file is loaded, false when the output is unusable
     */
    virtual bool attach(Machine & machine) = 0;

    /**
     * @brief File is parsed and clock and chip count are known, false when the output cannot play it
     *
     * Runs before the tune init
     *
     * @param machine  the machine, on the tune video standard
     * @param tune     the parsed SID file, nullptr for a program
     */
    virtual bool prepare(Machine & machine, const SidFile * tune) = 0;

    /** @brief Engine is about to emulate one frame, called with session lock held */
    virtual void frame_begin(void) {}

    /**
     * @brief One frame is emulated, pass on its output, false when the output failed (device gone)
     *
     * Called outside the session lock, may block (full audio ring) and returns early when stopping is set
     */
    virtual bool frame_done(const std::atomic<bool> & stopping) = 0;

    /** @brief True when the session paces frames on the wall clock */
    virtual bool wall_clock(void) const = 0;

    /** @brief Microseconds to move the deadline of a frame, for a device that sets the pace */
    virtual int pace_shift_us(void) { return 0; }

    /**
     * @brief True when the output plays behind the emulation by a queue
     *
     * Elapsed time is shown from the wall clock (clamped to the emulated one)
     * and the last song plays out before the end
     */
    virtual bool lags_audio(void) const { return false; }

    /** @brief Silence the output for a pause or seek */
    virtual void silence(Machine & machine) { (void)machine; }

    /** @brief Backend that takes the writes of a seek, nullptr to drop them */
    virtual SidBackend * seek_backend(void) { return nullptr; }

    /** @brief Restore the sound after silence() from the register file */
    virtual void restore(Machine & machine) { (void)machine; }

    /** @brief Playback ended or the session closes */
    virtual void detach(Machine & machine) { (void)machine; }

    /** @brief Audio underruns while playing, 0 without a ring */
    virtual uint64_t underruns(void) const { return 0; }

    /** @brief Clipped samples, 0 without synthesis */
    virtual uint64_t clipped(void) const { return 0; }

    /**
     * @brief File of following play, before prepare()
     *
     * @param bytes   file contents, valid during call
     * @param len     length
     * @param is_sid  PSID/RSID, else PRG or P00
     */
    virtual void set_file(const data_t * bytes, size_t len, bool is_sid)
    {
      (void)bytes; (void)len; (void)is_sid;
    }

    /**
     * @brief Song starts from zero and is not paused, called with session lock held
     *
     * @param song       1 based, 0 for program without subtunes
     * @param length_ms  0 to play until stopped
     * @param more       session advances to following song at length_ms
     */
    virtual void song_started(uint16_t song, uint32_t length_ms, bool more)
    {
      (void)song; (void)length_ms; (void)more;
    }

    /** @brief Playback stopped or last song ended, output stays attached */
    virtual void stopped(void) {}

    /** @brief Session paused or resumed */
    virtual void paused(bool paused) { (void)paused; }

    /** @brief Mute of one voice or, with voice 0, whole chip, see Session::set_mute() */
    virtual void mute(uint8_t chip, uint8_t voice, bool muted)
    {
      (void)chip; (void)voice; (void)muted;
    }

    /** @brief False when output cannot jump ahead in song */
    virtual bool can_seek(void) const { return true; }

    /** @brief False when output cannot play a program with a disk */
    virtual bool takes_disk(void) const { return true; }

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /**
     * @brief Hand samples of synthesis to a tap, nullptr to stop, engine thread
     *
     * A sink without synthesis ignores it
     */
    virtual void set_audio_tap(SessionTap * tap) { (void)tap; }
#endif
};

/** @brief Discards everything, unpaced or wall clock paced */
class NullSessionSink final : public SessionSink
{
  public:
    explicit NullSessionSink(bool paced = false) : paced_(paced) {}

    const char * name(void) const override { return "none"; }
    SidBackend & backend(void) override { return backend_; }
    bool attach(Machine & machine) override
    {
      machine.set_sid_backend(backend_);
      return true;
    }
    bool prepare(Machine & machine, const SidFile * tune) override
    {
      (void)machine; (void)tune;
      return true;
    }
    bool frame_done(const std::atomic<bool> & stopping) override
    {
      (void)stopping;
      return true;
    }
    bool wall_clock(void) const override { return paced_; }

    /** @brief Writes seen */
    uint32_t writes(void) const { return backend_.writes; }

  private:
    NullSidBackend backend_;
    bool paced_;
};

/** @brief Playback choices unrelated to the output */
struct SessionOptions {
  /** Play the following subtune when a song reaches its length */
  bool auto_advance = true;
  /** Length of a song no database or file knows, 0 to play until stopped */
  uint32_t default_song_ms = kSessionDefaultSongMs;
  /** Honour song lengths at all */
  bool use_song_lengths = true;
  /** SID count every PRG/P00 starts with, 1 to kMaxSids, 0 counts as 2 (a SID file carries its own count) */
  uint8_t prg_sids = 2;
  /** SID base addresses for a PRG/P00 (first prg_sids used, rest zeroed), invalid ones fall back to $D400 + n * $20 */
  uint16_t prg_base[kMaxSids] = { 0xd400, 0xd420, 0xd440, 0xd460, 0xd480, 0xd4a0, 0xd4c0,
                                  0xd4e0, 0xd500, 0xd520, 0xd540, 0xd560, 0xd580, 0xd5a0,
                                  0xd5c0 };
  /** Video clock every PRG/P00 starts with, 1 PAL, 2 NTSC, anything else counts as PAL */
  uint8_t prg_video = 1;
  /** RAM expansion unit in KB, see reu_size_valid(), 0 for none. Desktop builds only */
  uint32_t reu_kb = 0;
  /** What its memory starts with, at most reu_kb, nullptr for none. Never written back */
  std::shared_ptr<const std::vector<data_t>> reu_image;
  /** CPU turbo, off by default. Desktop builds only */
  TurboConfig turbo;
#if US_UCI
  /** Command interface of an Ultimate, off by default. A program reads files below uci.dir only, see UciConfig */
  UciConfig uci;
#endif
  bool disk_fast_load = false;       /* start load of a 1541 silent and at full speed */
};

/** @brief Default SID base of chip n, $D400 + n * $20 */
inline uint16_t session_default_sid_base(uint8_t n)
{
  return static_cast<uint16_t>(0xd400 + n * 0x20);
}

/** @brief SID base accepted as is: $D400-$D7E0 or $DE00-$DFE0 in steps of $20 */
inline bool session_sid_base_valid(uint16_t base)
{
  const bool d4 = base >= 0xd400 && base <= 0xd7e0;
  const bool de = base >= 0xde00 && base <= 0xdfe0;
  return (d4 || de) && (base & 0x1f) == 0;
}

/** @brief Clamp a PRG SID count to 1..kMaxSids, 0 counts as 2 */
inline uint8_t session_prg_sid_count(uint8_t count)
{
  return (count == 0) ? 2 : (count > kMaxSids) ? kMaxSids : count;
}

/** @brief Snapshot of a session, copied under the lock */
struct SessionStatus {
  bool loaded = false;
  bool playing = false;        /* Engine running a tune, paused or not */
  bool paused = false;
  bool seeking = false;
  bool fast_forward = false;   /* set_fast_forward() is at work, seeking is set too */
  bool fast_loading = false;   /* start load of a 1541 runs at full speed, seeking is set too */
  bool ended = false;          /* Last song played out */
  bool failed = false;         /* Output failed, see error */
  bool is_prg = false;
  bool needs_roms = false;     /* Needs BASIC and KERNAL */
  bool stuck_without_roms = false;
  uint16_t song = 0;           /* 1 based */
  uint16_t songs = 0;
  uint32_t elapsed_ms = 0;     /* In the current song */
  uint32_t length_ms = 0;      /* 0: plays until stopped */
  uint64_t frames = 0;         /* since play() */
  double frame_rate = 0.0;
  uint32_t clock_hz = 0;
  VideoModel video_model = VideoModel::Pal6569;  /* VIC chip in use, for a program from play() on */
  uint8_t sid_count = 0;
  uint16_t chip_mute = 0;      /* bit 0 = chip 1 */
  uint8_t voice_mute[kMaxSids] = { 0 };  /* bits 0-2 = voices 1-3 */
  int64_t lag_us = 0;          /* wall clock pacing only */
  uint32_t resyncs = 0;
  uint64_t underruns = 0;
  uint64_t clipped = 0;
  bool disk = false;           /* A D64 is loaded */
  bool drive_1541 = false;     /* Served by emulated 1541 */
  uint32_t disk_serial = 0;    /* Advances when disk in drive changes */
  uint32_t file_calls = 0;     /* KERNAL calls served by simple drive */
  uint16_t disk_files = 0;     /* Directory entries of disk in drive */
  char disk_name[24] = { 0 };  /* PETSCII */
  char sink[16] = { 0 };
  char error[96] = { 0 };
#if US_DEBUGGER
  bool debug_stopped = false;  /* Machine stands still, see debug_run() */
  uint32_t debug_stops = 0;    /* Number of stops, see DebugSnapshot::stop */
#endif
};

/**
 * @brief A tune or program playing on an engine thread
 *
 * Commands come from any thread, queued between two frames while the engine
 * runs and executed at once while it is stopped. stop() drops queued ones,
 * apart from set_options() and set_mute()
 */
class Session
{
  public:
    Session(void);
    ~Session(void);

    Session(const Session &) = delete;
    Session & operator=(const Session &) = delete;

    /**
     * @brief Choose the output, stops playback first
     *
     * @param sink  the output, owned by the session
     */
    void set_sink(std::unique_ptr<SessionSink> sink);

    /** @brief Change playback options, applied from the following song */
    void set_options(const SessionOptions & options);

    /**
     * @brief Replace the ROM images, applied at the following play()
     *
     * @param basic    kRomSizeBasic bytes or nullptr
     * @param kernal   kRomSizeKernal bytes or nullptr (stub KERNAL)
     * @param chargen  kRomSizeChargen bytes or nullptr
     */
    void set_roms(const data_t * basic, const data_t * kernal, const data_t * chargen);

    /** @brief Back to the default ROM set of the build */
    void default_roms(void);

    /**
     * @brief Copy the song length database text (Songlengths.md5)
     *
     * @param text  file contents, empty to drop it
     * @param len   length
     */
    void set_song_lengths(const char * text, size_t len);

    /**
     * @brief Copy and parse a SID file, PRG or P00, false when it is neither, stops playback first
     *
     * @param bytes  file contents
     * @param len    length
     * @param song   1 based subtune, 0 for the file default
     */
    bool load(const data_t * bytes, size_t len, uint16_t song = 0);

#if US_SESSION_DISK
    /**
     * @brief Read directory of a disk image, false with error for anything but a D64
     *
     * @param bytes  file contents
     * @param len    length
     * @param out    directory
     * @param error  why false is returned
     */
    static bool read_disk(const data_t * bytes, size_t len, SessionDisk & out,
                          std::string & error);

    /**
     * @brief Copy a D64 and choose one of its programs, stops playback first
     *
     * play() starts it with the disk in drive 8. Disk is read only
     *
     * @param bytes  file contents
     * @param len    length
     * @param name   PETSCII, wildcards as on a drive, nullptr for first program
     * @return false for a bad image or without such a program (see status().error)
     */
    bool load_disk(const data_t * bytes, size_t len, const char * name = nullptr);

    /** @brief Like load_disk(), program chosen by its place in SessionDisk::files */
    bool load_disk_entry(const data_t * bytes, size_t len, size_t entry);

    /** @brief Copy a D64 without choosing a program: play() ends at BASIC, disk in drive 8 */
    bool load_disk_idle(const data_t * bytes, size_t len);

    /**
     * @brief Swap disk of a playing program, no reset
     *
     * Following play() starts again with disk of load_disk()
     *
     * @return false for a bad image or without a playing disk program
     */
    bool insert_disk(const data_t * bytes, size_t len);

    /** @brief Directory of disk in drive, false without a loaded D64 */
    bool disk(SessionDisk & out) const;

    /**
     * @brief Choose drive of a D64, applied at following play(), kept until changed
     *
     * play() fails when 1541 is chosen without a ROM or is not part of build, it
     * never falls back to simple drive
     *
     * @param drive  drive
     * @param rom    1541 DOS ROM, copied, nullptr for none
     * @param len    kSessionDriveRomSize
     */
    void set_drive(SessionDrive drive, const data_t * rom = nullptr, size_t len = 0);
#endif

    /**
     * @brief Start the loaded file and the engine thread
     *
     * Returns false without a loaded file or sink, or when the output or start
     * failed (see status().error)
     */
    bool play(void);

    /** @brief Stop the engine and silence the output */
    void stop(void);

    /** @brief Hold or resume playback, output is silenced while held */
    void pause(bool paused);

    /** @brief Following or previous subtune from its start, wraps */
    void next_subtune(void);
    void previous_subtune(void);

    /**
     * @brief One subtune from its start
     *
     * @param song  1 to songs, out of range does nothing
     */
    void select_song(uint16_t song);

    /**
     * @brief Jump forward in the current song, emulating unpaced and silent
     *
     * @param ms  position to jump to, behind the current one does nothing
     */
    void seek(uint32_t ms);

    /**
     * @brief Run on silent and unpaced until switched off, picture goes on
     *
     * Ends by itself at the end of a song with a known length, at a song change and
     * with seek(). Does nothing while a start load runs or the output cannot seek
     */
    void set_fast_forward(bool on);

    /**
     * @brief Mute one voice or a whole chip, kept across subtunes
     *
     * @param chip   1 to kMaxSids
     * @param voice  1 to 3, 0 for the whole chip
     * @param muted  true to silence
     */
    void set_mute(uint8_t chip, uint8_t voice, bool muted);

    /**
     * @brief Choose the VIC chip, applied at following load() and play(), kept until changed
     *
     * A tune naming the other video standard plays on its default chip, a program runs on
     * the chosen chip whatever SessionOptions::prg_video says
     *
     * @param model  chip (names: vic_chip_parse()), VideoModel::Count for default chip of each file
     */
    void set_vic_chip(VideoModel model);

    /**
     * @brief Hold a C64 key down or let it up, from the following frame on
     *
     * Several keys can be held, a press shorter than a frame is seen for one frame.
     * Input counts while a file plays only: load(), play() and stop() let everything up
     *
     * @param key      place in the matrix, see key_for_char(), Shift is held with it if key.shift
     * @param pressed  true to hold
     */
    void set_key(KeyPos key, bool pressed);

    /** @brief Press RESTORE (NMI) */
    void press_restore(void);

    /**
     * @brief Set all directions and fire of one joystick, from the following frame on
     *
     * Lines are shared with the keyboard as on a C64: port 1 shows up as keys, port 2 can
     * hide or add keys of a scan
     *
     * @param port  1 ($dc01) or 2 ($dc00)
     * @param bits  kJoyUp to kJoyFire, 0 to let go
     */
    void set_joystick(uint8_t port, uint8_t bits);

    /** @brief Let every key and both joysticks up and drop text still to type (focus lost) */
    void release_input(void);

    /**
     * @brief Type text on the C64 keyboard, any length, four frames per character
     *
     * Follows text still being typed, characters without a key are skipped, \n is RETURN
     */
    void type_text(const std::string & text);

#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    /**
     * @brief Switch C64 picture on or off, off by default, kept across loads
     *
     * Also switches sprite collisions, a program that reads them needs it on before play().
     * Played files give their first picture after two frames, a tune gives none during seek()
     */
    void set_picture(bool on);

    /**
     * @brief Copy picture of the last finished frame when there is a newer one
     *
     * Waits for no more than a copy, whatever engine and output do. After pause(), stop() and
     * song end the last picture stays, load() and set_picture(false) replace it by a black one
     *
     * @param frame  room for kVicFrameW * kVicFrameH color indices, untouched without a newer one
     * @param count  count of the picture held by caller, 0 for none, updated by a copy
     * @return true when frame holds a newer picture
     */
    bool picture(uint8_t * frame, uint64_t & count) const;

    /**
     * @brief Hand every emulated frame to a tap, nullptr to stop, any thread
     *
     * Kept across loads, plays and sinks. A tap captures picture whatever set_picture()
     * says. Session holds a reference until engine let go of the tap
     */
    void set_tap(std::shared_ptr<SessionTap> tap);
#endif

#if US_DEBUGGER
    /* ---- memory viewer and debugger ---- */
    /*
     * All of it from any thread. A stop holds the machine between two instructions, in the middle
     * of a frame: status().debug_stopped is set, output is silenced as by pause() and all commands
     * go on working. Stop, load, play and a song change end it, pause(false) does not.
     * An output that runs the tune on its own (onboard player) pauses only, steps do not move it
     */

    /**
     * @brief Copy state and blocks of memory, all of the same point in time
     *
     * Without a side effect on the machine. While playing a snapshot comes from a point that moves
     * through the frame, waits for it up to a frame. Without one, blocks are read between two
     * frames. After stop() and song end the last state stays
     *
     * @param snapshot  nullptr for none
     * @param blocks    memory to copy, got is filled in
     * @param count     number of them
     */
    void debug_read(DebugSnapshot * snapshot, DebugRead * blocks = nullptr, size_t count = 0) const;
    /** @brief One block alone, returns bytes copied */
    size_t debug_read(DebugMemory memory, uint32_t address, data_t * to, size_t len) const;

    /**
     * @brief Write memory, on the engine thread between two instructions
     *
     * Cpu writes as a program would, registers and RAM below ROM included, and a SID register goes
     * to the output. Io does that for $d000-$dfff whatever is banked in. Both need a file that plays.
     * Drive writes below $8000 as its CPU would
     *
     * @return false for a ROM or an address outside
     */
    bool debug_write(DebugMemory memory, uint32_t address, const data_t * bytes, size_t len);
    /** @brief Set a CPU register between two instructions of a file that plays, Pc also ends a JAM */
    void debug_set_register(DebugRegister reg, uint16_t value);

    /** @brief Stop at the following instruction, does nothing while stopped. Ends pause() */
    void debug_break(void);
    /**
     * @brief Go on after a stop, ends pause()
     *
     * A run that reaches its second frame gets sound and frame pacing back, shorter ones stay silent
     *
     * @param how    all but Continue also work while playing, a stop follows
     * @param where  address or raster line, a line the VIC does not have is never reached
     */
    void debug_run(DebugRun how = DebugRun::Continue, uint16_t where = 0);

    /**
     * @brief Add a breakpoint, kept across load() and play()
     *
     * They count from init of a tune and from RUN of a program on, not during a boot
     *
     * @return its id, 0 for a raster line no VIC has
     */
    uint32_t debug_add(const DebugBreakpoint & point);
    /** @brief Replace one, hits start over. This and the following: false for an unknown id */
    bool debug_change(uint32_t id, const DebugBreakpoint & point);
    bool debug_enable(uint32_t id, bool on);
    bool debug_remove(uint32_t id);
    void debug_clear(void);
    /** @brief All of them with their hits */
    std::vector<DebugBreakpointState> debug_breakpoints(void) const;
#endif

    /**
     * @brief Run a function at the start of the engine thread (priority etc), set before play()
     */
    void set_engine_thread_setup(std::function<void(void)> setup);

    /** @brief Copy of the current state */
    SessionStatus status(void) const;

    /** @brief Loaded SID file, valid until the following load() */
    const SidFile & tune(void) const { return player_.tune(); }

    /** @brief Loaded program, valid until the following load() */
    const PrgFile & program(void) const { return player_.prg(); }

  private:
    void engine(void);
    void join(void);
    std::unique_lock<std::mutex> lock_as_caller(void) const;
    void run_or_queue(std::function<void(void)> command, bool keep = false);
    bool begin(void);
    bool load_file(uint16_t song);
    void apply_input(void);
    void drop_input(void);
    void after_song_start(void);
    void apply_mutes(void);
    void finish_seek(void);
    void start_seek(uint64_t target);
    bool has_following_song(void) const;
    uint32_t song_length_ms(void) const;
    void fail(const char * message);
    void update_status(void);
#if US_SESSION_DISK
    void begin_fast_load(void);
    bool fast_load_over(void);
    bool load_disk_program(std::shared_ptr<D64Image> image, size_t entry, bool first,
                           const std::string & error);
    bool prepare_disk(void);
    void attach_drive(void);
#endif
    void detach_drive(void);
    void release_disk(void);
    uint64_t shown_frames(void) const;
    void anchor_shown(uint64_t shown);
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    void update_capture(void);
    void publish_picture(void);
    void blank_picture(void);
#endif
#if US_DEBUGGER
    bool debug_ready(void) const { return player_.playing() && !ended_ && !failed_; }
    struct DebugRequest {
      DebugSnapshot * snapshot;
      DebugRead * blocks;
      size_t count;
      std::promise<void> served;
    };
    bool debug_moving(void) const;
    void debug_fill(DebugSnapshot * snapshot, DebugRead * blocks, size_t count) const;
    void serve_debug_reads(void);
    cycle_t debug_spot(void);
    void debug_store(DebugMemory memory, uint32_t address, const std::vector<data_t> & bytes);
    void enter_stop(void);
    void leave_pause(void);
    void resume_output(void);
#endif

    std::unique_ptr<Machine> machine_;
    Player player_;
    std::unique_ptr<SessionSink> sink_;
    std::unique_ptr<RomStore> rom_store_;
    bool custom_roms_ = false;
    SessionOptions options_;

    std::vector<data_t> bytes_;
    std::vector<char> lengths_db_;
    SongLengths lengths_;
    VideoModel vic_chip_ = VideoModel::Count;  /* set_vic_chip(), Count for none */
    bool loaded_ = false;
    bool is_sid_ = false;
    uint16_t start_song_ = 0;

#if US_SESSION_DISK
    /* Images outlive drives that point into them */
    std::shared_ptr<D64Image> boot_disk_;  /* of load_disk(), empty without one */
    std::shared_ptr<D64Image> disk_;       /* in drive */
    size_t disk_entry_ = 0;                /* program of boot_disk_ */
    bool disk_first_ = false;              /* that program was not named */
    uint32_t disk_serial_ = 0;
    SessionDrive drive_choice_ = SessionDrive::Simple;
    std::vector<data_t> drive_rom_;
    std::unique_ptr<VirtualDrive> vdrive_;
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    std::unique_ptr<Drive1541> drive1541_;
#endif
    std::deque<KeyPos> start_keys_;        /* LOAD line of 1541, waits for queue */
    std::deque<KeyPos> loaded_keys_;       /* RUN or SYS line of 1541, waits for end of load */
    bool starting_ = false;                /* start of a disk program is being typed */
    bool disk_idle_ = false;               /* no program chosen, wait at BASIC */
    bool fast_load_ = false;               /* seek that ends with start load of 1541 */
#endif

    Pacer pacer_;
    uint64_t frame_ = 0;
    uint64_t song_frame0_ = 0;
    uint64_t seek_to_ = 0;       /* frame a seek ends on, 0 for none */
    bool fast_forward_ = false;  /* that seek is a fast forward */
    bool paused_ = false;
    bool ended_ = false;
    bool failed_ = false;
    uint16_t chip_mute_ = 0;
    uint8_t voice_mute_[kMaxSids] = { 0 };
    char error_[96] = { 0 };
#if US_DEBUGGER
    bool debug_quiet_ = false;   /* output silenced by a stop */
    uint32_t debug_frames_ = 0;  /* frames run like that */
    uint32_t debug_stops_ = 0;   /* stops seen */
    uint32_t debug_spot_ = 0;    /* cycle in frame of last snapshot */
    mutable std::deque<std::shared_ptr<DebugRequest>> debug_requests_;  /* wait for engine */
#endif

    InputState input_;
    std::string typing_;         /* text waiting for room in the keyboard queue */
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
    bool picture_on_ = false;
    std::shared_ptr<SessionTap> tap_;  /* guarded by lock_ */
    bool tap_break_ = true;            /* following frame of tap does not continue the last */
    /* Guards picture_ and picture_count_, held for a copy only, taken after lock_ */
    mutable std::mutex picture_lock_;
    std::vector<uint8_t> picture_;  /* empty until the first one */
    uint64_t picture_count_ = 0;
#endif

    /* Shown elapsed time for lagging outputs (see shown_frames()) */
    mutable std::chrono::steady_clock::time_point shown_t0_ =
      std::chrono::steady_clock::now();
    mutable uint64_t shown_base_ = 0;  /* song frames shown at the anchor */
    mutable uint64_t shown_last_ = 0;  /* last song frames shown */

    std::function<void(void)> thread_setup_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    mutable std::mutex lock_;
    /* Count callers waiting for lock_, engine stands back while any wait */
    mutable std::atomic<int> waiters_{0};
    std::condition_variable wake_;
    struct Command {
      std::function<void(void)> run;
      bool keep;  /* a setting, outlives stop() */
    };
    std::deque<Command> commands_;
    SessionStatus status_;
};

} /* namespace usbsid */

#endif /* _US_HOST_SESSION_H_ */

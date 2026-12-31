/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * cli_help.cpp
 * Command line help: a short default view and one section per item
 *
 * Every option is written once in kOpts, sections list option ids, so an option can
 * appear in more than one section. Text is stored unwrapped and wrapped at kHelpWidth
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

#include "cli_help.h"

#include <cstdio>
#include <cstring>

#ifndef US_PLAYER_VERSION
#define US_PLAYER_VERSION "?"
#endif

#if !defined(US_HAVE_RTMIDI)
#define US_HAVE_RTMIDI 0
#endif
#if !defined(US_HAVE_NETDEVICE)
#define US_HAVE_NETDEVICE 0
#endif
#if !defined(US_C64_DISPLAY)
#define US_C64_DISPLAY 0
#endif
#if !defined(US_SCOPE)
#define US_SCOPE 0
#endif

namespace usbsid {

namespace {

constexpr unsigned kTextCol = 20;   /* where option text starts */
constexpr unsigned kLabelMax = 18;  /* longest "  label" that keeps text on the same row */

enum class Gate { Always, Midi, Nsd, Display, DisplayMidi, Scope, HardSID };

bool gate_open(Gate g)
{
  switch (g) {
    case Gate::Always:      return true;
    case Gate::Midi:        return US_HAVE_RTMIDI != 0;
    case Gate::Nsd:         return US_HAVE_NETDEVICE != 0;
    case Gate::Display:     return US_C64_DISPLAY != 0;
    case Gate::Scope:       return US_SCOPE != 0;
#ifdef USBSID_HARDSID
    case Gate::HardSID:     return true;
#else
    case Gate::HardSID:     return false;
#endif
    case Gate::DisplayMidi: return US_C64_DISPLAY != 0 && US_HAVE_RTMIDI != 0;
  }
  return true;
}

/* One option. brief is the text of the default view, nullptr when it shows none.
 * Placeholders in text: {outputs} the output modes of this build, {prog} the program name */
struct Opt {
  const char * id;
  const char * label;
  const char * brief;
  const char * text;
  Gate gate;
};

const Opt kOpts[] = {
  /* Playing */
  { "song", "-s,  --song N", "start at subtune N (default: the tune's own)",
    "start at subtune N (default: the tune's own), plays on into the following songs unless --single",
    Gate::Always },
  { "single", "-1,  --single", "play only this song, stop when it ends",
    "play only this song, stop when it ends", Gate::Always },
  { "seconds", "-t,  --seconds N", "stop after N seconds (default: play until ctrl-c)",
    "stop after N seconds (default: play until ctrl-c)", Gate::Always },
  { "info", "-i,  --info", "print what the file says and exit",
    "print what the file says and exit", Gate::Always },
  { "nodevice", "-n,  --no-device", "run without hardware, useful for checking a tune",
    "run without hardware, useful for checking a tune", Gate::Always },
  { "pal", "-P,  --pal", "force PAL timing", "force PAL timing", Gate::Always },
  { "ntsc", "-N,  --ntsc", "force NTSC timing", "force NTSC timing", Gate::Always },
  { "vic", "--vic MODEL", nullptr,
    "VIC chip: 6569 (default for PAL), 6569r1, 6569r5, 8565, 6572 (PAL-N), 6567 (default for NTSC), "
    "6567r56a or 8562. Forces its video standard like -P or -N, refused with the other one. A SID "
    "file that asks for another standard plays on its default chip",
    Gate::Always },
  { "vspbug", "--vsp-bug[=SEED]", nullptr,
    "play on a C64 with the VSP bug: a VSP (DMA delay) may corrupt RAM at addresses ending in 7 or f. "
    "Off by default. SEED picks the damage and repeats it, default 1",
    Gate::Always },
  { "reu", "--reu SIZE", nullptr,
    "RAM expansion unit: 128, 256, 512 (KB), 1m, 2m, 4m, 8m or 16m. Off by default. Registers sit at "
    "$DF00-$DF17 without the mirrors above, where FM/OPL and more SIDs go: a SID at $DF00 hides it",
    Gate::Always },
  { "reuimage", "--reu-image FILE", nullptr,
    "start with FILE in the memory of --reu, at most its size. The file is never written", Gate::Always },
  { "turbo", "--turbo MODE", nullptr,
    "CPU turbo of an Ultimate 64, I/O stays at 1 MHz. A speed (1, 2, 3, 4, 6, 8, 10, 12, 14, 16, 20, 24, "
    "32, 40, 48 or 64 MHz) is fixed. regs lets a program set it in $D031, bit as well while bit 0 of $D030 is "
    "set. regs:MHZ and bit:MHZ give the speed to start with, default 1 for regs, 64 for bit. Off by default",
    Gate::Always },
  { "turbobad", "--turbo-no-badlines", nullptr,
    "with --turbo: bad lines and sprites hold I/O accesses only, not the CPU", Gate::Always },
  { "uci", "--uci", nullptr,
    "Ultimate Command Interface at $DF1C-$DF1F: DOS and control commands, no network. Off by default, a SID at "
    "$DF00 hides it. Without --uci-dir a program has no access to files", Gate::Always },
  { "ucidir", "--uci-dir DIR", nullptr,
    "with --uci: let a program read files and folders inside DIR, never outside it. Links and hidden files are "
    "left out", Gate::Always },
  { "uciwrite", "--uci-write", nullptr,
    "with --uci-dir: let a program create, change, rename and delete files in DIR too. Use a folder made for "
    "it", Gate::Always },
  { "noroms", "--no-roms", nullptr,
    "run on the stub KERNAL, without BASIC and character ROM, the way a build without ROMs does",
    Gate::Always },
  { "sidcount", "-sc, --sid-count N", nullptr,
    "SIDs a PRG/P00 uses, 1 to 15, at $D400 + n*$20 (default: one on the board, two for audio and nsd; "
    "--scope bars show one unless this says more). A SID file brings its own count: refused for one",
    Gate::Always },
  { "selectsids", "-ss, --select-sids SPEC", nullptr,
    "play only these of the tune's SIDs, on the board's sockets in the order given. SPEC is a comma "
    "separated list of tune SID numbers counting from 1, each optionally followed by :SLOT to name "
    "the exact socket it lands on, also counting from 1. For example 3,4,5 puts the tune's 3rd SID "
    "on the board's first socket, its 4th on the second, and its 5th on the third; 3:1,5:4 instead "
    "puts the 3rd SID on the first socket and the 5th on the fourth, leaving the second and third "
    "empty. A bare entry claims the lowest socket no :SLOT entry already claimed. At most 4 sockets "
    "are used on one board, or every SID of the boards --boards opened. fm or fm:SLOT puts the "
    "tune's FM/OPL on that socket, only when it is the board's configured FM/OPL; with SPEC given, "
    "an FM/OPL not named this way is not played (--output=usbsid only; default: the tune's first N "
    "SIDs on the first N sockets, in order)",
    Gate::Always },
  { "songlengths", "-sl, --songlengths F", nullptr,
    "HVSC Songlengths database, to stop when the song ends. F is used as given. Without -sl searched "
    "in order: $SONGLENGTHS, HVSC tree of $HVSCROOT, $HVSC_BASE, $HVSC or $HVSC_ROOT, home directory, "
    "common HVSC locations of OS, $HVSCDB",
    Gate::Always },
  { "nosonglengths", "-nsl, --no-songlengths", nullptr,
    "ignore it even when one is found", Gate::Always },
  { "mute", "-m,  --mute SPEC", nullptr,
    "silence voices (gate/sustain forced off; everything else for that voice still reaches the "
    "backend). SPEC is a comma separated list of CHIP:VOICE or CHIP for all three, chips and voices "
    "counting from 1, for example 1:3 or 2 or 1:1,1:2",
    Gate::Always },
  { "solo", "-S,  --solo SPEC", nullptr,
    "the other way round, and harder: only SPEC's writes reach the backend, everything else is "
    "dropped before it gets there (and before -srw sees it), not just silenced. --solo 1:2 --wav "
    "v2.wav records voice two on its own with no other chip/voice traffic",
    Gate::Always },
  { "mutesolo", "-ms, --mute-solo SPEC", nullptr,
    "the old --solo: silence everything except SPEC the soft way, same as --mute. Kept under its own "
    "name for anyone relying on that behavior specifically",
    Gate::Always },

  /* Output and boards */
  { "output", "-o,  --output M", "{outputs}",
    "{outputs} {prog} falls back to audio when no board is found. onboard uploads the tune to the "
    "board's own player (_em firmware, one board, file or - for stdin, at most 65535 bytes) and "
    "follows it with the same keys; --boards takes one serial or index there, and -T -S -ms -ss -fa "
    "-w are refused",
    Gate::Always },
  { "detach", "--detach", nullptr,
    "with --output=onboard: send, start and exit, the tune keeps playing on the board", Gate::Always },
  { "boardcmd", "--board-stop, --board-pause, --board-next, --board-prev", nullptr,
    "send that command to the board's own player and exit, no file needed", Gate::Always },
  { "listboards", "-lb, --list-boards", nullptr,
    "list every attached board's serial number and exit", Gate::Always },
  { "boards", "-b,  --boards SPEC", nullptr,
    "open these boards for --output=usbsid instead of the one the driver picks, in this order (board "
    "1 is the first, etc.). SPEC is a comma separated list of serial numbers from --list-boards, for "
    "example AB12,CD34 opens AB12 as board 1 and CD34 as board 2 regardless of USB-connect order, "
    "and leaves any other attached board untouched. The tune's SIDs are spread across every opened "
    "board's SIDs, board 1's first. (default: one board, the first in USB bus/port order)",
    Gate::Always },
  { "hardsid", "     --boards hardsid:4u[:SOCKETS], hardsid:uplay[:SOCKET]", nullptr,
    "play on a HardSID. 4U: all four sockets or the listed ones, hardsid:4u:2,3 plays SID 1 on "
    "socket 2 and SID 2 on socket 3. UPlay: one SID, socket 1 or the given one. Name USBSID-Pico "
    "serial numbers too to use both, their SIDs come first. No -rr. A silent "
    "HardSID needs its power switched off and on",
    Gate::HardSID },
  { "hardsidbuffer", "     --hardsid-buffer MS", nullptr,
    "sound of a HardSID comes this much later, 20 to 500 (default 60). Raise it when playback has gaps",
    Gate::HardSID },
  { "readback", "-rr", nullptr,
    "read the SID back from the chip, not the mirror. Plays with blocking cycled writes, no ring "
    "buffer (like VICE -usreadmode 1), needed for in-band config of usbsidcfg.prg", Gate::Always },
  { "forcetwo", "-f", nullptr,
    "force playback into socket two, multi SID tunes swap sockets one and two", Gate::Always },
  { "mirror", "--mirror", nullptr,
    "also play socket one on socket two (--output=usbsid, one board, each socket holds at least as "
    "many SIDs as tune uses; not with -fa or -ss; FM/OPL not mirrored). Doubles SID writes: play "
    "speed of write heavy tunes such as HBFS and justinblue varies, likely slow",
    Gate::Always },
  { "forceaddr", "-fa XX", nullptr, "force everything to physical base $XX (hex)", Gate::Always },
  { "overhead", "-oh, --overhead N", nullptr,
    "Cycles one USBSID-Pico hardware access costs, taken off every delay by the player (default 1). "
    "Meant for hardware only: audio and wav always use 0, software NSD servers need 0. "
    "--output=nsd defaults to 0: firmware 0.9.1 and newer takes that cycle off itself, pass 1 for "
    "older firmware",
    Gate::Always },

  /* Sound and audio */
  { "wav", "-w,  --wav FILE", nullptr,
    "write a WAV instead of playing, implies --output=wav. A tune with more songs records from the "
    "start song through the last, use -1/--single (or -t) for one song. With -nsl and no -t the WAV "
    "never ends",
    Gate::Always },
  { "rate", "-ra, --rate N", nullptr,
    "sample rate for audio and wav (default 44100). A device may impose its own, which is then what "
    "is used",
    Gate::Always },
  { "quality", "-q,  --quality Q", nullptr, "fast (linear) or good (sinc, default)", Gate::Always },
  { "stereo", "-st, --stereo", nullptr,
    "pan multi-SID tunes per the v5 file's own hint (--output=audio/wav only; off by default, one "
    "channel)",
    Gate::Always },
  { "residvol", "-rv, --resid-volume N", nullptr,
    "reSIDfp (SID) output level, percent, 0 and up (--output=audio/wav only; default 100)",
    Gate::Always },
  { "fmvol", "-fv, --fmopl-volume N", nullptr,
    "FM/OPL output level, percent, 0 and up (same scope; default 100)", Gate::Always },
  { "trace", "-T,  --trace FILE", nullptr,
    "write every SID register event to FILE, laid out like -srw (chip, C64 address, register:value, "
    "[C] cycle delta) plus the running cycle total and the play time MM:SS.mmm. Records what is "
    "played, also works with a board and with --wav; add -n for a silent run that only records",
    Gate::Always },

  /* MIDI */
  { "listmidi", "-lm, --list-midi", nullptr, "list every available midi output device", Gate::Midi },
  { "asid", "-a,  --asid N", nullptr,
    "Midi supporting ASID port to use for --output=asid (default is 0)", Gate::Midi },
  { "midiin", "--midi-in PORT", nullptr,
    "host MIDI input into emulated Datel MIDI cartridge (MC68B50 ACIA on IO1: status $DE06, data "
    "$DE07); PORT is index or part of name, list shows ports. With or without --display, runs in "
    "real time",
    Gate::DisplayMidi },

  /* NSD */
  { "nethost", "-nh, --net-host H", nullptr,
    "Network SID Device server to connect to for --output=nsd (default 127.0.0.1)", Gate::Nsd },
  { "netport", "-np, --net-port P", nullptr, "its TCP port (default 6581)", Gate::Nsd },
  { "netsids", "-ns, --net-sids N", nullptr,
    "SIDs to tell it about (default: the tune's own count)", Gate::Nsd },
  { "nsdpacket", "-nk, --nsd-packet BYTES", nullptr,
    "largest TRY_WRITE/_EX payload, 1020-16384 (default 1020). Above 1024 needs server accepting it, "
    "Pico W takes 1024 at most. sid-device likely fails above 4092 (untested)",
    Gate::Nsd },
  { "nsdbatch", "-nb, --nsd-batch CYCLES", nullptr,
    "batch time ceiling, 4096-200000 (default 45000); server answers BUSY past own queue limit; "
    "raised value adds fast attack on slow replies",
    Gate::Nsd },

  /* Disks */
  { "disk", "--disk FILE", nullptr,
    "add a D64 for device 8, key d swaps between disks; a D64 as the file starts its first program "
    "(or --d64-file NAME). A virtual drive serves KERNAL OPEN, LOAD and the directory, read only. "
    "Fastloaders, IRQ loaders, G64/D71/D81 do not run",
    Gate::Always },
  { "d64file", "--d64-file NAME", nullptr, "program to start from a D64 (wildcards ok)", Gate::Always },
  { "drive1541", "--drive-1541", nullptr,
    "run an emulated 1541 with its own DOS instead of the KERNAL level drive: fastloaders and multi "
    "disk demos work. A D64 as the file boots to BASIC and types LOAD\"*\",8,1 and RUN (or LOAD of "
    "--d64-file NAME). Needs the 16 KB 1541 ROM",
    Gate::Always },
  { "driverom", "--drive-rom FILE", nullptr,
    "1541 ROM file or the folder holding it (dos1541-325302-01+901229-05.bin); without it VICE data "
    "folders are tried. Not shipped with this player",
    Gate::Always },

  /* C64 screen */
  { "display", "--display", nullptr,
    "live C64 screen with debug footer, needs terminal on stdin and stdout. "
#if defined(US_KITTY) && US_KITTY
    "VIC picture (48 to 320 columns) in Kitty, Ghostty and WezTerm, key g switches to text; text screen "
    "in other terminals and with --display-ascii. "
#endif
    "With -n or -o wav runs in real time. Tab toggles player keys and C64 keyboard, Ctrl-C quits in both",
    Gate::Display },
  { "displayfps", "--display-fps N", nullptr, "redraw limit of --display, default 20", Gate::Display },
  { "scope", "--scope", nullptr,
    "voice waves, FM and volume. With --display beside the screen or below it. Without --display "
    "over the right columns (from column 83) of the normal output, needs a terminal on stdin and "
    "stdout at least 126 columns wide, long lines are cut to 82 columns. o toggles. Audio and wav "
    "output read reSIDfp, a board, network or asid output gets a muted reSIDfp copy",
    Gate::Scope },
  { "displaydump", "--display-dump FILE", nullptr,
    "write C64 text screen to FILE at exit, - for stdout; a name ending in .ppm gets the VIC picture", Gate::Display },
  { "displayat", "--display-at N", nullptr, "write it at frame N instead of at exit", Gate::Display },
  { "displayansi", "--display-ansi", nullptr,
    "dump with 24-bit colors and border (default plain)", Gate::Display },
  { "displayascii", "--display-ascii", nullptr,
    "graphics as ASCII in --display and --display-ansi", Gate::Display },
  { "palette", "--palette NAME", nullptr,
    "colors of --display, --display-ansi and a .ppm dump: pepto (default, the same for every chip) or "
    "chip, from luma levels measured on the VIC chip in use, see --vic: 5 on 6569r1 and 6567r56a, 9 on "
    "later ones. 8562 takes those of 8565, 6572 those of 6569",
    Gate::Display },
  { "type", "--type TEXT", nullptr,
    "type TEXT into C64 after program start; \\n or \\r for RETURN, \\\\ for backslash", Gate::Display },
  { "expect", "--expect TEXT", nullptr,
    "exit 0 once TEXT shows on screen, checked after --type text is typed; exit 1 if -t limit, song "
    "end or Ctrl-C comes first. Case sensitive, uppercase in default charset",
    Gate::Display },

  /* Logging */
  { "log-srw", "-srw", nullptr, "SID reads and writes", Gate::Always },
  { "log-sid", "-sidr / -sidw", nullptr, "SID reads or SID writes only", Gate::Always },
  { "log-cia", "-c1rw / -c2rw", nullptr, "CIA1 / CIA2 reads and writes", Gate::Always },
  { "log-vic", "-vrw / -vrrw", nullptr, "VIC register writes / reads", Gate::Always },
  { "log-lrw", "-lrw", nullptr, "every CPU read and write", Gate::Always },
  { "log-llrw", "-llrw", nullptr, "reads that come out of a ROM", Gate::Always },
  { "log-pla", "-pla", nullptr, "banking changes", Gate::Always },
  { "log-ins", "-ins", nullptr, "every instruction", Gate::Always },
  { "log-tim", "-tim", nullptr, "the timers, once a frame", Gate::Always },
  { "log-mem", "-lmem", nullptr, "the SID registers, once a frame", Gate::Always },

  { "help", "-h,  --help", "this, -h ITEM for one item", "this, or -h ITEM for the help of one item",
    Gate::Always },
};

/* A section: option ids in print order, and a note printed under them */
struct Section {
  const char * name;
  Gate gate;
  const char * ids[40];
  const char * note;
};

const Section kSections[] = {
  { "player", Gate::Always,
    { "song", "single", "seconds", "info", "nodevice", "pal", "ntsc", "vic", "vspbug", "reu", "reuimage",
      "turbo", "turbobad", "uci", "ucidir", "uciwrite", "noroms", "sidcount", "selectsids", "songlengths", "nosonglengths", "mute", "solo", "mutesolo", "scope", "type", "expect",
      "help", nullptr },
    nullptr },
  { "output", Gate::Always,
    { "output", "wav", "nodevice", "seconds", "detach", "boardcmd", "help", nullptr }, nullptr },
  { "board", Gate::Always,
    { "output", "listboards", "boards", "hardsid", "hardsidbuffer", "readback", "forcetwo", "mirror", "forceaddr", "overhead",
      "sidcount", "selectsids", "pal", "ntsc", "seconds", "help", nullptr },
    nullptr },
  { "sound", Gate::Always,
    { "mute", "solo", "mutesolo", "stereo", "residvol", "fmvol", "quality", "rate", "pal", "ntsc",
      "trace", "seconds", "help", nullptr },
    nullptr },
  { "audio", Gate::Always,
    { "output", "wav", "rate", "quality", "stereo", "residvol", "fmvol", "seconds", "single",
      "songlengths", "nosonglengths", "pal", "ntsc", "help", nullptr },
    nullptr },
  { "nsd", Gate::Nsd,
    { "output", "nethost", "netport", "netsids", "nsdpacket", "nsdbatch", "overhead", "sidcount",
      "seconds", "help", nullptr },
    nullptr },
  { "midi", Gate::Midi,
    { "output", "listmidi", "asid", "midiin", "help", nullptr }, nullptr },
  { "display", Gate::Display,
    { "display", "displayfps", "scope", "displaydump", "displayat", "displayansi", "displayascii",
      "palette", "type", "expect", "midiin", "pal", "ntsc", "vic", "vspbug", "reu",
      "reuimage", "turbo", "turbobad", "uci", "ucidir", "uciwrite", "nodevice", "seconds", "help", nullptr },
    "keys with --display: Tab toggles player keys and C64 keyboard, "
#if defined(US_KITTY) && US_KITTY
    "g text or picture screen, "
#endif
    "i info rows (off at start), o toggle scope, d next disk, Ctrl-C quits" },
  { "disk", Gate::Always,
    { "disk", "d64file", "drive1541", "driverom", "type", "expect", "display", "pal", "ntsc", "vic", "vspbug",
      "reu", "reuimage", "turbo", "turbobad", "uci", "ucidir", "uciwrite", "help", nullptr },
    nullptr },
  { "debug", Gate::Always,
    { "trace", "log-srw", "log-sid", "log-cia", "log-vic", "log-lrw", "log-llrw", "log-pla", "log-ins",
      "log-tim", "log-mem", "nodevice", "seconds", "help", nullptr },
    "logging goes to stdout, same switches as the old player" },
};

/* Other names of an item: -h asid prints the midi section */
struct Alias { const char * name; const char * item; };
const Alias kAliases[] = { { "asid", "midi" } };

constexpr size_t kOptCount = sizeof(kOpts) / sizeof(kOpts[0]);
constexpr size_t kSectionCount = sizeof(kSections) / sizeof(kSections[0]);

const char kBasicKeys[] =
  "space pause, n/right p/left change subtune, r restart song, f fast forward, 1/2/3 toggle mute "
  "of a voice, c select sid, m toggle mono/stereo, x swap sockets, s/q/Esc/ctrl-c quit";

const Opt * find_opt(const char * id)
{
  for (size_t i = 0; i < kOptCount; i++) if (!strcmp(kOpts[i].id, id)) return &kOpts[i];
  return nullptr;
}

std::string output_modes(void)
{
  std::string s = "usbsid (default)";
  if (US_HAVE_RTMIDI) s += ", asid";
  if (US_HAVE_NETDEVICE) s += ", nsd";
  s += ", audio, wav or onboard.";
  return s;
}

std::string expand(const char * text, const char * prog)
{
  std::string in(text);
  std::string out;
  for (size_t i = 0; i < in.size();) {
    if (in.compare(i, 9, "{outputs}") == 0) { out += output_modes(); i += 9; }
    else if (in.compare(i, 6, "{prog}") == 0) { out += prog; i += 6; }
    else out += in[i++];
  }
  return out;
}

/* Greedy word wrap of text into lines of at most width columns, first line may start at col */
void wrap_into(std::string & out, const std::string & text, unsigned first_col, unsigned indent,
               unsigned width)
{
  unsigned col = first_col;
  bool at_start = true;
  size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && text[pos] == ' ') pos++;
    size_t end = text.find(' ', pos);
    if (end == std::string::npos) end = text.size();
    if (end == pos) break;
    const std::string word = text.substr(pos, end - pos);
    if (!at_start && col + 1 + word.size() > width) {
      out += '\n';
      out.append(indent, ' ');
      col = indent;
      at_start = true;
    }
    if (!at_start) { out += ' '; col++; }
    out += word;
    col += static_cast<unsigned>(word.size());
    at_start = false;
    pos = end;
  }
  out += '\n';
}

void append_opt(std::string & out, const Opt & o, bool brief, const char * prog)
{
  const std::string label = std::string("  ") + o.label;
  const std::string text = expand((brief && o.brief != nullptr) ? o.brief : o.text, prog);
  if (label.size() <= kLabelMax) {
    out += label;
    out.append(kTextCol - label.size(), ' ');
    wrap_into(out, text, kTextCol, kTextCol, kHelpWidth);
  } else {
    /* Long label on its own rows, wrapped the same way */
    out += "  ";
    wrap_into(out, label.substr(2), 2, 2, kHelpWidth);
    out.append(kTextCol, ' ');
    wrap_into(out, text, kTextCol, kTextCol, kHelpWidth);
  }
}

std::string header_line(const std::string & name)
{
  std::string up;
  for (const char c : name) up += static_cast<char>((c >= 'a' && c <= 'z') ? c - 32 : c);
  std::string line = "--[" + up + "]";
  if (line.size() < kHelpWidth) line.append(kHelpWidth - line.size(), '-');
  return line;
}

std::string separator(void) { return std::string(kHelpWidth, '-'); }

std::string section_text(const Section & s, const char * prog)
{
  std::string out = header_line(s.name) + "\n";
  for (size_t i = 0; i < 40 && s.ids[i] != nullptr; i++) {
    const Opt * o = find_opt(s.ids[i]);
    if (o != nullptr && gate_open(o->gate)) append_opt(out, *o, false, prog);
  }
  if (s.note != nullptr) {
    std::string note = "  ";
    wrap_into(note, s.note, 2, 2, kHelpWidth);
    out += note;
  }
  return out;
}

std::string item_list(void)
{
  std::string names = "all";
  for (size_t i = 0; i < kSectionCount; i++) {
    if (!gate_open(kSections[i].gate)) continue;
    names += ", ";
    names += kSections[i].name;
    for (const Alias & a : kAliases) if (!strcmp(a.item, kSections[i].name)) { names += " (or "; names += a.name; names += ")"; }
  }
  return names;
}

std::string item_hint(void)
{
  std::string out;
  const std::string head = "  -h ITEM, --help ITEM  ";
  out += head;
  std::string body = "help for one item, full name or a unique start of at least 3 letters: " + item_list();
  wrap_into(out, body, static_cast<unsigned>(head.size()), static_cast<unsigned>(head.size()), kHelpWidth);
  return out;
}

const char * const kBriefIds[] = { "output", "song", "single", "seconds", "info", "nodevice", "pal",
                                   "ntsc", "help", nullptr };

} /* namespace */

std::string cli_usage_text(const char * prog)
{
  std::string out = "USBSID-Player v" US_PLAYER_VERSION "\n";
  out += std::string("usage: ") + prog + " [options] <file.sid|file.prg|file.p00|file.d64>\n\n";
  std::string desc = "  ";
  wrap_into(desc,
            "a SID file plays; a program is loaded where it says and started the way you would start "
            "it, with RUN or with SYS",
            2, 2, kHelpWidth);
  out += desc + "\n";
  for (size_t i = 0; kBriefIds[i] != nullptr; i++) {
    const Opt * o = find_opt(kBriefIds[i]);
    if (o != nullptr && gate_open(o->gate)) append_opt(out, *o, true, prog);
  }
  out += "\n  keys while playing:\n    ";
  wrap_into(out, kBasicKeys, 4, 4, kHelpWidth);
  out += "\n" + item_hint();
  return out;
}

std::string cli_help_resolve(const std::string & arg, bool * ambiguous)
{
  if (ambiguous != nullptr) *ambiguous = false;
  /* Candidates: item names and aliases of open items, each mapped to its item */
  std::vector<std::pair<std::string, std::string>> names;
  for (const std::string & item : cli_help_items()) names.push_back({ item, item });
  for (const Alias & a : kAliases) {
    for (const std::string & item : cli_help_items()) if (item == a.item) names.push_back({ a.name, a.item });
  }
  for (const auto & n : names) if (n.first == arg) return n.second;
  std::string found;
  bool several = false;
  if (arg.size() >= 3) {
    for (const auto & n : names) {
      if (n.first.compare(0, arg.size(), arg) != 0) continue;
      if (found.empty()) found = n.second;
      else if (found != n.second) several = true;
    }
  }
  if (several) { if (ambiguous != nullptr) *ambiguous = true; return std::string(); }
  return found;
}

std::vector<std::string> cli_help_items(void)
{
  std::vector<std::string> items;
  items.push_back("all");
  for (size_t i = 0; i < kSectionCount; i++) {
    if (gate_open(kSections[i].gate)) items.push_back(kSections[i].name);
  }
  return items;
}

std::string cli_help_text(const std::string & item)
{
  std::string out;
  if (item == "all") {
    out += cli_usage_text("usplayer");
    for (size_t i = 0; i < kSectionCount; i++) {
      if (gate_open(kSections[i].gate)) out += section_text(kSections[i], "usplayer") + "\n";
    }
    out += separator() + "\n";
    return out;
  }
  for (size_t i = 0; i < kSectionCount; i++) {
    if (item == kSections[i].name && gate_open(kSections[i].gate)) {
      return section_text(kSections[i], "usplayer") + separator() + "\n";
    }
  }
  return out;
}

void cli_usage(const char * prog)
{
  const std::string text = cli_usage_text(prog);
  fwrite(text.data(), 1, text.size(), stdout);
}

int cli_help(const char * prog, const char * item)
{
  if (item == nullptr) { cli_usage(prog); return 0; }
  const std::string want(item);

  bool ambiguous = false;
  const std::string found = cli_help_resolve(want, &ambiguous);
  if (found.empty()) {
    printf("%s help option!\n", ambiguous ? "Ambiguous" : "Incorrect or unparsable");
    const std::string hint = header_line("usage") + "\n" + item_hint() + separator() + "\n";
    fwrite(hint.data(), 1, hint.size(), stdout);
    return 2;
  }

  std::string out;
  if (found == "all") {
    out = cli_usage_text(prog) + "\n";
    for (size_t i = 0; i < kSectionCount; i++) {
      if (gate_open(kSections[i].gate)) out += section_text(kSections[i], prog) + "\n";
    }
    out += separator() + "\n";
  } else {
    for (size_t i = 0; i < kSectionCount; i++) {
      if (found == kSections[i].name) out = section_text(kSections[i], prog) + separator() + "\n";
    }
  }
  fwrite(out.data(), 1, out.size(), stdout);
  return 0;
}

} /* namespace usbsid */

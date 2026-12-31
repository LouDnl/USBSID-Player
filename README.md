# USBSID-Player
USBSID-Player is a Cycle Exact Commodore64 emulating PSID/RSID & PRG tune player for command line, websites and embedding that is aimed for use with USBSID-Pico. USBSID-Pico is a RPi Pico/PicoW (RP2040) & Pico2/Pico2W (RP2350) based board for interfacing one or two MOS SID chips and/or hardware SID emulators over (WEB)USB with your computer, phone or ASID supporting player.


# Features
- Cycle exact C64 emulation (CPU, CIA1/2, VIC and up to 15 SID chips, the `multiSidConfig` limit of a v5 tune), the same core for every target below
- Plays PSID, RSID and PRG/P00 (tunes skip the boot, programs boot to BASIC and RUN/SYS themselves)
- Four output backends (`SidBackend`): a real USBSID-Pico over USB, software audio (ResidFp) via miniaudio, a WAV file or a Network SID Device server (v4/v5) over TCP
- Software audio and netdevice play up to 15 SID chips, a real board (USB, WebUSB or embedded) plays the first 4 sockets
- `--stereo` pans a multi-SID tune per the v5 panning hint (software audio and WAV only, off by default)
- Plays on a HardSID 4U (up to 4 SIDs) or HardSID UPlay (1 SID) over USB, see [HardSID 4U and UPlay](#hardsid-4u-and-uplay)
- FM/OPL playback via Nuked-OPL3-fast for tunes that use the FM/OPL chip of a board
- Netdevice sends the same requests to a USBSID-Pico and to software servers (sid-device, JSidplay2): batches from half a frame up to 45000 cycles (`-nb` raises ceiling) that grow with the measured round trip of the link, idle time on the following write or as `TRY_DELAY` once it fills a batch, chip count, position, model and clock set at the start of a tune
- Netdevice sends FM OPL as NSD v5 `TRY_WRITE_EX` writes to `$DF40` (address) and `$DF50` (data), `TRY_SET_FM_OPL` enables/disables FM OPL on the server
- HVSC Songlengths support, a tune stops when the song ends (a v5 tune uses its embedded song length table when the database has no entry)
- Muting and solo by chip and voice, subtune switching, PAL/NTSC forcing and a `--trace` mode that records SID register events to a file
- Logging switches per subsystem (SID/CIA/VIC/CPU reads and writes, banking, instructions, timers) like the old player
- Embeds into the USBSID-Pico firmware (`ONBOARD_EMULATOR=1`, RP2040 and RP2350, needs `-O3`), a drop in replacement for the old player
- Compiles to WebAssembly for the browser, drives a board over WebUSB (cycle exact) or ASID over Web MIDI (a snapshot per frame), the AudioWorklet worker keeps playing in a background tab

# Download & Installation
The latest release version and development snapshots are available on the [Releases](https://github.com/LouDnl/USBSID-Player/releases) page.  
You can also find the latest release version from my [CSDB](https://csdb.dk/scener/?id=41623) scener profile.

| Download | Platforms | Holds |
|---|---|---|
| `usbsid-<platform>` | `linux-x86_64`, `macos-arm64`, `macos-x86_64`, `windows-x86_64` | command line player `usplayer`, with C64 text screen (`--display`) and `--scope` |
| `usbsid-web` | browser | WebAssembly player and its JavaScript |

- **Linux**: built on Ubuntu 24.04, needs glibc 2.38 or newer, `libusb-1.0` and `libasound2`.
- **macOS**: needs libusb, `brew install libusb`
- **Windows**: unzip and run, keep any DLL beside the program

Full manual: [USBSID-Player manual](https://github.com/LouDnl/USBSID-Pico/blob/master/doc/USBSID-Player-manual.adoc) ([PDF](https://github.com/LouDnl/USBSID-Pico/blob/master/doc/USBSID-Player-manual.pdf)).

# Usage
Output `nsd` and `--net-*` options are available on Linux, macOS and Windows.
```shell
usage: usplayer [options] <file.sid|file.prg|file.p00>

  a SID file plays; a program is loaded where it says and started the
  way you would start it, with RUN or with SYS

  -s,  --song N     start at subtune N (default: the tune's own), plays on
                    into the following songs unless --single
  -1,  --single     play only this song, stop when it ends
  -t,  --seconds N  stop after N seconds (default: play until ctrl-c)
  -i,  --info       print what the file says and exit
  -n,  --no-device  run without hardware, useful for checking a tune
  --no-roms         run on the stub KERNAL, without BASIC and character
                    ROM, the way a build without ROMs does
  --detach          with --output=onboard: send, start and exit, the
                    tune keeps playing on the board
  --board-stop, --board-pause,
  --board-next, --board-prev
                    send that command to the board's own player and
                    exit, no file needed

  sound:
  -o,  --output M   usbsid (default), asid, nsd, audio, wav or onboard.
                    usplayer falls back to audio when no board is found.
                    onboard uploads the tune to the board's own player
                    (_em firmware, one board, file or - for stdin, at
                    most 65535 bytes) and follows it with the same
                    keys; --boards takes one serial or index there, and
                    -T -S -ms -ss -fa -w are refused
  -lb, --list-boards
                    list every attached board's serial number and exit
  -b,  --boards SPEC
                    open these boards for --output=usbsid instead of
                    the one the driver picks, in this order (board 1
                    is the first, etc.). SPEC is a comma separated list
                    of serial numbers from --list-boards, for example
                    AB12,CD34 opens AB12 as board 1 and CD34 as board 2
                    regardless of USB-connect order, and leaves any
                    other attached board untouched. The tune's SIDs are
                    spread across every opened board's SIDs, board 1's
                    first. (default: one board, the first in USB
                    bus/port order)
  --boards hardsid:4u[:SOCKETS], hardsid:uplay[:SOCKET]
                    play on a HardSID. 4U: all four sockets or the
                    listed ones, hardsid:4u:2,3 plays SID 1 on socket 2
                    and SID 2 on socket 3. UPlay: one SID, socket 1 or
                    the given one. Name USBSID-Pico serial numbers too
                    to use both, their SIDs come first. No -rr. A
                    silent HardSID needs its power switched off and on
  --hardsid-buffer MS
                    sound of a HardSID comes this much later, 20 to 500
                    (default 60). Raise it when playback has gaps
  -lm, --list-midi  list every available midi output device
  -a,  --asid N     Midi supporting ASID port to use for --output=asid
                    (default is 0)
  -nh, --net-host H Network SID Device server to connect to for
                    --output=nsd (default 127.0.0.1)
  -np, --net-port P its TCP port (default 6581)
  -ns, --net-sids N SIDs to tell it about (default: the tune's own count)
  -nk, --nsd-packet BYTES  largest TRY_WRITE/_EX payload, 1020-16384 (default
                    1020). Above 1024 needs server accepting it, Pico W
                    takes 1024 at most. sid-device likely fails above
                    4092 (untested)
  -nb, --nsd-batch CYCLES  batch time ceiling, 4096-200000 (default 45000);
                    server answers BUSY past own queue limit;
                    raised value adds fast attack on slow replies
  -w,  --wav FILE   write a WAV instead of playing, implies --output=wav.
                    A tune with more songs records from the start song
                    through the last, use -1/--single (or -t) for one
                    song. With -nsl and no -t the WAV never ends
  -ra, --rate N     sample rate for audio and wav (default 44100). A device
                    may impose its own, which is then what is used
  -q,  --quality Q  fast (linear) or good (sinc, default)
  -st, --stereo     pan multi-SID tunes per the v5 file's own hint
                    (--output=audio/wav only; off by default, one channel)
  -rv, --resid-volume N
                    reSIDfp (SID) output level, percent, 0 and up
                    (--output=audio/wav only; default 100)
  -fv, --fmopl-volume N
                    FM/OPL output level, percent, 0 and up (same
                    scope; default 100)
  -T,  --trace FILE write every SID register event to FILE, laid out like
                    -srw (chip, C64 address, register:value, [C] cycle
                    delta) plus the running cycle total and the play
                    time MM:SS.mmm. Records what is played, also works
                    with a board and with --wav; add -n for a silent
                    run that only records
  -m,  --mute SPEC  silence voices (gate/sustain forced off; everything
                    else for that voice still reaches the backend). SPEC
                    is a comma separated list of CHIP:VOICE or CHIP for
                    all three, chips and voices counting from 1, for
                    example 1:3 or 2 or 1:1,1:2
  -S,  --solo SPEC  the other way round, and harder: only SPEC's writes
                    reach the backend, everything else is dropped before
                    it gets there (and before -srw sees it), not just
                    silenced. --solo 1:2 --wav v2.wav records voice two
                    on its own with no other chip/voice traffic
  -ms, --mute-solo SPEC
                    the old --solo: silence everything except SPEC
                    the soft way, same as --mute. Kept under its own name
                    for anyone relying on that behavior specifically
  -P,  --pal        force PAL timing
  -N,  --ntsc       force NTSC timing
  --vic MODEL       VIC chip: 6569 (default for PAL), 6569r1, 6569r5,
                    8565, 6572 (PAL-N), 6567 (default for NTSC), 6567r56a
                    or 8562. Forces its video standard like -P or -N,
                    refused with the other one. A SID file that asks for
                    another standard plays on its default chip
                    Web player has same choice, see docs/API_WEB.md
  --vsp-bug[=SEED]  play on a C64 with the VSP bug: a VSP (DMA delay) may
                    corrupt RAM at addresses ending in 7 or f. Off by
                    default. SEED picks the damage and repeats it,
                    default 1
  --reu SIZE        RAM expansion unit: 128, 256, 512 (KB), 1m, 2m, 4m, 8m
                    or 16m. Off by default. Registers sit at $DF00-$DF17
                    without the mirrors above, where FM/OPL and more SIDs
                    go: a SID at $DF00 hides it
  --reu-image FILE  start with FILE in the memory of --reu, at most its
                    size. The file is never written
  --turbo MODE      CPU turbo of an Ultimate 64, I/O stays at 1 MHz. A speed (1,
                    2, 3, 4, 6, 8, 10, 12, 14, 16, 20, 24, 32, 40, 48 or 64 MHz)
                    is fixed. regs lets a program set it in $D031, bit as well
                    while bit 0 of $D030 is set. regs:MHZ and bit:MHZ give the
                    speed to start with, default 1 for regs, 64 for bit. Off by
                    default
  --turbo-no-badlines
                    with --turbo: bad lines and sprites hold I/O accesses only,
                    not the CPU
  --uci             Ultimate Command Interface at $DF1C-$DF1F: DOS and control
                    commands, no network. Off by default, a SID at $DF00 hides
                    it. Without --uci-dir a program has no access to files
  --uci-dir DIR     with --uci: let a program read files and folders inside DIR,
                    never outside it. Links and hidden files are left out
  --uci-write       with --uci-dir: let a program create, change, rename and
                    delete files in DIR too. Use a folder made for it
  --display         live C64 text screen, Tab gives the keyboard to the C64.
                    All its options: -h display
  --palette NAME    colors of --display, --display-ansi and a .ppm dump:
                    pepto (default, the same for every chip) or chip, from
                    luma levels measured on the VIC chip in use

  hardware:
  -rr               read the SID back from the chip, not the mirror
  -f                force playback into socket two, multi SID
                    tunes swap sockets one and two
  --mirror          also play socket one on socket two (--output=usbsid,
                    one board, each socket holds at least as many SIDs as
                    tune uses; not with -fa or -ss; FM/OPL not mirrored)
                    Doubles SID writes: play speed of write heavy tunes
                    such as HBFS and justinblue varies, likely slow
  -fa XX            force everything to physical base $XX (hex)
  -sc, --sid-count N
                    SIDs a PRG/P00 uses, 1 to 15, at $D400 + n*$20
                    (default: one on the board, two for audio and nsd).
                    A SID file brings its own count: refused for one
  -ss, --select-sids SPEC
                    play only these of the tune's SIDs, on the
                    board's sockets in the order given. SPEC is a comma
                    separated list of tune SID numbers counting from 1,
                    each optionally followed by :SLOT to name the exact
                    socket it lands on, also counting from 1. For
                    example 3,4,5 puts the tune's 3rd SID on the board's
                    first socket, its 4th on the second, and its 5th on
                    the third; 3:1,5:4 instead puts the 3rd SID on the
                    first socket and the 5th on the fourth, leaving the
                    second and third empty. A bare entry claims the
                    lowest socket no :SLOT entry already claimed. At
                    most 4 sockets are used on one board, or every
                    SID of the boards --boards opened. fm or fm:SLOT
                    puts the tune's FM/OPL on that socket, only when
                    it is the board's configured FM/OPL; with SPEC
                    given, an FM/OPL not named this way is not played
                    (--output=usbsid only; default: the tune's first N
                    SIDs on the first N sockets, in order)
  -oh, --overhead N Cycles one USBSID-Pico hardware access costs, taken
                    off every delay by the player (default 1). Meant for
                    hardware only: audio and wav always use 0, software
                    NSD servers need 0. --output=nsd defaults to 0:
                    firmware 0.9.1 and newer takes that cycle off itself,
                    pass 1 for older firmware
  -sl, --songlengths F
                    HVSC Songlengths database, to stop when the song
                    ends. F is used as given. Without -sl searched
                    in order: $SONGLENGTHS, HVSC tree of $HVSCROOT,
                    $HVSC_BASE, $HVSC or $HVSC_ROOT, home directory,
                    common HVSC locations of OS, $HVSCDB
  -nsl, --no-songlengths
                    ignore it even when one is found

  logging, to stdout, same switches as old player:
  -srw              SID reads and writes
  -sidr / -sidw     SID reads or SID writes only
  -c1rw / -c2rw     CIA1 / CIA2 reads and writes
  -vrw / -vrrw      VIC register writes / reads
  -lrw              every CPU read and write
  -llrw             reads that come out of a ROM
  -pla              banking changes
  -ins              every instruction
  -tim              the timers, once a frame
  -lmem             the SID registers, once a frame

  -h, --help        this
```

## Keys
While tune plays and stdin is terminal, single key presses work without Enter (lowercase). Available keys are printed at start. Without terminal, keys are off and ctrl-c stops playback. Windows builds always read keys.

| Key | Action | Normal player | `--output=onboard` |
|---|---|---|---|
| space | pause or resume | yes | yes |
| n or right arrow | following subtune (wraps) | yes | yes |
| p or left arrow | previous subtune (wraps) | yes | yes |
| r | restart song | yes | yes |
| f | toggle fast forward | yes | yes |
| 1 2 3 | toggle mute of that voice on selected SID | yes | yes |
| c | select SID addressed by voice keys (cycles chips) | yes | yes |
| m | toggle mono/stereo, prints `audio    : stereo`, `mono`, `switch locked` or `switch unavailable` | `--output=usbsid`, board of PCB v1.3 or newer | no |
| x | swap sockets live (toggles `-f` mapping), prints `socket   : two` or `one` | `--output=usbsid`, SID in socket two of first board, not with `-fa` or active `--mirror`, ignored while paused or fast forwarding | no |
| s, q, Esc, ctrl-c | quit | yes | yes |

Keys m and x are listed at start only when they apply. Other output modes (audio, wav, nsd, asid) have normal player keys without m and x.

## C64 screen and voice scope
`--display` shows a live C64 text screen in your terminal, in color, for SID tunes and programs. `--scope` draws a wave per voice, FM/OPL and volume. Both work with every output except `--output=onboard`, `--scope` needs an output and refuses `-n`.
```shell
usplayer --display program.prg              # C64 screen
usplayer --scope tune.sid                   # scope beside normal output, from 126 columns
usplayer --display --scope tune.sid         # both, scope beside or below screen
usplayer --display --type 'LIST 20\n' program.prg
```

`--display --scope` with a tune for four SIDs, rows are chip and voice:

![C64 screen with voice scope of a four SID tune](assets/images/usplayer-display-scope.gif)

`--display` with a BASIC program, info rows switched on with `i`:

![C64 screen of a BASIC program with info rows](assets/images/usplayer-display.png)

`--scope` without `--display`:

![Voice scope beside normal output](assets/images/usplayer-scope.png)

| Key | Action |
|---|---|
| Tab | give keyboard to C64 or back to player, `--display` only |
| i | show or hide info rows, `--display` only |
| o | show or hide scope |

Characters of a C64 become text and block symbols, bitmap graphics and sprites are not shown. All options: `usplayer -h display`.

## HardSID 4U and UPlay
`usplayer` opens a HardSID only when `--boards` names it, `--list-boards` shows attached ones.

| `--boards` | Plays on |
|---|---|
| `hardsid:4u` | HardSID 4U, sockets 1 to 4 |
| `hardsid:4u:2,3` | HardSID 4U, tune SID 1 on socket 2 and SID 2 on socket 3 |
| `hardsid:uplay` | HardSID UPlay, socket 1 |
| `hardsid:uplay:2` | HardSID UPlay, socket 2 |

- A 4U cannot report empty sockets, name the ones that hold a SID.
- Sound comes 60 ms late, `--hardsid-buffer MS` sets this from 20 to 500. Raise it when playback has gaps.
- The SIDs run at 1 MHz. Tempo and pitch are corrected, envelopes are 1.5 percent fast for PAL and 2.2 percent slow for NTSC tunes.
- `-rr` and `--output=onboard` do not work on a HardSID.
- Stays silent: switch its power off and on.
- Tested on Linux. macOS and Windows builds have it too, not tried on a device yet.
- Linux needs a udev rule for USB ids `6581:8580` (4U) and `6581:8581` (UPlay), see [HARDSID.md](https://github.com/LouDnl/USBSID-Pico-driver/blob/master/docs/HARDSID.md#linux) of the driver.

## Onboard player
`--output=onboard` does not emulate anything on the host. It uploads the tune to the player that runs on the board itself (firmware built with `ONBOARD_EMULATOR=1`, the `_em` builds) and follows it: the play time is polled from the board, the same keys work (pause, subtune, restart, fast forward, voice mute) and the song ends by the Songlengths database like the normal player. `--detach` sends, starts and exits, the tune keeps playing. The `--board-stop`, `--board-pause`, `--board-next` and `--board-prev` options need no file. `-` as the file reads the tune from stdin. `-s`, `-1`, `-t`, `-f`, `-m`, `-b` (exactly one board, serial or index from `--list-boards`), `-sl` and `-nsl` apply, `-T -S -ms -ss -fa -w` are refused.
```shell
usplayer -o onboard tune.sid
usplayer -o onboard -s 2 -t 90 -b AB12 tune.sid
usplayer -o onboard --detach tune.sid
usplayer --board-stop
curl -sS https://example.org/tune.sid | usplayer -o onboard -
```


## RAM expansion unit
`--reu SIZE` fits an REU (MOS 8726 REC) for PRG, P00, D64 and SID files. It is off by default and part of desktop builds only, firmware and web builds have none.
```bash
./usplayer --reu 512 program.prg
./usplayer --reu 16m --reu-image content.reu program.d64
```
- Registers sit at `$DF00`-`$DF17`, like the REU of an Ultimate 64. A real one repeats them every 32 bytes up to `$DFFF`: FM/OPL (`$DF40`-`$DF7F`), more SIDs and other cartridges go there. `$DF18`-`$DFFF` reads as without REU.
- A SID of the tune at `$DF00` wins, REU is out of reach then and the player says it.
- Transfers take a cycle per byte, two for a swap, and wait for bad lines and sprites. Timing follows x64sc of VICE.
- 256 KB leaves upper half of its 512 KB empty, larger sizes count addresses inside a 512 KB block, as real units do.
- `--reu-image` is read once at start. Every song or program starts with that content, the file is never written.

## CPU turbo
`--turbo MODE` runs the CPU at 1 to 64 MHz like an Ultimate 64 does. It is off by default and part of desktop builds only, firmware and web builds have none.
```bash
./usplayer --turbo 20 program.prg       # fixed speed, a program cannot change it
./usplayer --turbo regs program.prg     # 1 MHz until a program writes $D031
./usplayer --turbo bit:48 program.prg   # 48 MHz while bit 0 of $D030 is set
```
- Speeds are those of an Ultimate 64 Elite-II: 1, 2, 3, 4, 6, 8, 10, 12, 14, 16, 20, 24, 32, 40, 48 and 64 clocks per C64 cycle.
- `$D031` holds the index of a speed in that list (0 to 15) in bits 0-3, a set bit 7 switches bad line timing off. An Ultimate 64 with 48 MHz has another list: index 15 is 48 MHz there.
- `$D030` works with `--turbo bit` only: bit 0 clear is 1 MHz with bad lines, set is the speed of `$D031`.
- A write to `$D07B` sets 20 MHz, one to `$D07A` 1 MHz, like a SuperCPU. Its detection register `$D0BC` is not there.
- Without registers (`--turbo` with a speed, or no turbo) these addresses read `$FF` as on a C64.
- RAM and ROM run at full speed. An access to `$D000`-`$DFFF` starts with a C64 cycle and takes all of it, color RAM included: a SID gets one write per cycle at most. VIC, CIAs, SID, REU and drive keep their clock.
- Bad lines and sprites halt the CPU as on a C64. `--turbo-no-badlines` lets it run on, only I/O waits.
- A KERNAL boot and the setup of a tune run at 1 MHz, turbo starts with RUN or init of a tune.
- Timing loops of a program run faster too. Loading from `--drive-1541` needs 1 MHz while KERNAL talks to it: start with `regs` or `bit`. Virtual drive of `--disk` loads at any speed.
- 64 MHz takes up to a third of a processor core of a desktop PC, on top of sound and picture.

## Ultimate Command Interface
`--uci` adds the command interface (UCI) of an Ultimate II+ or Ultimate 64 for programs written for one. It is off by default and part of desktop builds only, firmware and web builds have none.
```bash
./usplayer --uci program.prg                                  # no access to files
./usplayer --uci --uci-dir c64files program.prg               # may read files in c64files
./usplayer --uci --uci-dir c64files --uci-write program.prg   # may write and delete there too
```
**File access:** with `--uci-dir` a C64 program reads files on this computer, with `--uci-write` it changes and deletes them without asking. Use a folder made for this, with copies of what a program needs, never a home folder.
- A program sees that folder as root of its disk and cannot leave it: `..` stops at the top, links, devices and pipes are refused, and names with a drive letter, stream or device name in them too. Names with a dot in front do not show up.
- Without `--uci-write` every command that writes is refused, most with `WRITE PROTECTED`. With it, a folder with contents cannot be deleted, a file with a second hard link cannot be written, a file grows to 64 MB at most and one run writes 512 MB at most.
- Clock of the computer can be read, never set.

What a program finds:
- Registers sit at `$DF1C`-`$DF1F`, together with a REU at `$DF00`-`$DF17`. A SID of the tune at `$DF00` wins, the interface is out of reach then and the player says it.
- Targets 1 and 2 are Ultimate DOS: files, folders, copy, rename, time, echo, load and save of REU memory with `--reu`. Commands for mounting disks and for RAM disks answer `99,FUNCTION NOT IMPLEMENTED`, use `--disk` for a disk.
- Target 4 is control: identify, hardware info, load and save of all REU memory by file name. Freeze, reboot and other commands answer `21,UNKNOWN COMMAND`.
- Network, SoftIEC, HTTP and USBSID targets answer like on an Ultimate without them (`NO TARGET`), nothing goes to a network.
- File work runs beside emulation: while a slow disk or network share takes its time a program sees a busy interface, sound goes on. A command ends with `I/O TIMEOUT` after 5 seconds.

# How to

## Build the command line player
Linux example.
```bash
sudo apt install libusb-1.0-0-dev libudev-dev libasound2-dev

git clone https://github.com/LouDnl/USBSID-Player && \
  git clone https://github.com/LouDnl/USBSID-Pico-driver USBSID-Player/lib/driver

cd USBSID-Player

cmake -S . -B build_cli \
  -DDESKTOP=1 -DEMBEDDED=0 -DWEB=0 -DREQUIRE_AUDIO=1 && \
	cmake --build build_cli --parallel $(nproc) && \
  cp build_cli/usplayer .
```
## Usage examples for the command line player
Linux example.
```bash
./usplayer --song 1 tune.sid          # play from a subtune
./usplayer --output wav --wav out.wav tune.sid
./usplayer -s 2 -1 -w song2.wav tune.sid  # record subtune 2 only
./usplayer --output nsd --net-host 192.168.1.42 tune.sid  # play over a Network SID Device server
./usplayer --output nsd --net-host 192.168.1.42 --overhead 1 tune.sid  # USBSID-Pico firmware older than 0.9.1
./usplayer --mirror tune.sid          # play on both sockets of one board
./usplayer --boards hardsid:4u:2,3 tune.sid  # HardSID 4U, sockets 2 and 3
./usplayer -i tune.sid                # print the tune's own info and exit
./usplayer -h                         # the full option list
```
Needs `libusb-1.0` + `libusb-1.0-0-dev` and on Linux `libudev` + `libudev-dev` for USB access, found via `pkg-config`. `-dev` is for building, the other for running.

Output `asid` uses [RtMidi](https://github.com/thestk/rtmidi), vendored in `lib/rtmidi`. Linux desktop builds need ALSA development files (`libasound2-dev`, found via `pkg-config`), configure fails without them. Running such build needs `libasound2`.

## Build the WebAssembly player
Linux example.  
Needs the Emscripten SDK (built and tested with emcc 4.0.12):
```bash
source /path/to/emsdk/emsdk_env.sh

git clone https://github.com/LouDnl/USBSID-Player

cd USBSID-Player

emcmake cmake -S . -B build_web -DWEB=1 && \
	cmake --build build_web --parallel $(nproc)

cd web

python3 -m http.server 8000
# http://localhost:8000/web/demo.html
```
WebUSB and Web MIDI need a secure context (`https://` or `http://localhost`), see [docs/API_WEB.md](docs/API_WEB.md) for the JavaScript API, the transports and how to embed the player in another page.

## Embed into the firmware
The firmware pulls this repository in via `cmake/usbsid-player.cmake` and builds with `ONBOARD_EMULATOR=1`. Use the API with `#include <usplayer.h>`:
```c
load_sidtune(sidfile, sidfile_size, tuneno);
init_sidplayer();
start_sidplayer(false);
while (usplayer_playing()) loop_sidplayer();   /* one frame per call */
stop_sidplayer();
```
See [docs/API_EMBEDDED.md](docs/API_EMBEDDED.md) for the full API.

## Run the test suite
The suite is part of the command line build (`BUILD_TESTS` defaults to 1), use the same build directory:
```bash
cmake -S . -B build_cli \
  -DDESKTOP=1 -DEMBEDDED=0 -DWEB=0 -DBUILD_TESTS=1 && \
	cmake --build build_cli --target usplayer-test --parallel $(nproc) && \
  ./build_cli/usplayer-test
```
Every component has a `test_<name>` executable registered with CTest, run them all with `ctest --test-dir build_cli` after a full `cmake --build build_cli`.

The `asid` suite (`tests/test_asid.cpp`, run with `ctest -R asid` or `./build.sh test` for all) checks the ASID SysEx messages against stub RtMidi symbols, no MIDI port needed. It is built when RtMidi is available, else it reports `[SKIP]`.

## Build the command line player with ymfm
Uses [ymfm](https://github.com/aaronsgiles/ymfm) as FM/OPL engine. Command line player only (CMake refuses `FM_YMFM=1` with `WEB=1` or `EMBEDDED=1`), `EXECUTABLE` names the binary, the regular `usplayer` stays untouched:
```bash
cmake -S . -B build_ymfm \
  -DDESKTOP=1 -DEMBEDDED=0 -DWEB=0 -DREQUIRE_AUDIO=1 \
  -DFM_YMFM=1 -DEXECUTABLE=usplayer-ymfm && \
	cmake --build build_ymfm --parallel $(nproc) && \
  cp build_ymfm/usplayer-ymfm .
```


# USBSID-Player is currently used/implemented in
Embedded player:  
- [USBSID-Pico firmware](https://github.com/LouDnl/USBSID-Pico) ~ `_em` builds, Pico and Pico2 based boards  

Web player:  
- [USBSID-Pico Web configtool](https://usbsid.nl/)
- [HippoPlayer](https://hippoplayer.se) ~ a webbased Amiga emulator
- [Deepsid](https://deepsid.chordian.net)  

CLI player:  
- [USBSID-Configtool](https://github.com/LouDnl/USBSID-Configtool) ~ in active development


# Libraries used for non USBSID audio play (CLI & Web)
- [ResidFp](https://github.com/libsidplayfp/libresidfp)
- [miniaudio](https://github.com/mackron/miniaudio)
- [Nuked-OPL3-fast](https://github.com/tgies/Nuked-OPL3-fast), a bit-exact fork of [Nuked-OPL3](https://github.com/nukeykt/Nuked-OPL3)
- [ymfm](https://github.com/aaronsgiles/ymfm), optional FM/OPL engine for the `cli-ymfm` build (CLI only)


# License
USBSID-Player is licensed under the GNU General Public License, version 2 or (at your
option) any later version (`GPL-2.0-or-later`), see [LICENSE](LICENSE). Vendored libraries in
`lib/` keep their own licences.


# Disclaimer
The workings of this player are heavily inspired by and based upon the following fantastic projects:
- [SidBerry](https://github.com/LouDnl/SidBerry_usbsid) (USBSID version)
  * Original by [gianlucag](https://github.com/gianlucag)
  * USBSID version by [LouDnl](https://github.com/LouDnl)
- [emudore-embedded](https://github.com/LouDnl/emudore_usbsid) (USBSID version)
  * Original by [marioballano](https://github.com/marioballano)
  * USBSID version by [LouDnl](https://github.com/LouDnl)
- [Vice](https://github.com/VICE-Team/svn-mirror) by [VICE-Team](https://github.com/VICE-Team)
- [libsidplayfp](https://github.com/libsidplayfp/libsidplayfp)
  * Maintained by [drfiemost](https://github.com/drfiemost)
- [Jsidplay2](https://sourceforge.net/projects/jsidplay2/)
  * Maintained by [kenchis](https://haendel.ddns.net:8443/)
- [Denise](https://sourceforge.net/projects/deniseemu/) by [piciji](https://sourceforge.net/u/piciji/profile/)
- [WebSID](https://bitbucket.org/wothke/websid/src/master/) by [wothke](https://www.wothke.ch/)
- And many more!!

# Changelog
Please refer to the [releases page](https://github.com/LouDnl/USBSID-Player/releases) for more information on version changes

#### Version: Unreleased
* Fix wording of source comments
* Fix UCI file names on a case insensitive disk (macOS): a program gets the name as the disk has it, not as it was typed
* Add `--display`, `--type`, `--expect`, `--display-dump` and `--midi-in` to every download of `usplayer`: C64 text screen on Linux, macOS and Windows (`C64_DISPLAY`, on by default)
* Add CMake option `KITTY` for the VIC picture of `--display` through kitty graphics, off by default: Linux only, builds `uspdisplay`
* Fix build of the tests with clang (macOS) without `C64_DISPLAY`
* Remove half block and braille picture modes of `--display` in the command line player: picture needs kitty graphics, key `v` and `--display-pixels` are gone
* Fix notes that keep sounding over ASID when the command line player pauses or fast forwards, FM/OPL too
* Keep muted voices and SIDs muted after a pause or seek on a board, a network device and software audio
* Add a memory viewer and debugger to Session in desktop builds, for a program that uses it: read and write memory and registers, breakpoints, steps, 6502 disassembler
* Add the Ultimate Command Interface (UCI, `$DF1C`-`$DF1F`) with DOS and control commands to desktop builds: `--uci`, `--uci-dir DIR`, `--uci-write` and options in Session, off by default, file access inside one chosen folder only
* Add a CPU turbo of 1 to 64 MHz with the registers of an Ultimate 64 (`$D030`, `$D031`) to desktop builds: `--turbo MODE`, `--turbo-no-badlines` and an option in Session, off by default
* Add a cycle exact RAM expansion unit (REU, 128 KB to 16 MB) to desktop builds: `--reu SIZE`, `--reu-image FILE` and options in Session, off by default
* Render reSIDfp on several processor cores for tunes with 3 or more SIDs in desktop builds, same output (`US_SOFTSID_THREADS`)
* Fix a possible crash with software audio when song or output changes: the closing device could read freed memory
* Add a switch to the scope tee that keeps a tap from starting its synthesis, for a program that shows a scope and records other sound
* Add CMake library `usplayerhost` (Session with every desktop output) for a player in another project
* Add missing license texts to release downloads: Nuked OPL3, USB driver, on Windows libusb and winpthread
* Add a tap to Session for every emulated frame and software audio sample, for a recorder
* Fix sound of the scope copy beside board and network output running idle time twice
* Fix a program playing on the SID layout of the tune before it in web and embedded player
* Fix start mode of an RSID holding a BASIC program, reported as started by the driver
* Add D64 disks to Session: named or first program, KERNAL level or emulated 1541 drive, insert while playing, for a player with a window
* Fix `usplayer` crash of `-lm`, `--midi-in` and `--output asid` on Linux without a MIDI system
* Add ASID output to Session: MIDI port chosen by name, silent on pause, stop, seek and song end, playback ends when the port vanishes
* Add a volume setting that applies while a song plays to the audio session sink
* Fix a mute or option change getting lost in Session when playback stops or loads before it was taken
* End playback in Session when the board gets unplugged
* Fix a paused program breaking after resume in Session: a pause holds the engine and types no RUN/STOP
* Add C64 picture, keyboard, both joysticks, RESTORE, typed text and VIC chip choice to Session, for a player with a window
* Fix a program loaded after a SID tune keeping title, author, song count and chip list of that tune
* Fix ASID output reporting NTSC to the receiver with `--vic 6572` (PAL-N)
* Add VIC chip choice to the web player: `setVicChip()` and a select in `demo.html`, default stays as each tune asks
* Add `--palette chip` to the command line player: colors from measured luma levels per VIC chip, Pepto stays default
* Fix VIC multicolor sprites that halt at their pointer access on 8565 and 8562: held pixel pair takes a bit of the pointer
* Add `--vsp-bug` to the command line player: a VSP may corrupt RAM at addresses ending in 7 or f, off by default
* Add `--vic` to choose a VIC chip in the command line player: 6569, 6569r1, 6569r5, 8565, 6572, 6567, 6567r56a or 8562
* Add VIC chip models 8565, 8562, 6569R1 and 6569R5: color writes with grey dots, mode changes, light pen and idle fetches differ
* Fix reads of open I/O addresses and color RAM bits 4-7: give the byte VIC fetches in that cycle, embedded builds keep an approximation
* Fix VIC raster interrupt firing again when its compare value moves along with the counter, light pen edge at frame start
* Fix VIC mode changes inside a line: fetch address after leaving bitmap mode, first pixel of a cleared mode bit on PAL
* Draw VIC sprite register changes inside a line: colors, priority, expansion, multicolor, X position; hold collision registers clear after a read
* Fix VIC sprite DMA: both check cycles, row counters with stretch and crunch, stolen cycles on NTSC, sprites past the right border
* Add VIC light pen latch, fix opened border graphics and cycle position of memory reads, colors and modes in the picture
* Fix VIC bad line and display state logic for DMA delay, FLD, line crunch and display enable edges
* Fix VIC sprite collisions needing the picture view in the command line player
* Fix VIC raster compare writes, read only and unused register bits, sprite priority and invalid modes
* Fix onboard Session test failing on coarse Windows sleep timing
* Add Session output that plays on the USBSID-Pico onboard player
* Add SID count of a PRG/P00 to the embedded player API
* Add `i` key to show info rows in `--display`, hidden at start
* Draw the picture by default with `--display` on kitty graphics terminals
* Android: PRG/P00 SID count, addresses and clock options in Session
* Add shared memory transfer of the kitty picture in `--display-pixels=kitty`, inline base64 over SSH or with `USBSID_KITTY_SHM=0`
* Fix black VIC picture in demos that keep top and bottom border open over every frame
* Fix the scope staying flat with `-f`, `-fa` and the `x` key
* Fix key notes of `m`, `x`, `o` and `d` adding a line under `--scope`
* Fix `m` key to report a locked audio switch only when the lock flag is set
* Fix `-rr` to open the board unthreaded, reads work for in-band config of `usbsidcfg.prg`
* Split the command line help into a short default view and one section per item
* Add D64 disk images to the command line player
* Add a VIC picture renderer to the command line player
* Add `--scope` voice scope to the command line player, with or without `--display`
* Add `--sid-count` to set the SID count of a PRG or P00 in the command line player
* Add C64_DISPLAY build option for the command line player
* Add C64 screen view and host MIDI input to the command line player
* Add uploaded program support to the embedded C64 app runner
* Add SID model choice to audio session sink
* Fix use after free when session output changes
* Fix stale source comments
* Fix embedding text in player docs
* Vendor RtMidi 6.0.0 for ASID output that I forgot for 1.5.0
* Add `--mirror` to copy socket one writes to socket two
* Fix netdevice option issues and document server limits
* Swap sockets with -f and add live mono/stereo and swap keys
* Add packet size and batch ceiling options to netdevice backend
* Use one request profile for every Network SID Device server 
* Update the netdevice tests for the single request profile
* Document the Network SID Device request profile and --overhead
* Add SID SYNTH as second embedded C64 Midi application

#### Version: 1.5.0
* Rename CLI player binary usbsid to usplayer
* Rewrite virtual Voice3 (thanks @WilfredC64)
* Add ASID backend for CLI player
* Add onboard embedded player to the CLI outputs (send_sid)
* Add Windows and macOS support for the NSD output
* Add missing record single subtune option to CLI player
* Add r key to restart (sub)tune and show wall clock elapsed time on lagging outputs in CLI player
* Add config requests and port sharing to the Web Serial transport
* Add gated driver ring size override for CLI testing
* Add identification of backend used to redirect reads for voice 3
* Add per voice oscilloscope tap to software audio (reSIDfp)
* Add playing without the Commodore ROMs (stub KERNAL, EMBED_ROMS=0, --no-roms)
* Add reSIDfp patch for a settled ExternalFilter start
* Add src/host/session.h playback session on an engine thread
* Add stereo and filter control to software audio in the web player
* Add usp_audio_pan and usp_audio_set_filter exports
* Add usp_audio_scope, _scope_voices and _scope_take exports
* Add usp_audio_set_speed() and usp_audio_speed() exports
* Add usp_audio_set_stereo, _channels and _set_panning exports
* Add usp_read_memory_block() export
* Add usplayer_set_roms() and usplayer_needs_roms() to the embedded API
* Add video standard to timing() and reset the driver address on load
* Add web/usplayer-scope.js for per voice oscilloscopes
* Add ASID unit tests (tests/test_asid.cpp)
* Correct keybinding help in CLI player
* Force FM/OPL and SID to 100% volume in CLI player on audio output
* Compile reSIDfp from a patched copy in the build tree (see patches/residfp)
* Change license to GPL-2.0-or-later (was GPL-2.0-only)
* Defer driver volume write to bus, waits until first actual SID write
* Link libstdc++, libgcc, winpthread and libusb statically on MinGW (fixes silent 0xC0000135 start)
* Map the unclaimed FM OPL park to ring registers $80 and $90
* Move scope, panning and filter handling to web/usplayer-softaudio.js
* Print the reason when the NSD link drops
* Release WebUSB transport after a failed open
* Send one NSD request per frame to USBSID-Pico and enable FM OPL when requested
* Send the real SID count over NSD and step down when the server refuses it
* Set backend identification for each backend when initialised
* Set default USBSID ringbuffer size to 64KB
* Set UNIX_COMPILE and WINDOWS_COMPILE per platform
* Make asid device number and midi device string readable
* Update fixed device logging to use backend identification
* Fix/Add ffwd for embedded player
* Fix ASID environment message speed multiplier
* Fix automatic tune stop when using SENDSID from WebSerial
* Fix bug in previous subtune selection for web players
* Fix DeepSID buffer sizes below 200 ms being ignored
* Fix double encoded tune name, author and release in web player
* Fix environment and SID type not being sent from the web player
* Fix failed asid_init leaking RtMidiOut
* Fix FM/OPL over NSD to follow the NSD v5 spec (needs matching firmware)
* Fix IRQ badges of the web player blinking on tunes that toggle timers
* Fix memory view in web software audio with the worker
* Fix next/previous subtune for Basic tunes
* Fix NTSC CIA1 timer A default to $4295
* Fix output selection for ASID
* Fix reads from voice 3 for all modes when not using real reads
* Fix reSIDfp output differing from run to run in native builds
* Fix RSID driver placement and interrupts after init
* Fix RSID tune start, init runs like the SID file spec
* Fix sendSIDEnvironment and sendSIDType crash before init
* Fix serial-check port open and add Web Serial to the worker client
* Fix silent ASID webplay after using ReSIDfp in the browser
* Fix slow play and fast forward in web software audio (reSIDfp)
* Fix stale tune state and start race in the web player
* Fix start delay for BASIC tunes on reSIDfp
* Fix usp_audio_available() counting wrong after taking rendered audio
* Fix v5 embedded songlengths in the web player
* Fix VIC raster read timing, NMI hijack and unmapped IO reads
* Fix voice 3 reading when using the embedded player
* Fix web status line in software audio with the worker
* Fix command name print on Windows
* Fix num SIDs being higher than configured addresses
* Fix pacing and -t when the audio device stalls
* Fix stuttering on software NSD (sid-device/JSidplay2), pace by server backpressure

#### Version: 1.4.0
* Add multiboard playback (--boards SERIAL,... and --list-boards)
* Add FM/OPL to multiboard playback
* Add fm and fm:SLOT to --select-sids
* Fix -f and -fa moving only the first SID of a tune
* Add CMake option FM_YMFM=1 to build with ymfm for FM/OPL (CLI only)
* Update --trace to log like -srw plus cycle total and play time
* Add PSID/RSID v5 support (up to 15 SIDs, panning hint, FM flag, song lengths)
* Add --output nsd, a Network SID Device client (Linux/MacOs only!)
* Update netdevice backend to protocol version 5
* Add TRY_SET_FM_OPL (command 21) to enable/disable FM OPL on the server
* Widen software audio and netdevice backend to 15 chips
* Add --stereo to render a v5 panning hint as a stereo mix
* Fix embedded v5 song length table being ignored
* Add docs/API_WEB.md and docs/API_EMBEDDED.md
* Switch FM/OPL engine from Nuked-OPL3 to [Nuked-OPL3-fast](https://github.com/tgies/Nuked-OPL3-fast)
* Add SID register and CIA1 timer A reports from the web audio worker
* Add setSidVolume(), setFmVolume() and hasFm() to the web adapters
* Add hasFm and sidAddresses to the tune info of the web adapters
* Fix hasFm() missing SID+FM tunes older than v5
* Add setBufferSamples() to the DeepSID adapter
* Fix web audio ring overfilling after a throttled tab
* Fix slow controls after returning to a hidden tab
* Fix silence after a tab or app switch on mobile
* Fix cached older usplayer-worker.js being used by a newer adapter

#### Version: 1.3.0
* Add Cynthcart support to the embedded player
* Run Cynthcart through the player C64 core
* Update SID/PRG loading for the embedded player

#### Version: 1.2.2
* Fix JavaScript issues in the web player

#### Version: 1.2.1
* Update the web JavaScript API

#### Version: 1.2.0
* Add per chip and per voice muting to the API and CLI
* Fix SID register tracing
* Fix reset handling
* Update the boot image used to skip a tune's boot sequence
* Update the WebAssembly backend
* Drop USBSID-driver as a git submodule in favor of a plain checkout
* Add tests

#### Version: 1.1.0
* Add software audio output (ResidFp via miniaudio)
* Add WAV file output
* Add FM/OPL emulation (Nuked-OPL3) and audio output for FM/OPL tunes
* Add HVSC Songlengths support
* Add hot reset handling
* Vendor miniaudio, Nuked-OPL3 and ResidFp as libraries
* Fix board configuration not reaching the player config
* Fix NTSC raster timing

#### Version: 1.0.0
* Rewrite the player from scratch with a cycle exact CPU, CIA, VIC-II and SID
* Split the emulation into embeddable source files behind a wrapper API
* Add PRG program support to the embedded player
* Add previous/following tune switching
* Add first iteration of a WebAssembly build and web player demo
* Add multiplatform (Linux/Windows/MacOS) desktop CLI builds and CI workflows
* Add unit test suite

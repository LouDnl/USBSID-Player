/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * tests.h
 * Entry point of every component test, each test is both a standalone
 * executable (for CTest) and a subcommand of the aggregate usplayer-test binary.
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
#ifndef _US_TESTS_H_
#define _US_TESTS_H_

/* Every entry returns the number of failed checks, 0 means pass */
int us_test_bus(void);
int us_test_ram(void);
int us_test_cpu(void);
int us_test_mmu(void);
int us_test_cia(void);
int us_test_vic(void);
int us_test_sid(void);
int us_test_player(void);
int us_test_embedded(void);
int us_test_prg(void);
int us_test_keyboard(void);
int us_test_web(void);
int us_test_roms(void);
int us_test_session(void);
int us_test_reu(void);
int us_test_turbo(void);
int us_test_uci(void);
int us_test_debugger(void);
int us_test_netdevice(void);
int us_test_asid(void);
int us_test_onboard(void);
int us_test_session_onboard(void);
int us_test_vdrive(void);
int us_test_d64(void);
int us_test_drive1541(void);
#if defined(US_TEST_HAVE_SOFTSID) && US_TEST_HAVE_SOFTSID
int us_test_scope_tee(void);
#endif
#if defined(US_TEST_HAVE_SOFTSID) && US_TEST_HAVE_SOFTSID && defined(US_SOFTSID_THREADS) && US_SOFTSID_THREADS
int us_test_residfp_threads(void);
#endif
#if (defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE) || (defined(US_C64_DISPLAY) && US_C64_DISPLAY)
int us_test_screen_text(void);
#endif
#if defined(US_SIDEMU_UPDATE) && US_SIDEMU_UPDATE
int us_test_sidemu_update(void);
#endif
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
int us_test_c64_view(void);
int us_test_scope_view(void);
int us_test_vic_render(void);
int us_test_midi_in(void);
#endif
int us_test_cli_help(void);

/* Standalone main, defined by each test source under US_TEST_STANDALONE */
#ifdef US_TEST_STANDALONE
#define US_TEST_MAIN(fn) int main(void) { return (fn)() == 0 ? 0 : 1; }
#else
#define US_TEST_MAIN(fn)
#endif

#endif /* _US_TESTS_H_ */

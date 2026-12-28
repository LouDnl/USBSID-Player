/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * test_cli_help.cpp
 * Command line help: items resolve, lines fit the header, options keep one wording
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
#include <cstdio>
#include <string>
#include <vector>

#include "cli_help.h"
#include "vic_option.h"
#include "test_common.h"
#include "tests.h"

using namespace usbsid;

namespace {

/* Longest line of a text, in bytes (help text is ASCII) */
size_t longest_line(const std::string & text)
{
  size_t best = 0, start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    best = std::max(best, end - start);
    start = end + 1;
  }
  return best;
}

bool has(const std::string & text, const char * needle)
{
  return text.find(needle) != std::string::npos;
}

void test_items(void)
{
  const std::vector<std::string> items = cli_help_items();
  US_CHECK(!items.empty() && items[0] == "all", "all comes first");
  for (const std::string & item : items) {
    const std::string text = cli_help_text(item);
    US_CHECK(!text.empty(), "item %s prints text", item.c_str());
    US_CHECK(longest_line(text) <= kHelpWidth, "item %s fits %u columns", item.c_str(), kHelpWidth);
    if (item != "all") US_CHECK(text.rfind("--[", 0) == 0, "item %s starts with a header", item.c_str());
  }
  US_CHECK(cli_help_text("nonsense").empty(), "unknown item has no text");
  const std::string usage = cli_usage_text("usplayer");
  US_CHECK(longest_line(usage) <= kHelpWidth, "default view fits %u columns", kHelpWidth);
  /* Header lines are as wide as the limit */
  US_CHECK(has(cli_help_text("player"), std::string("--[PLAYER]").append(kHelpWidth - 10, '-').c_str()),
           "header fills the width");
}

void test_default_view(void)
{
  const std::string usage = cli_usage_text("usplayer");
  US_CHECK(has(usage, "usage: usplayer [options]"), "usage line");
  US_CHECK(has(usage, "--output M"), "output option");
  US_CHECK(has(usage, "--song N") && has(usage, "--single") && has(usage, "--seconds N"), "basic options");
  US_CHECK(has(usage, "--pal") && has(usage, "--ntsc") && has(usage, "--info"), "basic flags");
  US_CHECK(has(usage, "keys while playing"), "keys in the default view");
  US_CHECK(has(usage, "--help ITEM"), "item explainer");
  US_CHECK(!has(usage, "--mirror") && !has(usage, "--nsd-packet"), "default view stays basic");
  for (const std::string & item : cli_help_items()) {
    US_CHECK(has(usage, item.c_str()), "default view lists %s", item.c_str());
  }
}

void test_options_repeat(void)
{
  /* An option may appear in several sections */
  US_CHECK(has(cli_help_text("audio"), "--seconds N"), "seconds in audio");
  US_CHECK(has(cli_help_text("player"), "--seconds N"), "seconds in player");
  US_CHECK(has(cli_help_text("board"), "--pal"), "pal in board");
  /* Same wording wherever it appears */
  const std::string line = "stop after N seconds (default: play until ctrl-c)";
  US_CHECK(has(cli_help_text("audio"), line.c_str()) && has(cli_help_text("sound"), line.c_str()),
           "one wording for repeated options");
  /* Every section has the common -h */
  for (const std::string & item : cli_help_items()) {
    if (item != "all") US_CHECK(has(cli_help_text(item), "--help"), "%s lists --help", item.c_str());
  }
}

void test_vic_option(void)
{
  VideoModel model = VideoModel::Count;
  for (const VicChipName & chip : kVicChipNames) {
    US_CHECK(vic_chip_parse(chip.name, model) && model == chip.model, "%s is a chip", chip.name);
    US_CHECK(has(cli_help_text("player"), chip.name), "help names %s", chip.name);
  }
  US_CHECK(vic_chip_parse("6567R56A", model) && model == VideoModel::Ntsc6567R56A, "upper case works");
  for (const char * bad : { "", "656", "65690", "6569r", "pal", "8566" }) {
    model = VideoModel::Count;
    US_CHECK(!vic_chip_parse(bad, model) && model == VideoModel::Count, "'%s' is no chip", bad);
  }
  US_CHECK(vic_chip_fits(VideoModel::Pal8565, VideoModel::Pal6569), "8565 goes with -P");
  US_CHECK(!vic_chip_fits(VideoModel::Pal8565, VideoModel::Ntsc6567R8), "8565 does not go with -N");
  US_CHECK(vic_chip_fits(VideoModel::PalN6572, VideoModel::Pal6569), "6572 counts as PAL");
  US_CHECK(!vic_chip_fits(VideoModel::Ntsc6567R56A, VideoModel::Pal6569), "6567R56A does not go with -P");
  US_CHECK(vic_chip_fits(VideoModel::Ntsc8562, VideoModel::Count), "any chip goes without -P and -N");
}

void test_vsp_and_palette(void)
{
  const struct { const char * text; uint32_t seed; } good[] = {
    { "0", 0 }, { "1", 1 }, { "010", 10 }, { "4294967295", 0xffffffffu }, { "0x2A", 42 }, { "0XffffFFFF", 0xffffffffu },
  };
  uint32_t seed = 7;
  for (const auto & g : good) US_CHECK(vsp_seed_parse(g.text, seed) && seed == g.seed, "%s is a seed", g.text);
  for (const char * bad : { "", " 1", "-1", "+1", "1 ", "12x", "ff", "0x", "0x-1", "4294967296", "0x100000000", "99999999999999999999" }) {
    seed = 7;
    US_CHECK(!vsp_seed_parse(bad, seed) && seed == 7, "'%s' is no seed", bad);
  }
  bool chip = false;
  US_CHECK(palette_parse("chip", chip) && chip, "chip palette");
  US_CHECK(palette_parse("pepto", chip) && !chip, "Pepto palette");
  US_CHECK(!palette_parse("Chip", chip) && !palette_parse("", chip) && !chip, "other names are none");
  US_CHECK(has(cli_help_text("player"), "--vsp-bug[=SEED]"), "player help has --vsp-bug");
  for (const char * item : { "player", "disk" }) {
    US_CHECK(has(cli_help_text(item), "--reu SIZE") && has(cli_help_text(item), "--reu-image FILE"), "%s help has --reu", item);
    US_CHECK(has(cli_help_text(item), "--turbo MODE") && has(cli_help_text(item), "--turbo-no-badlines"), "%s help has --turbo", item);
    US_CHECK(has(cli_help_text(item), "--uci-dir DIR") && has(cli_help_text(item), "--uci-write"), "%s help has --uci", item);
  }
#if defined(US_C64_DISPLAY) && US_C64_DISPLAY
  US_CHECK(has(cli_help_text("display"), "--palette NAME"), "display help has --palette");
#if defined(US_KITTY) && US_KITTY
  US_CHECK(has(cli_help_text("display"), "picture screen"), "display help has the picture key");
#else
  US_CHECK(!has(cli_help_text("display"), "Kitty") && !has(cli_help_text("display"), "picture screen"),
           "no kitty picture in display help without KITTY");
#endif
#else
  US_CHECK(!has(cli_help_text("all"), "--palette"), "no --palette without display");
#endif
}

void test_alias(void)
{
  if (cli_help_resolve("midi").empty()) return;  /* build without midi */
  US_CHECK(cli_help_resolve("asid") == "midi", "asid is midi");
  US_CHECK(cli_help_resolve("asi") == "midi", "start of asid is midi");
  US_CHECK(cli_help_resolve("mid") == "midi", "start of midi is midi");
  US_CHECK(cli_help_resolve("all") == "all", "all is all");
  US_CHECK(cli_help_resolve("aud") == "audio", "aud is audio");
  bool ambiguous = false;
  US_CHECK(cli_help_resolve("dis", &ambiguous).empty() == ambiguous || !ambiguous, "dis resolves or reports");
  US_CHECK(cli_help_resolve("xyz", &ambiguous).empty() && !ambiguous, "unknown is not ambiguous");
  US_CHECK(has(cli_usage_text("usplayer"), "midi (or asid)"), "item list names the alias");
}

void test_all(void)
{
  const std::string all = cli_help_text("all");
  for (const std::string & item : cli_help_items()) {
    if (item == "all") continue;
    std::string head = "--[";
    for (const char c : item) head += static_cast<char>(c - 32);
    US_CHECK(has(all, head.c_str()), "all holds section %s", item.c_str());
  }
  US_CHECK(has(all, "--mirror") && has(all, "--select-sids") && has(all, "-lmem"), "all holds every option");
  US_CHECK(has(all, "--drive-1541") && has(all, "--wav FILE"), "all holds disk and audio options");
}

} /* namespace */

int us_test_cli_help(void)
{
  US_TEST_BEGIN("host/cli_help");

  test_items();
  test_default_view();
  test_options_repeat();
  test_vic_option();
  test_vsp_and_palette();
  test_alias();
  test_all();

  US_TEST_END("host/cli_help");
}

US_TEST_MAIN(us_test_cli_help)

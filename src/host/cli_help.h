/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * cli_help.h
 * Command line help: a short default view and one section per item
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
#ifndef _US_HOST_CLI_HELP_H_
#define _US_HOST_CLI_HELP_H_

#include <string>
#include <vector>

namespace usbsid {

/** @brief Widest help line, also the width of the section header lines */
constexpr unsigned kHelpWidth = 80;

/**
 * @brief Print the default view: usage, the basic options, keys and the list of help items
 *
 * @param prog  program name as typed
 */
void cli_usage(const char * prog);

/**
 * @brief Print one help item, or all of them
 *
 * @param prog  program name as typed
 * @param item  item name: full, or a unique start of at least 3 letters. "all" prints every section
 * @return 0 when printed, 2 for an unknown or ambiguous item (a message and the item list are printed)
 */
int cli_help(const char * prog, const char * item);

/**
 * @brief Item an argument names: full name, an alias (asid is midi) or a unique start of at least 3 letters
 *
 * @param arg      what follows -h
 * @param ambiguous set true when several items fit, may be nullptr
 * @return item name from cli_help_items(), empty when none or ambiguous
 */
std::string cli_help_resolve(const std::string & arg, bool * ambiguous = nullptr);

/** @brief Names of the items this build has, in print order, "all" first */
std::vector<std::string> cli_help_items(void);

/**
 * @brief Text of one item as printed, for tests
 *
 * @param item  exact item name from cli_help_items()
 * @return text, empty for an unknown name
 */
std::string cli_help_text(const std::string & item);

/** @brief Default view as printed, for tests */
std::string cli_usage_text(const char * prog);

} /* namespace usbsid */

#endif /* _US_HOST_CLI_HELP_H_ */

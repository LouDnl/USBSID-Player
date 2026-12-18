/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * d64.h
 * D64 disk image reader: directory and file data for VirtualDrive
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
#ifndef _US_FILE_D64_H_
#define _US_FILE_D64_H_

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "vdrive.h"

namespace usbsid {

/**
 * @brief A 1541 disk image (D64), 35 or 40 tracks with or without error bytes
 *
 * Reads the directory and follows every file chain. Files are PRG, SEQ and USR, DEL, REL
 * and unclosed entries are skipped. Storage stays inside the object, so files() points
 * into it as long as it lives. Reading only: nothing writes to an image
 */
class D64Image
{
  public:
    D64Image() = default;
    D64Image(const D64Image &) = delete;
    D64Image & operator=(const D64Image &) = delete;

    /** @brief Does a file of len bytes have the size of a D64 */
    static bool size_ok(size_t len);

    /**
     * @brief Read image
     *
     * @param error  filled when false is returned
     * @return false for a wrong size or a directory that does not read
     */
    bool parse(const uint8_t * bytes, size_t len, std::string & error);

    const char * name(void) const { return name_.c_str(); }
    const char * id(void) const { return id_.c_str(); }
    unsigned free_blocks(void) const { return free_blocks_; }
    /** @brief Files with their PETSCII names, load address in the first 2 bytes of data */
    const std::vector<VFile> & files(void) const { return table_; }
    /** @brief Chains that ended early, a track or sector out of range or a loop */
    unsigned bad_chains(void) const { return bad_chains_; }

    /** @brief Tracks in the image, 35 or 40, 0 before a successful parse */
    int tracks(void) const { return tracks_; }
    /** @brief Sectors on a track, 0 when out of range */
    static int sectors_on(int track);
    /** @brief 256 bytes of a sector, nullptr when track or sector is out of range */
    const uint8_t * sector(int track, int sec) const;
    /** @brief Two raw disk ID bytes from the BAM, as the sector headers carry them */
    uint8_t id1(void) const { return id_raw_[0]; }
    uint8_t id2(void) const { return id_raw_[1]; }

    /** @brief First PRG in the directory, nullptr when none */
    const VFile * first_program(void) const;
    /** @brief PRG by name, wildcards as on a drive, nullptr when none */
    const VFile * find_program(const char * pattern) const;

  private:
    std::string name_;
    std::string id_;
    unsigned free_blocks_ = 0;
    unsigned bad_chains_ = 0;
    int tracks_ = 0;
    uint8_t id_raw_[2] = { 0x30, 0x30 };
    std::vector<uint8_t> image_;
    std::vector<std::string> names_;
    std::vector<std::vector<uint8_t>> data_;
    std::vector<VFile> table_;
};

} /* namespace usbsid */

#endif /* _US_FILE_D64_H_ */

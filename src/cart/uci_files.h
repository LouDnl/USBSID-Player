/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci_files.h
 * Files of the Ultimate Command Interface: one host folder, no way out of it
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
#ifndef _US_CART_UCI_FILES_H_
#define _US_CART_UCI_FILES_H_

#include "types.h"

#if US_UCI

#include <string>
#include <vector>

namespace usbsid {

/** @brief What a file command ends with, texts in uci_err_text() */
enum class UciErr : uint8_t {
  Ok,
  Disk,
  NoFile,
  NoPath,
  InvalidName,
  Denied,
  Exist,
  WriteProtected,
  NoFilesystem,
  Timeout,
  NoMemory,
  DiskFull,
  DirNotEmpty,
};

/** @brief Status text of an Ultimate for a file error */
const char * uci_err_text(UciErr err);

/** @brief Attribute bits of a directory entry, those of FAT */
enum : uint8_t { kUciReadOnly = 0x01, kUciDirectory = 0x10, kUciArchive = 0x20 };

/** @brief A file or folder */
struct UciEntry {
  std::string name;
  uint64_t size = 0;
  uint16_t date = 0; /* FAT format */
  uint16_t time = 0;
  uint8_t attrib = 0;
};

/** @brief Names below the chosen folder, empty for that folder itself */
using UciPath = std::vector<std::string>;

/**
 * @brief True for a name a program may use
 *
 * Refuses what has a meaning to some host: separators, drive letters, streams, wildcards, device
 * names, a dot in front (hidden) and a dot or space at the end
 */
bool uci_name_ok(const std::string & name);

/**
 * @brief Follow a path like the change directory command, on names only
 *
 * A separator in front starts at the chosen folder, .. stops there
 *
 * @param path  changed on success only
 * @return false for a name that is not allowed or a path that is too long
 */
bool uci_path_follow(UciPath & path, const std::string & text);

/** @brief A path as an Ultimate shows it: /name/name */
std::string uci_path_text(const UciPath & path);

/** @brief An open file. Reads and writes go to a position of its own */
class UciFile
{
  public:
    UciFile(void) = default;
    ~UciFile(void) { close(); }
    UciFile(const UciFile &) = delete;
    UciFile & operator=(const UciFile &) = delete;

    bool is_open(void) const { return handle_ != -1; }
    void close(void);

    /** @brief Read up to len bytes, got tells how many: fewer when the file ends */
    UciErr read(data_t * to, size_t len, size_t & got);
    UciErr write(const data_t * from, size_t len);
    UciErr seek(uint32_t pos);

    UciPath path;

  private:
    friend class UciDir;
    friend class UciFolder;
    /* Per host */
    bool os_read(data_t * to, size_t len, size_t & got);
    UciErr os_write(const data_t * from, size_t len, size_t & put);
    bool os_size(uint64_t & size) const;
    UciErr os_truncate(void);

    intptr_t handle_ = -1;
    uint64_t pos_ = 0;
    uint64_t * room_ = nullptr; /* Bytes the folder still takes */
    bool reads_ = false;
    bool writes_ = false;
};

/** @brief An open host folder, takes single names that uci_name_ok() lets through */
class UciDir
{
  public:
    enum class Kind : uint8_t {
      None,
      File,
      Folder,
      Other, /* Link, device, pipe or socket: never used */
    };

    UciDir(void) = default;
    ~UciDir(void) { close(); }
    UciDir(const UciDir &) = delete;
    UciDir & operator=(const UciDir &) = delete;

    bool is_open(void) const { return handle_ != -1; }
    void close(void);
    /** @brief Open a folder by host path, links in that path count */
    bool open_root(const std::string & path);
    bool open_same(const UciDir & other);
    void swap(UciDir & other);

    /** @brief Look a name up, any case if it is not there as given. entry.name is what the host calls it */
    Kind find(const std::string & name, UciEntry & entry) const;
    /** @brief Files and folders without a dot in front */
    UciErr list(std::vector<UciEntry> & entries, size_t limit) const;

    /* These take names from find() and check on the open object that it is no link */
    bool open_sub(const std::string & name, UciDir & sub) const;
    UciErr open_file(const std::string & name, bool reads, bool writes, bool create, UciFile & file) const;
    UciErr remove(const std::string & name, bool folder) const;
    UciErr rename(const std::string & name, const UciDir & to, const std::string & to_name) const;
    UciErr make(const std::string & name) const;

  private:
    intptr_t handle_ = -1;
#if defined(_WIN32)
    std::wstring path_; /* Final path of handle_ */
#endif
};

/**
 * @brief The folder a program may use
 *
 * Every call walks down from the open folder, name by name, and never follows a link
 */
class UciFolder
{
  public:
    enum : uint8_t { /* Mode byte of the open command */
      kRead         = 0x01,
      kWrite        = 0x02,
      kCreateNew    = 0x04,
      kCreateAlways = 0x08,
      kOpenAlways   = 0x10,
    };
    enum : uint64_t {
      kMaxFile    = 64u << 20,  /* Size a write may give a file */
      kMaxWritten = 512u << 20, /* All writes together */
    };
    enum : size_t { kMaxEntries = 4096 };

    /** @brief Take a host folder, false if there is none. Without one every call finds nothing */
    bool open(const std::string & path, bool writable);
    bool is_open(void) const { return root_.is_open(); }
    bool writable(void) const { return writable_; }

    UciErr open_file(const UciPath & path, uint8_t mode, UciFile & file);
    UciErr stat(const UciPath & path, UciEntry & entry) const;
    /** @brief Folders first, by name */
    UciErr list(const UciPath & path, std::vector<UciEntry> & entries) const;
    /** @brief Delete a file or an empty folder */
    UciErr remove(const UciPath & path);
    /** @brief Rename or move, never over something else */
    UciErr rename(const UciPath & from, const UciPath & to);
    UciErr make_dir(const UciPath & path);

  private:
    UciErr parent(const UciPath & path, UciDir & dir) const;

    UciDir root_;
    bool writable_ = false;
    uint64_t room_ = kMaxWritten;
};

} /* namespace usbsid */

#endif /* US_UCI */

#endif /* _US_CART_UCI_FILES_H_ */

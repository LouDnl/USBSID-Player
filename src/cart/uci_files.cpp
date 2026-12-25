/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci_files.cpp
 * Rules for names and paths, same on every host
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

#include "cart/uci_files.h"

#if US_UCI

#include <algorithm>
#include <cstring>
#include <utility>

namespace usbsid {

namespace {

constexpr size_t kMaxName  = 255;
constexpr size_t kMaxPath  = 500; /* A path goes into one reply */
constexpr size_t kMaxDepth = 32;

char upper(char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 0x20) : c; }

bool is_ascii(const std::string & s)
{
  return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

/** @brief Device names of Windows, with any extension behind them */
bool is_device(const std::string & name)
{
  std::string base = name.substr(0, name.find('.'));
  while (!base.empty() && base.back() == ' ') base.pop_back();
  std::transform(base.begin(), base.end(), base.begin(), upper);
  for (const char * dev : { "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "CLOCK$" }) {
    if (base == dev) return true;
  }
  if (base.compare(0, 3, "COM") != 0 && base.compare(0, 3, "LPT") != 0) return false;
  const std::string number = base.substr(3);
  if (number.size() == 1) return number[0] >= '0' && number[0] <= '9';
  /* Superscript 1, 2 and 3 count too */
  return number == "\xc2\xb9" || number == "\xc2\xb2" || number == "\xc2\xb3";
}

} /* namespace */

const char * uci_err_text(UciErr err)
{
  switch (err) {
    case UciErr::Ok:             return "00,OK";
    case UciErr::Disk:           return "DISK ERROR";
    case UciErr::NoFile:         return "FILE DOESN'T EXIST";
    case UciErr::NoPath:         return "PATH DOESN'T EXIST";
    case UciErr::InvalidName:    return "INVALID NAME";
    case UciErr::Denied:         return "ACCESS DENIED";
    case UciErr::Exist:          return "FILE EXISTS";
    case UciErr::WriteProtected: return "WRITE PROTECTED";
    case UciErr::NoFilesystem:   return "NO FILESYSTEM";
    case UciErr::Timeout:        return "I/O TIMEOUT";
    case UciErr::NoMemory:       return "OUT OF MEMORY";
    case UciErr::DiskFull:       return "DISK IS FULL";
    case UciErr::DirNotEmpty:    return "DIRECTORY NOT EMPTY";
  }
  return "";
}

bool uci_name_ok(const std::string & name)
{
  if (name.empty() || name.size() > kMaxName) return false;
  for (const char c : name) {
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || strchr("\"*/:<>?\\|", c) != nullptr) return false;
  }
  if (name.front() == '.' || name.back() == '.' || name.back() == ' ') return false;
  return !is_device(name);
}

bool uci_path_follow(UciPath & path, const std::string & text)
{
  const auto separator = [](char c) { return c == '/' || c == '\\'; };
  UciPath to;
  if (text.empty() || !separator(text[0])) to = path;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = at;
    while (end < text.size() && !separator(text[end])) end++;
    std::string part = text.substr(at, end - at);
    at = end + 1;
    if (part.empty() || part == ".") continue;
    if (part == "..") {
      if (!to.empty()) to.pop_back();
      continue;
    }
    if (!uci_name_ok(part)) return false;
    to.push_back(std::move(part));
  }
  if (to.size() > kMaxDepth || uci_path_text(to).size() > kMaxPath) return false;
  path = std::move(to);
  return true;
}

std::string uci_path_text(const UciPath & path)
{
  std::string text;
  for (const std::string & name : path) text += "/" + name;
  return text.empty() ? "/" : text;
}

/* ---- file --------------------------------------------------------------- */

UciErr UciFile::read(data_t * to, size_t len, size_t & got)
{
  got = 0;
  if (!reads_) return UciErr::Denied;
  while (got < len) {
    size_t part = 0;
    if (!os_read(to + got, len - got, part)) return UciErr::Disk;
    if (part == 0) break;
    got += part;
    pos_ += part;
  }
  return UciErr::Ok;
}

UciErr UciFile::write(const data_t * from, size_t len)
{
  if (!writes_) return UciErr::Denied;
  if (pos_ + len > UciFolder::kMaxFile || len > *room_) return UciErr::DiskFull;
  while (len != 0) {
    size_t put = 0;
    const UciErr err = os_write(from, len, put);
    if (err != UciErr::Ok) return err;
    if (put == 0) return UciErr::DiskFull;
    from += put;
    len -= put;
    pos_ += put;
    *room_ -= put;
  }
  return UciErr::Ok;
}

/** @brief Set position, a file that is only read ends it at its size */
UciErr UciFile::seek(uint32_t pos)
{
  uint64_t size = 0;
  if (!os_size(size)) return UciErr::Disk;
  if (pos > size) {
    if (!writes_) pos = static_cast<uint32_t>(size);
    else if (pos > UciFolder::kMaxFile) return UciErr::DiskFull;
  }
  pos_ = pos;
  return UciErr::Ok;
}

/* ---- folder ------------------------------------------------------------- */

bool UciFolder::open(const std::string & path, bool writable)
{
  writable_ = writable;
  return root_.open_root(path);
}

/** @brief Open the folder a path ends in, name by name */
UciErr UciFolder::parent(const UciPath & path, UciDir & dir) const
{
  if (!root_.is_open()) return path.size() > 1 ? UciErr::NoPath : UciErr::NoFile;
  if (path.empty()) return UciErr::InvalidName;
  if (!dir.open_same(root_)) return UciErr::Disk;
  UciEntry entry;
  for (size_t i = 0; i + 1 < path.size(); i++) {
    UciDir sub;
    if (dir.find(path[i], entry) != UciDir::Kind::Folder || !dir.open_sub(entry.name, sub)) return UciErr::NoPath;
    dir.swap(sub);
  }
  return UciErr::Ok;
}

UciErr UciFolder::open_file(const UciPath & path, uint8_t mode, UciFile & file)
{
  file.close();
  const bool creates = (mode & (kCreateNew | kCreateAlways | kOpenAlways)) != 0;
  if (!root_.is_open() && creates && path.size() < 2) return UciErr::NoFilesystem;
  if (root_.is_open() && !writable_ && (creates || (mode & kWrite) != 0)) return UciErr::WriteProtected;
  UciDir dir;
  UciErr err = parent(path, dir);
  if (err != UciErr::Ok) return (err == UciErr::InvalidName) ? UciErr::NoFile : err;

  UciEntry entry;
  const UciDir::Kind kind = dir.find(path.back(), entry);
  if (kind == UciDir::Kind::None) {
    if (!creates) return UciErr::NoFile;
    if (!is_ascii(path.back())) return UciErr::InvalidName;
    entry.name = path.back();
  } else {
    if ((mode & kCreateNew) != 0) return UciErr::Exist;
    if (kind != UciDir::Kind::File) return creates ? UciErr::Denied : UciErr::NoFile;
  }
  err = dir.open_file(entry.name, (mode & kRead) != 0, (mode & kWrite) != 0, kind == UciDir::Kind::None, file);
  if (err != UciErr::Ok) return err;
  if (kind == UciDir::Kind::File && (mode & kCreateAlways) != 0) {
    err = file.os_truncate();
    if (err != UciErr::Ok) { file.close(); return err; }
  }
  file.reads_ = (mode & kRead) != 0;
  file.writes_ = (mode & kWrite) != 0;
  file.pos_ = 0;
  file.room_ = &room_;
  file.path = path;
  return UciErr::Ok;
}

UciErr UciFolder::stat(const UciPath & path, UciEntry & entry) const
{
  UciDir dir;
  const UciErr err = parent(path, dir);
  if (err != UciErr::Ok) return err;
  const UciDir::Kind kind = dir.find(path.back(), entry);
  return (kind == UciDir::Kind::File || kind == UciDir::Kind::Folder) ? UciErr::Ok : UciErr::NoFile;
}

UciErr UciFolder::list(const UciPath & path, std::vector<UciEntry> & entries) const
{
  entries.clear();
  if (!root_.is_open()) return path.empty() ? UciErr::Ok : UciErr::NoPath;
  UciDir dir;
  /* One name more: its parent is the folder itself */
  UciPath inside = path;
  inside.push_back("x");
  UciErr err = parent(inside, dir);
  if (err == UciErr::Ok) err = dir.list(entries, kMaxEntries);
  std::sort(entries.begin(), entries.end(), [](const UciEntry & a, const UciEntry & b) {
    if ((a.attrib ^ b.attrib) & kUciDirectory) return (a.attrib & kUciDirectory) != 0;
    const size_t n = std::min(a.name.size(), b.name.size());
    for (size_t i = 0; i < n; i++) {
      const char x = upper(a.name[i]), y = upper(b.name[i]);
      if (x != y) return static_cast<unsigned char>(x) < static_cast<unsigned char>(y);
    }
    if (a.name.size() != b.name.size()) return a.name.size() < b.name.size();
    return a.name < b.name;
  });
  return err;
}

UciErr UciFolder::remove(const UciPath & path)
{
  UciDir dir;
  const UciErr err = parent(path, dir);
  if (err != UciErr::Ok) return err;
  if (!writable_) return UciErr::WriteProtected;
  UciEntry entry;
  switch (dir.find(path.back(), entry)) {
    case UciDir::Kind::File:   return dir.remove(entry.name, false);
    case UciDir::Kind::Folder: return dir.remove(entry.name, true);
    default:                   return UciErr::NoFile;
  }
}

UciErr UciFolder::rename(const UciPath & from, const UciPath & to)
{
  UciDir dir, to_dir;
  UciErr err = parent(from, dir);
  if (err != UciErr::Ok) return err;
  if (!writable_) return UciErr::WriteProtected;
  UciEntry entry, there;
  const UciDir::Kind kind = dir.find(from.back(), entry);
  if (kind != UciDir::Kind::File && kind != UciDir::Kind::Folder) return UciErr::NoFile;
  err = parent(to, to_dir);
  if (err != UciErr::Ok) return err;
  if (!is_ascii(to.back())) return UciErr::InvalidName;
  if (to_dir.find(to.back(), there) != UciDir::Kind::None) {
    /* Other case for the same name is fine */
    const bool same = from.size() == to.size() && std::equal(from.begin(), from.end() - 1, to.begin()) &&
                      there.name == entry.name && to.back() != entry.name;
    if (!same) return UciErr::Exist;
  }
  return dir.rename(entry.name, to_dir, to.back());
}

UciErr UciFolder::make_dir(const UciPath & path)
{
  if (!root_.is_open() && path.size() < 2) return UciErr::NoFilesystem;
  UciDir dir;
  const UciErr err = parent(path, dir);
  if (err != UciErr::Ok) return err;
  if (!writable_) return UciErr::WriteProtected;
  UciEntry entry;
  if (dir.find(path.back(), entry) != UciDir::Kind::None) return UciErr::Exist;
  if (!is_ascii(path.back())) return UciErr::InvalidName;
  return dir.make(path.back());
}

} /* namespace usbsid */

#endif /* US_UCI */

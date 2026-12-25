/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci_files_posix.cpp
 * Folder access on Linux and macOS: every step is relative to an open folder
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

#if US_UCI && !defined(_WIN32)

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <utility>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace usbsid {

namespace {

UciErr from_errno(void)
{
  switch (errno) {
    case ENOENT:
    case ELOOP:        return UciErr::NoFile;
    case ENOTDIR:      return UciErr::NoPath;
    case EACCES:
    case EPERM:
    case ETXTBSY:
    case EBUSY:
    case EISDIR:       return UciErr::Denied;
    case EROFS:        return UciErr::WriteProtected;
    case EEXIST:       return UciErr::Exist;
    case ENOTEMPTY:    return UciErr::DirNotEmpty;
    case ENAMETOOLONG:
    case EILSEQ:
    case EINVAL:       return UciErr::InvalidName;
    case ENOSPC:
    case EDQUOT:
    case EFBIG:        return UciErr::DiskFull;
    default:           return UciErr::Disk;
  }
}

int fd_of(intptr_t handle) { return static_cast<int>(handle); }

UciDir::Kind describe(const struct stat & st, const char * name, UciEntry & entry)
{
  entry = UciEntry();
  entry.name = name;
  if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return UciDir::Kind::Other;
  const bool folder = S_ISDIR(st.st_mode);
  entry.size = folder ? 0 : static_cast<uint64_t>(st.st_size);
  entry.attrib = folder ? kUciDirectory : kUciArchive;
  if ((st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) == 0) entry.attrib |= kUciReadOnly;
  struct tm t;
  const time_t changed = st.st_mtime;
  if (localtime_r(&changed, &t) != nullptr && t.tm_year >= 80 && t.tm_year < 80 + 128) {
    entry.date = static_cast<uint16_t>(((t.tm_year - 80) << 9) | ((t.tm_mon + 1) << 5) | t.tm_mday);
    entry.time = static_cast<uint16_t>((t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec / 2));
  }
  return folder ? UciDir::Kind::Folder : UciDir::Kind::File;
}

/** @brief Call fn with every name in an open folder until it returns false */
template <typename Fn> bool each_name(int dir, Fn fn)
{
  const int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) return false;
  DIR * d = fdopendir(fd);
  if (d == nullptr) { ::close(fd); return false; }
  while (const struct dirent * e = readdir(d)) {
    if (!fn(e->d_name)) break;
  }
  closedir(d);
  return true;
}

} /* namespace */

/* ---- file --------------------------------------------------------------- */

void UciFile::close(void)
{
  if (handle_ != -1) ::close(fd_of(handle_));
  handle_ = -1;
  reads_ = writes_ = false;
}

bool UciFile::os_read(data_t * to, size_t len, size_t & got)
{
  ssize_t n;
  do n = pread(fd_of(handle_), to, len, static_cast<off_t>(pos_)); while (n < 0 && errno == EINTR);
  got = (n < 0) ? 0 : static_cast<size_t>(n);
  return n >= 0;
}

UciErr UciFile::os_write(const data_t * from, size_t len, size_t & put)
{
  ssize_t n;
  do n = pwrite(fd_of(handle_), from, len, static_cast<off_t>(pos_)); while (n < 0 && errno == EINTR);
  put = (n < 0) ? 0 : static_cast<size_t>(n);
  return (n < 0) ? from_errno() : UciErr::Ok;
}

bool UciFile::os_size(uint64_t & size) const
{
  struct stat st;
  if (fstat(fd_of(handle_), &st) != 0) return false;
  size = static_cast<uint64_t>(st.st_size);
  return true;
}

UciErr UciFile::os_truncate(void)
{
  if (ftruncate(fd_of(handle_), 0) == 0) return UciErr::Ok;
  /* Open for reading only */
  return (errno == EINVAL || errno == EBADF) ? UciErr::Denied : from_errno();
}

/* ---- folder ------------------------------------------------------------- */

void UciDir::close(void)
{
  if (handle_ != -1) ::close(fd_of(handle_));
  handle_ = -1;
}

bool UciDir::open_root(const std::string & path)
{
  close();
  handle_ = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  return is_open();
}

bool UciDir::open_same(const UciDir & other)
{
  const int fd = fcntl(fd_of(other.handle_), F_DUPFD_CLOEXEC, 0);
  if (fd < 0) return false;
  close();
  handle_ = fd;
  return true;
}

void UciDir::swap(UciDir & other) { std::swap(handle_, other.handle_); }

UciDir::Kind UciDir::find(const std::string & name, UciEntry & entry) const
{
  const int dir = fd_of(handle_);
  bool ascii = true;
  for (const char c : name) ascii &= static_cast<unsigned char>(c) < 0x80;

  /* Others count only as the folder lists them, a host may take several spellings for one name */
  struct stat st;
  if (ascii && fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) return describe(st, name.c_str(), entry);
  std::string best;
  each_name(dir, [&](const char * n) {
    if (name == n) { best = n; return false; }
    if (strcasecmp(name.c_str(), n) == 0 && (best.empty() || best.compare(n) > 0)) best = n;
    return true;
  });
  if (best.empty() || fstatat(dir, best.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return Kind::None;
  return describe(st, best.c_str(), entry);
}

UciErr UciDir::list(std::vector<UciEntry> & entries, size_t limit) const
{
  const int dir = fd_of(handle_);
  const bool ok = each_name(dir, [&](const char * n) {
    struct stat st;
    UciEntry entry;
    if (!uci_name_ok(n) || fstatat(dir, n, &st, AT_SYMLINK_NOFOLLOW) != 0) return true;
    if (describe(st, n, entry) != Kind::Other) entries.push_back(std::move(entry));
    return entries.size() < limit;
  });
  return ok ? UciErr::Ok : from_errno();
}

bool UciDir::open_sub(const std::string & name, UciDir & sub) const
{
  sub.close();
  sub.handle_ = openat(fd_of(handle_), name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  return sub.is_open();
}

UciErr UciDir::open_file(const std::string & name, bool reads, bool writes, bool create, UciFile & file) const
{
  file.close();
  /* A pipe or device put there meanwhile neither blocks nor passes */
  const int flags = (!writes ? O_RDONLY : reads ? O_RDWR : O_WRONLY) | (create ? O_CREAT | O_EXCL : 0) |
                    O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC;
  const int fd = openat(fd_of(handle_), name.c_str(), flags, 0666);
  if (fd < 0) return from_errno();
  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { ::close(fd); return UciErr::NoFile; }
  /* Second hard link: may be a file outside */
  if (writes && st.st_nlink > 1) { ::close(fd); return UciErr::Denied; }
  file.handle_ = fd;
  return UciErr::Ok;
}

UciErr UciDir::remove(const std::string & name, bool folder) const
{
  if (unlinkat(fd_of(handle_), name.c_str(), folder ? AT_REMOVEDIR : 0) == 0) return UciErr::Ok;
  /* Some hosts say it exists for a folder with contents */
  return (folder && errno == EEXIST) ? UciErr::DirNotEmpty : from_errno();
}

UciErr UciDir::rename(const std::string & name, const UciDir & to, const std::string & to_name) const
{
#if defined(__linux__) && defined(RENAME_NOREPLACE)
  if (renameat2(fd_of(handle_), name.c_str(), fd_of(to.handle_), to_name.c_str(), RENAME_NOREPLACE) == 0) {
    return UciErr::Ok;
  }
  if (errno == EEXIST) return UciErr::Exist;
#endif
  if (renameat(fd_of(handle_), name.c_str(), fd_of(to.handle_), to_name.c_str()) == 0) return UciErr::Ok;
  /* A folder into itself */
  return (errno == EINVAL) ? UciErr::Denied : from_errno();
}

UciErr UciDir::make(const std::string & name) const
{
  return (mkdirat(fd_of(handle_), name.c_str(), 0777) == 0) ? UciErr::Ok : from_errno();
}

} /* namespace usbsid */

#endif /* US_UCI && !_WIN32 */

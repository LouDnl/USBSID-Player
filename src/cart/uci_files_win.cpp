/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci_files_win.cpp
 * Folder access on Windows: every step is checked by the final path of what it opened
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

#if US_UCI && defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <utility>

namespace usbsid {

namespace {

/* Folders stay open without delete sharing: nobody can move them away meanwhile */
constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE;

HANDLE handle_of(intptr_t handle) { return reinterpret_cast<HANDLE>(handle); }

UciErr from_error(DWORD error)
{
  switch (error) {
    case ERROR_FILE_NOT_FOUND:      return UciErr::NoFile;
    case ERROR_PATH_NOT_FOUND:      return UciErr::NoPath;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:      return UciErr::Denied;
    case ERROR_WRITE_PROTECT:       return UciErr::WriteProtected;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:      return UciErr::Exist;
    case ERROR_DIR_NOT_EMPTY:       return UciErr::DirNotEmpty;
    case ERROR_INVALID_NAME:
    case ERROR_FILENAME_EXCED_RANGE: return UciErr::InvalidName;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:    return UciErr::DiskFull;
    default:                        return UciErr::Disk;
  }
}

UciErr last_error(void) { return from_error(GetLastError()); }

/** @brief Text to UTF-16, empty when it is not valid in that code page */
std::wstring widen(const std::string & text, UINT page = CP_UTF8)
{
  const int len = static_cast<int>(text.size());
  const int n = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, text.data(), len, nullptr, 0);
  std::wstring wide(static_cast<size_t>(std::max(n, 0)), L'\0');
  if (n > 0) MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, text.data(), len, &wide[0], n);
  return wide;
}

/** @brief UTF-16 to UTF-8, empty when a character has none */
std::string narrow(const wchar_t * wide)
{
  const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, nullptr, 0, nullptr, nullptr);
  std::string text(static_cast<size_t>(std::max(n, 0)), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, &text[0], n, nullptr, nullptr);
  if (!text.empty()) text.pop_back(); /* Terminator */
  return text;
}

/** @brief Real location of an open object, as \\?\ path: no name in it is parsed again */
std::wstring final_path(HANDLE h)
{
  const DWORD n = GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
  if (n == 0) return std::wstring();
  std::wstring path(n, L'\0');
  const DWORD got = GetFinalPathNameByHandleW(h, &path[0], n, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
  if (got == 0 || got >= n) return std::wstring();
  path.resize(got);
  while (!path.empty() && path.back() == L'\\') path.pop_back();
  return path;
}

/** @brief True if an open object sits in that folder and is a plain folder or file */
bool belongs(HANDLE h, const std::wstring & dir, bool folder)
{
  BY_HANDLE_FILE_INFORMATION info;
  if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info)) return false;
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return false;
  if (((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != folder) return false;
  const std::wstring path = final_path(h);
  return path.size() > dir.size() + 1 && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == L'\\' &&
         path.find(L'\\', dir.size() + 1) == std::wstring::npos;
}

UciDir::Kind describe(const WIN32_FIND_DATAW & found, UciEntry & entry)
{
  entry = UciEntry();
  entry.name = narrow(found.cFileName);
  if ((found.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0) return UciDir::Kind::Other;
  /* A short name can stand for a hidden one */
  if (!uci_name_ok(entry.name)) return UciDir::Kind::Other;
  const bool folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  entry.size = folder ? 0 : (static_cast<uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
  entry.attrib = static_cast<uint8_t>(found.dwFileAttributes & (kUciReadOnly | kUciDirectory | kUciArchive));
  FILETIME local;
  WORD date = 0, time = 0;
  if (FileTimeToLocalFileTime(&found.ftLastWriteTime, &local) && FileTimeToDosDateTime(&local, &date, &time)) {
    entry.date = date;
    entry.time = time;
  }
  return folder ? UciDir::Kind::Folder : UciDir::Kind::File;
}

} /* namespace */

/* ---- file --------------------------------------------------------------- */

void UciFile::close(void)
{
  if (handle_ != -1) CloseHandle(handle_of(handle_));
  handle_ = -1;
  reads_ = writes_ = false;
}

bool UciFile::os_read(data_t * to, size_t len, size_t & got)
{
  OVERLAPPED at = {};
  at.Offset = static_cast<DWORD>(pos_);
  at.OffsetHigh = static_cast<DWORD>(pos_ >> 32);
  DWORD n = 0;
  const BOOL ok = ReadFile(handle_of(handle_), to, static_cast<DWORD>(len), &n, &at);
  got = ok ? n : 0;
  return ok || GetLastError() == ERROR_HANDLE_EOF;
}

UciErr UciFile::os_write(const data_t * from, size_t len, size_t & put)
{
  OVERLAPPED at = {};
  at.Offset = static_cast<DWORD>(pos_);
  at.OffsetHigh = static_cast<DWORD>(pos_ >> 32);
  DWORD n = 0;
  const BOOL ok = WriteFile(handle_of(handle_), from, static_cast<DWORD>(len), &n, &at);
  put = ok ? n : 0;
  return ok ? UciErr::Ok : last_error();
}

bool UciFile::os_size(uint64_t & size) const
{
  LARGE_INTEGER n;
  if (!GetFileSizeEx(handle_of(handle_), &n)) return false;
  size = static_cast<uint64_t>(n.QuadPart);
  return true;
}

UciErr UciFile::os_truncate(void)
{
  LARGE_INTEGER start;
  start.QuadPart = 0;
  if (SetFilePointerEx(handle_of(handle_), start, nullptr, FILE_BEGIN) && SetEndOfFile(handle_of(handle_))) return UciErr::Ok;
  return last_error();
}

/* ---- folder ------------------------------------------------------------- */

void UciDir::close(void)
{
  if (handle_ != -1) CloseHandle(handle_of(handle_));
  handle_ = -1;
  path_.clear();
}

bool UciDir::open_root(const std::string & path)
{
  close();
  std::wstring wide = widen(path);
  if (wide.empty()) wide = widen(path, CP_ACP);
  if (wide.empty()) return false;
  const HANDLE h = CreateFileW(wide.c_str(), FILE_LIST_DIRECTORY, kShare, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  handle_ = reinterpret_cast<intptr_t>(h);
  BY_HANDLE_FILE_INFORMATION info;
  path_ = final_path(h);
  if (path_.empty() || GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
      (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    close();
  }
  return is_open();
}

bool UciDir::open_same(const UciDir & other)
{
  HANDLE h = nullptr;
  const HANDLE self = GetCurrentProcess();
  if (!DuplicateHandle(self, handle_of(other.handle_), self, &h, 0, FALSE, DUPLICATE_SAME_ACCESS)) return false;
  std::wstring path = other.path_;
  close();
  handle_ = reinterpret_cast<intptr_t>(h);
  path_ = std::move(path);
  return true;
}

void UciDir::swap(UciDir & other)
{
  std::swap(handle_, other.handle_);
  path_.swap(other.path_);
}

UciDir::Kind UciDir::find(const std::string & name, UciEntry & entry) const
{
  const std::wstring wide = widen(name);
  if (wide.empty()) return Kind::None;
  WIN32_FIND_DATAW found;
  const HANDLE h = FindFirstFileW((path_ + L'\\' + wide).c_str(), &found);
  if (h == INVALID_HANDLE_VALUE) return Kind::None;
  FindClose(h);
  return describe(found, entry);
}

UciErr UciDir::list(std::vector<UciEntry> & entries, size_t limit) const
{
  WIN32_FIND_DATAW found;
  const HANDLE h = FindFirstFileW((path_ + L"\\*").c_str(), &found);
  if (h == INVALID_HANDLE_VALUE) {
    const DWORD error = GetLastError();
    return (error == ERROR_FILE_NOT_FOUND) ? UciErr::Ok : from_error(error);
  }
  do {
    UciEntry entry;
    if (describe(found, entry) != Kind::Other) entries.push_back(std::move(entry));
  } while (entries.size() < limit && FindNextFileW(h, &found));
  FindClose(h);
  return UciErr::Ok;
}

bool UciDir::open_sub(const std::string & name, UciDir & sub) const
{
  sub.close();
  const HANDLE h = CreateFileW((path_ + L'\\' + widen(name)).c_str(), FILE_LIST_DIRECTORY, kShare, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  if (!belongs(h, path_, true)) { CloseHandle(h); return false; }
  sub.handle_ = reinterpret_cast<intptr_t>(h);
  sub.path_ = final_path(h);
  return true;
}

UciErr UciDir::open_file(const std::string & name, bool reads, bool writes, bool create, UciFile & file) const
{
  file.close();
  DWORD access = FILE_READ_ATTRIBUTES;
  if (reads) access |= GENERIC_READ;
  if (writes) access |= GENERIC_WRITE;
  const HANDLE h = CreateFileW((path_ + L'\\' + widen(name)).c_str(), access, kShare, nullptr,
                               create ? CREATE_NEW : OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (h == INVALID_HANDLE_VALUE) return last_error();
  if (!belongs(h, path_, false)) { CloseHandle(h); return UciErr::NoFile; }
  /* Second hard link: may be a file outside */
  BY_HANDLE_FILE_INFORMATION info;
  if (writes && (!GetFileInformationByHandle(h, &info) || info.nNumberOfLinks > 1)) {
    CloseHandle(h);
    return UciErr::Denied;
  }
  file.handle_ = reinterpret_cast<intptr_t>(h);
  return UciErr::Ok;
}

UciErr UciDir::remove(const std::string & name, bool folder) const
{
  const std::wstring path = path_ + L'\\' + widen(name);
  return (folder ? RemoveDirectoryW(path.c_str()) : DeleteFileW(path.c_str())) ? UciErr::Ok : last_error();
}

UciErr UciDir::rename(const std::string & name, const UciDir & to, const std::string & to_name) const
{
  const std::wstring from = path_ + L'\\' + widen(name), dest = to.path_ + L'\\' + widen(to_name);
  return MoveFileExW(from.c_str(), dest.c_str(), 0) ? UciErr::Ok : last_error();
}

UciErr UciDir::make(const std::string & name) const
{
  return CreateDirectoryW((path_ + L'\\' + widen(name)).c_str(), nullptr) ? UciErr::Ok : last_error();
}

} /* namespace usbsid */

#endif /* US_UCI && _WIN32 */

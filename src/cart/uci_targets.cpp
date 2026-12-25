/*
 * USBSID-Player: a cycle exact C64 SID player for USBSID-Pico,
 * command line playback, websites and for embedding on RP2040/RP2350.
 *
 * uci_targets.cpp
 * Commands and replies follow the firmware of an Ultimate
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

#include "cart/uci_targets.h"

#if US_UCI

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

namespace usbsid {

namespace {

enum : data_t { /* DOS commands */
  kIdentify  = 0x01, /* Every target has it */
  kOpen      = 0x02,
  kClose     = 0x03,
  kRead      = 0x04,
  kWrite     = 0x05,
  kSeek      = 0x06,
  kFileInfo  = 0x07,
  kFileStat  = 0x08,
  kDelete    = 0x09,
  kRename    = 0x0a,
  kCopy      = 0x0b,
  kChangeDir = 0x11,
  kGetPath   = 0x12,
  kOpenDir   = 0x13,
  kReadDir   = 0x14,
  kUiPath    = 0x15,
  kMakeDir   = 0x16,
  kHomePath  = 0x17,
  kLoadReu   = 0x21,
  kSaveReu   = 0x22,
  kMount     = 0x23,
  kUnmount   = 0x24,
  kSwapDisk  = 0x25,
  kGetTime   = 0x26,
  kSetTime   = 0x27,
  kLoadRamDisk = 0x41,
  kSaveRamDisk = 0x42,
  kEcho      = 0xf0,
};

enum : data_t { /* Control commands */
  kControlLoadReu  = 0x08,
  kControlSaveReu  = 0x09,
  kControlHardware = 0x28,
};

constexpr char kOk[]             = "00,OK";
constexpr char kDirectoryEmpty[] = "01,DIRECTORY EMPTY";
constexpr char kTruncated[]      = "02,REQUEST TRUNCATED";
constexpr char kUnknown[]        = "21,UNKNOWN COMMAND";
constexpr char kNotInDataMode[]  = "81,NOT IN DATA MODE";
constexpr char kInvalidParams[]  = "81,INVALID PARAMS";
constexpr char kFileNotFound[]   = "82,FILE NOT FOUND";
constexpr char kNoDirectory[]    = "83,NO SUCH DIRECTORY";
constexpr char kNothingToClose[] = "84,NO FILE TO CLOSE";
constexpr char kReuNotEnabled[]  = "84,REU NOT ENABLED";
constexpr char kNoFileOpen[]     = "85,NO FILE OPEN";
constexpr char kReuFile[]        = "85,REU FILE CANNOT BE OPENED";
constexpr char kCannotReadDir[]  = "86,CAN'T READ DIRECTORY";
constexpr char kInternalError[]  = "87,INTERNAL ERROR";
constexpr char kProhibited[]     = "98,FUNCTION PROHIBITED";
constexpr char kNotImplemented[] = "99,FUNCTION NOT IMPLEMENTED";

constexpr size_t kDataBlock = 512;       /* Largest part of a file in one reply */
constexpr size_t kSlice = 0x10000;       /* Long transfers look at their limit in between */
constexpr size_t kMaxReply = 895;        /* Read pointer of the interface stops there */

using Bytes = std::vector<data_t>;

data_t byte_at(const Bytes & b, size_t i) { return (i < b.size()) ? b[i] : 0; }

uint32_t number_at(const Bytes & b, size_t i)
{
  return byte_at(b, i) | (byte_at(b, i + 1) << 8) | (byte_at(b, i + 2) << 16) |
         (static_cast<uint32_t>(byte_at(b, i + 3)) << 24);
}

/** @brief Text up to a 0 or the end of a command */
std::string text_at(const Bytes & b, size_t i)
{
  std::string text;
  while (i < b.size() && b[i] != 0) text += static_cast<char>(b[i++]);
  return text;
}

void set_data(UciReply & reply, const std::string & text)
{
  reply.data.assign(text.begin(), text.begin() + static_cast<long>(std::min(text.size(), kMaxReply)));
}

std::string upper(std::string text)
{
  for (char & c : text) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 0x20);
  }
  return text;
}

/** @brief Address and length of a DOS command for expansion RAM, clipped to the RAM fitted, true if it was */
bool reu_range(const Bytes & b, uint32_t reu_size, uint32_t & at, uint32_t & size)
{
  at = number_at(b, 2) & 0x00ffffff;
  size = number_at(b, 6) & 0x01ffffff;
  if (static_cast<uint64_t>(at) + size <= reu_size) return false;
  size = (at < reu_size) ? reu_size - at : 0;
  return true;
}

/** @brief Fill a block from a file until one of them ends or limit is reached */
UciErr read_block(UciFile & file, UciBlock & block, uint32_t & done, bool & stopped, const UciLimit & limit)
{
  done = 0;
  stopped = false;
  while (done < block.size) {
    if (limit.over()) return UciErr::Timeout;
    if (limit.abort) { stopped = true; break; }
    const size_t part = std::min<size_t>(block.size - done, kSlice);
    size_t got = 0;
    const UciErr err = file.read(block.data.get() + done, part, got);
    done += static_cast<uint32_t>(got);
    if (err != UciErr::Ok) return err;
    if (got != part) break;
  }
  return UciErr::Ok;
}

UciErr write_block(UciFile & file, const data_t * from, uint32_t size, uint32_t & done, const UciLimit & limit)
{
  done = 0;
  while (done < size) {
    if (limit.over()) return UciErr::Timeout;
    const size_t part = std::min<size_t>(size - done, kSlice);
    const UciErr err = file.write(from + done, part);
    if (err != UciErr::Ok) return err;
    done += static_cast<uint32_t>(part);
  }
  return UciErr::Ok;
}

} /* namespace */

bool UciBlock::allocate(uint32_t bytes)
{
  data.reset(new (std::nothrow) data_t[bytes != 0 ? bytes : 1]);
  size = data ? bytes : 0;
  return data != nullptr;
}

bool uci_reu_range(const std::vector<data_t> & bytes, uint32_t reu_size, uint32_t & at, uint32_t & size)
{
  const data_t target = byte_at(bytes, 0) & UciTargets::kTargetMask, command = byte_at(bytes, 1);
  at = size = 0;
  if ((target == UciTargets::kDos1 || target == UciTargets::kDos2) && command == kSaveReu) {
    reu_range(bytes, reu_size, at, size);
  } else if (target == UciTargets::kControl && command == kControlSaveReu && bytes.size() >= 5) {
    size = reu_size;
  }
  return size != 0;
}

/* ---- DOS ---------------------------------------------------------------- */

void UciDos::reset(void)
{
  file_.close();
  path_.clear();
  entries_.clear();
  entry_count_ = entry_ = 0;
  remaining_ = 0;
  reading_ = Reading::Nothing;
}

/** @brief Size, date, time, extension, attributes and name of a file */
void UciDos::info(const UciPath & path, UciReply & reply) const
{
  UciEntry e;
  if (folder_.stat(path, e) != UciErr::Ok) { reply.status = kFileNotFound; return; }
  const uint32_t size = static_cast<uint32_t>(std::min<uint64_t>(e.size, 0xffffffffu));
  const size_t dot = e.name.rfind('.');
  const std::string ext = (dot == std::string::npos) ? "" : e.name.substr(dot + 1, 3);
  std::vector<data_t> & d = reply.data;
  for (unsigned i = 0; i < 4; i++) d.push_back(static_cast<data_t>(size >> (8 * i)));
  for (const uint16_t w : { e.date, e.time }) {
    d.push_back(static_cast<data_t>(w));
    d.push_back(static_cast<data_t>(w >> 8));
  }
  for (size_t i = 0; i < 3; i++) d.push_back(i < ext.size() ? static_cast<data_t>(ext[i]) : 0);
  d.push_back(e.attrib);
  const std::string name = e.name.substr(0, 63);
  d.insert(d.end(), name.begin(), name.end());
}

void UciDos::change_dir(const std::string & to, UciReply & reply)
{
  UciPath path = path_;
  if (!uci_path_follow(path, to) || folder_.list(path, entries_) != UciErr::Ok) {
    entries_.clear();
    reply.status = kNoDirectory;
    return;
  }
  path_ = path;
}

/** @brief Copy a file into another folder under its own name */
UciErr UciDos::copy(const std::string & name, const std::string & to, const UciLimit & limit)
{
  UciPath from = path_, dest = path_;
  if (!uci_path_follow(from, name) || !uci_path_follow(dest, to)) return UciErr::InvalidName;
  UciEntry e;
  UciErr err = folder_.stat(from, e);
  if (err != UciErr::Ok) return err;
  if ((e.attrib & kUciDirectory) != 0) return UciErr::Denied;
  if (!folder_.writable()) return UciErr::WriteProtected;
  if (!dest.empty()) {
    UciEntry d;
    if (folder_.stat(dest, d) != UciErr::Ok || (d.attrib & kUciDirectory) == 0) return UciErr::NoPath;
  }
  dest.push_back(e.name);
  if (dest == from) return UciErr::Ok;

  UciFile in, out;
  err = folder_.open_file(from, UciFolder::kRead, in);
  if (err == UciErr::Ok) err = folder_.open_file(dest, UciFolder::kWrite | UciFolder::kCreateNew, out);
  if (err != UciErr::Ok) return err;
  UciBlock block;
  if (!block.allocate(kSlice)) err = UciErr::NoMemory;
  while (err == UciErr::Ok) {
    size_t got = 0;
    if (limit.over()) { err = UciErr::Timeout; break; }
    err = in.read(block.data.get(), kSlice, got);
    if (err == UciErr::Ok) err = out.write(block.data.get(), got);
    if (got != kSlice) break;
  }
  out.close();
  /* No half copies */
  if (err != UciErr::Ok) folder_.remove(dest);
  return err;
}

void UciDos::load_reu(const UciJob & job, UciReply & reply, const UciLimit & limit)
{
  uint32_t at = 0, size = 0, done = 0;
  bool stopped = false;
  if (reu_range(job.bytes, job.reu_size, at, size)) reply.status = kTruncated;
  UciErr err = UciErr::NoMemory;
  if (reply.reu.allocate(size)) err = read_block(file_, reply.reu, done, stopped, limit);
  if (stopped) reply.status = kTruncated;
  if (err != UciErr::Ok) reply.status = uci_err_text(err);
  reply.reu.size = done;
  reply.reu_at = at;
  char text[64];
  snprintf(text, sizeof(text), "$%06X BYTES LOADED TO REU $%06X", static_cast<unsigned>(done & 0xffffff),
           static_cast<unsigned>(at));
  set_data(reply, text);
}

void UciDos::save_reu(const UciJob & job, UciReply & reply, const UciLimit & limit)
{
  uint32_t at = 0, size = 0, done = 0;
  if (reu_range(job.bytes, job.reu_size, at, size)) reply.status = kTruncated;
  UciErr err = folder_.writable() ? UciErr::NoMemory : UciErr::WriteProtected;
  if (size == 0) err = UciErr::Ok;
  else if (folder_.writable() && job.reu.size == size) err = write_block(file_, job.reu.data.get(), size, done, limit);
  if (err != UciErr::Ok) reply.status = uci_err_text(err);
  char text[64];
  snprintf(text, sizeof(text), "$%06X BYTES SAVED FROM REU $%06X", static_cast<unsigned>(done & 0xffffff),
           static_cast<unsigned>(at));
  set_data(reply, text);
}

void UciDos::command(const UciJob & job, UciReply & reply, const UciLimit & limit)
{
  const Bytes & b = job.bytes;
  const auto done = [&](UciErr err) { reply.status = uci_err_text(err); };
  UciPath path = path_;
  reply.status = kOk;
  reading_ = Reading::Nothing;

  switch (byte_at(b, 1)) {
    case kIdentify:
      set_data(reply, "ULTIMATE-II DOS V1.2");
      break;

    case kOpen:
      file_.close();
      done(uci_path_follow(path, text_at(b, 3)) ? folder_.open_file(path, byte_at(b, 2), file_)
                                                : UciErr::InvalidName);
      break;

    case kClose:
      if (!file_.is_open()) reply.status = kNothingToClose;
      file_.close();
      break;

    case kRead:
      if (!file_.is_open()) { reply.status = kNoFileOpen; break; }
      remaining_ = byte_at(b, 2) | (byte_at(b, 3) << 8);
      reading_ = Reading::File;
      more(reply);
      break;

    case kWrite:
      if (!file_.is_open()) { reply.status = kNoFileOpen; break; }
      if (b.size() > 4) done(file_.write(b.data() + 4, b.size() - 4));
      break;

    case kSeek:
      if (!file_.is_open()) { reply.status = kNoFileOpen; break; }
      done(file_.seek(number_at(b, 2)));
      break;

    case kFileInfo:
      if (!file_.is_open()) { reply.status = kNoFileOpen; break; }
      info(file_.path, reply);
      break;

    case kFileStat:
      if (!uci_path_follow(path, text_at(b, 2))) { reply.status = kFileNotFound; break; }
      info(path, reply);
      break;

    case kDelete:
      done(uci_path_follow(path, text_at(b, 2)) ? folder_.remove(path) : UciErr::InvalidName);
      break;

    case kRename: {
      const std::string from = text_at(b, 2);
      UciPath to = path_;
      const bool ok = uci_path_follow(path, from) && uci_path_follow(to, text_at(b, 3 + from.size()));
      done(ok ? folder_.rename(path, to) : UciErr::InvalidName);
      break;
    }

    case kCopy: {
      const std::string from = text_at(b, 2);
      done(copy(from, text_at(b, 3 + from.size()), limit));
      break;
    }

    case kChangeDir:
      change_dir(text_at(b, 2), reply);
      break;

    case kHomePath:
      change_dir("/", reply);
      reply.status = kOk;
      set_data(reply, uci_path_text(path_));
      break;

    case kGetPath: {
      const std::string text = uci_path_text(path_);
      set_data(reply, path_.empty() ? text : text + "/");
      break;
    }

    case kMakeDir:
      done(uci_path_follow(path, text_at(b, 2)) ? folder_.make_dir(path) : UciErr::InvalidName);
      break;

    case kOpenDir:
      if (folder_.list(path_, entries_) != UciErr::Ok) {
        entries_.clear();
        reply.status = kCannotReadDir;
        break;
      }
      entry_count_ = entries_.size();
      if (entry_count_ == 0) reply.status = kDirectoryEmpty;
      break;

    case kReadDir:
      entry_ = 0;
      reading_ = Reading::Folder;
      more(reply);
      break;

    case kLoadReu:
      if (!file_.is_open()) { reply.status = kNoFileOpen; break; }
      load_reu(job, reply, limit);
      break;

    case kSaveReu:
      if (!file_.is_open()) { reply.status = kNoFileOpen; break; }
      save_reu(job, reply, limit);
      break;

    case kGetTime: {
      static const char * const kDays[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
      const time_t clock = time(nullptr);
      struct tm t = {};
#if defined(_WIN32)
      localtime_s(&t, &clock);
#else
      localtime_r(&clock, &t);
#endif
      const data_t format = byte_at(b, 2);
      if (format > 1) { reply.status = kUnknown; break; }
      char text[64];
      snprintf(text, sizeof(text), "%4d/%02d/%02d %02d:%02d:%02d", 1900 + t.tm_year, t.tm_mon + 1, t.tm_mday,
               t.tm_hour, t.tm_min, t.tm_sec);
      set_data(reply, (format == 1) ? std::string(kDays[t.tm_wday % 7]) + " " + text : text);
      break;
    }

    case kSetTime:
      /* Host clock is not for a C64 program */
      reply.status = kProhibited;
      break;

    case kUiPath:
    case kMount:
    case kUnmount:
    case kSwapDisk:
    case kLoadRamDisk:
    case kSaveRamDisk:
      reply.status = kNotImplemented;
      break;

    case kEcho:
      reply.data = b;
      break;

    default:
      reply.status = kUnknown;
      break;
  }
}

void UciDos::more(UciReply & reply)
{
  switch (reading_) {
    case Reading::File: {
      const size_t want = std::min<size_t>(remaining_, kDataBlock);
      size_t got = 0;
      reply.data.resize(want);
      const UciErr err = file_.read(reply.data.data(), want, got);
      reply.data.resize(got);
      remaining_ -= static_cast<unsigned>(got);
      reply.last = got != want || remaining_ == 0;
      reply.status = (err == UciErr::Ok) ? "" : uci_err_text(err);
      break;
    }

    case Reading::Folder:
      if (entry_ >= entries_.size()) {
        reply.status = kInternalError;
        break;
      }
      reply.data.push_back(entries_[entry_].attrib);
      reply.data.insert(reply.data.end(), entries_[entry_].name.begin(), entries_[entry_].name.end());
      reply.last = ++entry_ == entry_count_;
      reply.status = reply.last ? kOk : "";
      break;

    default:
      reply.status = kNotInDataMode;
      break;
  }
  if (reply.last) reading_ = Reading::Nothing;
}

/* ---- control ------------------------------------------------------------ */

/** @brief Load or save all expansion RAM, names count from the top folder */
void UciTargets::control_reu(const UciJob & job, bool save, UciReply & reply, const UciLimit & limit)
{
  if (job.bytes.size() < 5) { reply.status = kInvalidParams; return; }

  const char * const what = save ? "REU SAVE" : "REU LOAD";
  const std::string name = text_at(job.bytes, 2);
  UciPath path;
  int32_t result = 0;
  std::string text;
  if (job.reu_size == 0) {
    result = -2;
    reply.status = kReuNotEnabled;
  } else {
    UciFile file;
    UciErr err = uci_path_follow(path, name) ? UciErr::Ok : UciErr::InvalidName;
    if (err == UciErr::Ok && save && !folder.writable()) {
      err = folder.is_open() ? UciErr::WriteProtected : UciErr::NoFilesystem;
    }
    uint8_t mode = UciFolder::kRead;
    if (save) mode = UciFolder::kWrite | UciFolder::kCreateNew;
    UciEntry old;
    if (err == UciErr::Ok && save && folder.stat(path, old) == UciErr::Ok && (old.attrib & kUciDirectory) == 0) {
      /* A file of that name becomes the backup, a backup is written over */
      UciPath backup = path;
      std::string & last = backup.back();
      last = last.substr(0, last.rfind('.')) + ".bu";
      if (upper(last) == upper(path.back())) {
        mode = UciFolder::kWrite | UciFolder::kCreateAlways;
      } else {
        if (folder.stat(backup, old) == UciErr::Ok && (old.attrib & kUciDirectory) == 0) folder.remove(backup);
        err = folder.rename(path, backup);
      }
    }
    if (err == UciErr::Ok) err = folder.open_file(path, mode, file);
    if (err != UciErr::Ok) {
      result = -1;
      reply.status = kReuFile;
      text = std::string(what) + ": FAILED TO OPEN " + uci_path_text(path) + ": " + uci_err_text(err);
    } else {
      uint32_t done = 0;
      bool stopped = false;
      if (save) {
        err = (job.reu.size == job.reu_size) ? write_block(file, job.reu.data.get(), job.reu.size, done, limit)
                                             : UciErr::NoMemory;
      } else {
        err = reply.reu.allocate(job.reu_size) ? read_block(file, reply.reu, done, stopped, limit) : UciErr::NoMemory;
        reply.reu.size = done;
      }
      if (err != UciErr::Ok) reply.status = uci_err_text(err);
      result = static_cast<int32_t>(done);
      char count[64];
      snprintf(count, sizeof(count), save ? ": SAVED %u BYTES FROM $%06X TO " : ": LOADED %u BYTES TO $%06X FROM ",
               static_cast<unsigned>(done), 0u);
      text = what + (count + uci_path_text(path));
    }
  }
  const uint32_t n = static_cast<uint32_t>(result);
  std::string data;
  for (unsigned i = 0; i < 4; i++) data += static_cast<char>(n >> (8 * i));
  set_data(reply, data + upper(text));
}

void UciTargets::control(const UciJob & job, UciReply & reply, const UciLimit & limit)
{
  const Bytes & b = job.bytes;
  reply.status = kOk;
  switch (byte_at(b, 1)) {
    case kIdentify:
      set_data(reply, "CONTROL TARGET V1.1");
      break;

    case kControlLoadReu:
    case kControlSaveReu:
      control_reu(job, b[1] == kControlSaveReu, reply, limit);
      break;

    case kControlHardware:
      switch (byte_at(b, 2)) {
        case 0:
          /* Speed registers come with an Ultimate 64 only */
          set_data(reply, job.turbo ? "Ultimate 64-II" : "Ultimate II+");
          break;
        case 1:
          reply.data.push_back(static_cast<data_t>(job.sids.size()));
          for (const addr_t base : job.sids) {
            const data_t frame[] = { static_cast<data_t>(base), static_cast<data_t>(base >> 8), 0, 0,
                                     static_cast<data_t>(job.turbo ? 0x82 : 0x01) };
            reply.data.insert(reply.data.end(), frame, frame + sizeof(frame));
          }
          break;
        default:
          reply.status = kInvalidParams;
          break;
      }
      break;

    default:
      reply.status = kUnknown;
      break;
  }
}

/* ---- all ---------------------------------------------------------------- */

void UciTargets::reset(void)
{
  dos1_.reset();
  dos2_.reset();
  target_ = 0;
}

void UciTargets::run(const UciJob & job, UciReply & reply, const UciLimit & limit)
{
  if (!job.more) {
    if (job.bytes.empty()) return;
    target_ = job.bytes[0] & kTargetMask;
  }
  switch (target_) {
    case kDos1:
    case kDos2: {
      UciDos & dos = (target_ == kDos1) ? dos1_ : dos2_;
      if (job.more) dos.more(reply);
      else dos.command(job, reply, limit);
      break;
    }
    case kControl:
      control(job, reply, limit);
      break;
    default:
      /* What an Ultimate answers for a target it does not have */
      if (byte_at(job.bytes, 1) == kIdentify) {
        set_data(reply, "NO TARGET");
        reply.status = kOk;
      } else {
        reply.status = kUnknown;
      }
      break;
  }
}

} /* namespace usbsid */

#endif /* US_UCI */

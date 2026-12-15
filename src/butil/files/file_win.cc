// Copyright (c) 2012 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "butil/files/file.h"

#include <windows.h>
#include <io.h>

#include "butil/files/file_path.h"
#include "butil/logging.h"
#include "butil/threading/thread_restrictions.h"

namespace butil {

namespace {

// Using larger than default value increases buffer size but reduces number
// of reads.
const DWORD kFileBufferSize = 0x10000;

HANDLE OpenFileHandle(const FilePath& name, uint32_t flags) {
  DWORD access = 0;
  if (flags & File::FLAG_READ) {
    access |= GENERIC_READ;
  }
  if (flags & File::FLAG_WRITE) {
    access |= GENERIC_WRITE | GENERIC_READ;
  }
  if (flags & File::FLAG_WRITE_ATTRIBUTES) {
    access |= FILE_WRITE_ATTRIBUTES;
  }
  if (flags & File::FLAG_APPEND) {
    access |= FILE_APPEND_DATA;
  }

  DWORD share_mode = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
  if (flags & File::FLAG_EXCLUSIVE_READ) {
    share_mode &= ~FILE_SHARE_READ;
  }
  if (flags & File::FLAG_EXCLUSIVE_WRITE) {
    share_mode &= ~FILE_SHARE_WRITE;
  }
  if (!(flags & File::FLAG_SHARE_DELETE)) {
    share_mode &= ~FILE_SHARE_DELETE;
  }

  DWORD disposition = 0;
  if (flags & File::FLAG_OPEN) {
    disposition = OPEN_EXISTING;
  } else if (flags & File::FLAG_CREATE) {
    disposition = CREATE_NEW;
  } else if (flags & File::FLAG_OPEN_ALWAYS) {
    disposition = OPEN_ALWAYS;
  } else if (flags & File::FLAG_CREATE_ALWAYS) {
    disposition = CREATE_ALWAYS;
  } else if (flags & File::FLAG_OPEN_TRUNCATED) {
    disposition = TRUNCATE_EXISTING;
  }
  if (disposition == 0) {
    NOTREACHED();
    return INVALID_HANDLE_VALUE;
  }

  DWORD attributes = FILE_ATTRIBUTE_NORMAL;
  if (flags & File::FLAG_TEMPORARY) {
    attributes |= FILE_ATTRIBUTE_TEMPORARY;
  }
  if (flags & File::FLAG_HIDDEN) {
    attributes |= FILE_ATTRIBUTE_HIDDEN;
  }
  if (flags & File::FLAG_BACKUP_SEMANTICS) {
    attributes |= FILE_FLAG_BACKUP_SEMANTICS;
  }
  if (flags & File::FLAG_ASYNC) {
    attributes |= FILE_FLAG_OVERLAPPED;
  }
  if (flags & File::FLAG_DELETE_ON_CLOSE) {
    attributes |= FILE_FLAG_DELETE_ON_CLOSE;
  }

  return ::CreateFileW(name.value().c_str(), access, share_mode, nullptr,
                       disposition, attributes, nullptr);
}

OVERLAPPED MakeOverlapped(int64_t offset) {
  OVERLAPPED ov;
  memset(&ov, 0, sizeof(ov));
  ov.Offset = static_cast<DWORD>(static_cast<uint64_t>(offset) & 0xffffffffu);
  ov.OffsetHigh = static_cast<DWORD>(static_cast<uint64_t>(offset) >> 32);
  return ov;
}

// Reads at most |size| bytes starting at |offset|. Returns the number of bytes
// read, 0 on EOF, or -1 on error.
int ReadFileAt(HANDLE handle, char* data, int size, int64_t offset) {
  if (offset < 0) {
    return -1;
  }
  OVERLAPPED ov = MakeOverlapped(offset);
  DWORD bytes_read = 0;
  if (!::ReadFile(handle, data, static_cast<DWORD>(size), &bytes_read, &ov)) {
    return -1;
  }
  return static_cast<int>(bytes_read);
}

int WriteFileAt(HANDLE handle, const char* data, int size, int64_t offset) {
  if (offset < 0) {
    return -1;
  }
  OVERLAPPED ov = MakeOverlapped(offset);
  DWORD bytes_written = 0;
  if (!::WriteFile(handle, data, static_cast<DWORD>(size), &bytes_written, &ov)) {
    return -1;
  }
  return static_cast<int>(bytes_written);
}

}  // namespace

void File::InitializeUnsafe(const FilePath& name, uint32_t flags) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(!IsValid());

  created_ = false;
  async_ = (flags & FLAG_ASYNC) == FLAG_ASYNC;

  HANDLE handle = OpenFileHandle(name, flags);
  if (handle == INVALID_HANDLE_VALUE) {
    error_details_ = OSErrorToFileError(::GetLastError());
    return;
  }

  if (flags & (FLAG_CREATE | FLAG_CREATE_ALWAYS | FLAG_OPEN_ALWAYS)) {
    created_ = (::GetLastError() != ERROR_ALREADY_EXISTS);
  }

  error_details_ = FILE_OK;
  file_.reset(handle);
}

bool File::IsValid() const {
  return file_.is_valid();
}

PlatformFile File::GetPlatformFile() const {
  return file_.get();
}

PlatformFile File::TakePlatformFile() {
  return file_.release();
}

void File::Close() {
  if (!IsValid()) {
    return;
  }
  butil::ThreadRestrictions::AssertIOAllowed();
  file_.reset(nullptr);
}

int64_t File::Seek(Whence whence, int64_t offset) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());

  LARGE_INTEGER distance;
  distance.QuadPart = offset;
  LARGE_INTEGER new_offset;
  if (!::SetFilePointerEx(file_.get(), distance, &new_offset,
                          static_cast<DWORD>(whence))) {
    return -1;
  }
  return new_offset.QuadPart;
}

int File::Read(int64_t offset, char* data, int size) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  if (size < 0) {
    return -1;
  }

  int bytes_read = 0;
  int rv;
  do {
    rv = ReadFileAt(file_.get(), data + bytes_read, size - bytes_read,
                    offset + bytes_read);
    if (rv <= 0) {
      break;
    }
    bytes_read += rv;
  } while (bytes_read < size);

  return bytes_read ? bytes_read : rv;
}

int File::ReadAtCurrentPos(char* data, int size) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  if (size < 0) {
    return -1;
  }

  int bytes_read = 0;
  int rv;
  do {
    DWORD chunk = 0;
    if (!::ReadFile(file_.get(), data + bytes_read,
                    static_cast<DWORD>(size - bytes_read), &chunk, nullptr)) {
      rv = -1;
    } else {
      rv = static_cast<int>(chunk);
    }
    if (rv <= 0) {
      break;
    }
    bytes_read += rv;
  } while (bytes_read < size);

  return bytes_read ? bytes_read : rv;
}

int File::ReadNoBestEffort(int64_t offset, char* data, int size) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  if (size < 0) {
    return -1;
  }
  return ReadFileAt(file_.get(), data, size, offset);
}

int File::ReadAtCurrentPosNoBestEffort(char* data, int size) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  if (size < 0) {
    return -1;
  }
  DWORD chunk = 0;
  if (!::ReadFile(file_.get(), data, static_cast<DWORD>(size), &chunk,
                  nullptr)) {
    return -1;
  }
  return static_cast<int>(chunk);
}

int File::Write(int64_t offset, const char* data, int size) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  if (size < 0) {
    return -1;
  }

  int bytes_written = 0;
  int rv;
  do {
    rv = WriteFileAt(file_.get(), data + bytes_written, size - bytes_written,
                     offset + bytes_written);
    if (rv <= 0) {
      break;
    }
    bytes_written += rv;
  } while (bytes_written < size);

  return bytes_written ? bytes_written : rv;
}

int File::WriteAtCurrentPos(const char* data, int size) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  if (size < 0) {
    return -1;
  }

  int bytes_written = 0;
  int rv;
  do {
    DWORD chunk = 0;
    if (!::WriteFile(file_.get(), data + bytes_written,
                     static_cast<DWORD>(size - bytes_written), &chunk,
                     nullptr)) {
      rv = -1;
    } else {
      rv = static_cast<int>(chunk);
    }
    if (rv <= 0) {
      break;
    }
    bytes_written += rv;
  } while (bytes_written < size);

  return bytes_written ? bytes_written : rv;
}

int File::WriteAtCurrentPosNoBestEffort(const char* data, int size) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  if (size < 0) {
    return -1;
  }
  DWORD chunk = 0;
  if (!::WriteFile(file_.get(), data, static_cast<DWORD>(size), &chunk,
                   nullptr)) {
    return -1;
  }
  return static_cast<int>(chunk);
}

int64_t File::GetLength() {
  DCHECK(IsValid());
  LARGE_INTEGER size;
  if (!::GetFileSizeEx(file_.get(), &size)) {
    return -1;
  }
  return size.QuadPart;
}

bool File::SetLength(int64_t length) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());

  LARGE_INTEGER distance;
  distance.QuadPart = length;
  if (!::SetFilePointerEx(file_.get(), distance, nullptr, FILE_BEGIN)) {
    return false;
  }
  return ::SetEndOfFile(file_.get()) != FALSE;
}

bool File::Flush() {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());
  return ::FlushFileBuffers(file_.get()) != FALSE;
}

bool File::SetTimes(Time last_access_time, Time last_modified_time) {
  butil::ThreadRestrictions::AssertIOAllowed();
  DCHECK(IsValid());

  FILETIME access_time = last_access_time.ToFileTime();
  FILETIME modify_time = last_modified_time.ToFileTime();
  return ::SetFileTime(file_.get(), nullptr, &access_time, &modify_time) != FALSE;
}

bool File::GetInfo(Info* info) {
  DCHECK(IsValid());

  BY_HANDLE_FILE_INFORMATION file_info;
  if (!::GetFileInformationByHandle(file_.get(), &file_info)) {
    return false;
  }

  LARGE_INTEGER size;
  size.HighPart = static_cast<LONG>(file_info.nFileSizeHigh);
  size.LowPart = file_info.nFileSizeLow;
  info->size = size.QuadPart;
  info->is_directory =
      (file_info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  info->is_symbolic_link =
      (file_info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  info->creation_time = Time::FromFileTime(file_info.ftCreationTime);
  info->last_accessed = Time::FromFileTime(file_info.ftLastAccessTime);
  info->last_modified = Time::FromFileTime(file_info.ftLastWriteTime);
  return true;
}

File::Error File::Lock() {
  DCHECK(IsValid());
  return ::LockFile(file_.get(), 0, 0, MAXDWORD, MAXDWORD)
             ? FILE_OK
             : OSErrorToFileError(::GetLastError());
}

File::Error File::Unlock() {
  DCHECK(IsValid());
  return ::UnlockFile(file_.get(), 0, 0, MAXDWORD, MAXDWORD)
             ? FILE_OK
             : OSErrorToFileError(::GetLastError());
}

// static
File::Error File::OSErrorToFileError(DWORD last_error) {
  switch (last_error) {
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
      return FILE_ERROR_IN_USE;
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
      return FILE_ERROR_EXISTS;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
      return FILE_ERROR_NOT_FOUND;
    case ERROR_ACCESS_DENIED:
      return FILE_ERROR_ACCESS_DENIED;
    case ERROR_TOO_MANY_OPEN_FILES:
      return FILE_ERROR_TOO_MANY_OPENED;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
      return FILE_ERROR_NO_MEMORY;
    case ERROR_HANDLE_DISK_FULL:
    case ERROR_DISK_FULL:
      return FILE_ERROR_NO_SPACE;
    case ERROR_DIRECTORY:
      return FILE_ERROR_NOT_A_DIRECTORY;
    default:
      return FILE_ERROR_FAILED;
  }
}

void File::SetPlatformFile(PlatformFile file) {
  DCHECK(!file_.is_valid());
  file_.reset(file);
}

}  // namespace butil

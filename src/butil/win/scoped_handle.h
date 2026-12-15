// Copyright (c) 2012 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef BUTIL_WIN_SCOPED_HANDLE_H_
#define BUTIL_WIN_SCOPED_HANDLE_H_

#include <windows.h>

#include "butil/basictypes.h"

namespace butil {
namespace win {

// Manages the lifetime of a Windows HANDLE. The handle is closed with
// CloseHandle() when the object leaves scope. A null handle or
// INVALID_HANDLE_VALUE is treated as "not holding a resource".
class ScopedHandle {
 public:
  ScopedHandle() : handle_(NULL) {}
  explicit ScopedHandle(HANDLE handle) : handle_(NULL) { reset(handle); }
  ~ScopedHandle() { Close(); }

  // Move-only, so ownership of the handle is never duplicated.
  ScopedHandle(ScopedHandle&& other) : handle_(other.release()) {}
  ScopedHandle& operator=(ScopedHandle&& other) {
    if (this != &other) {
      reset(other.release());
    }
    return *this;
  }

  bool is_valid() const {
    return handle_ != NULL && handle_ != INVALID_HANDLE_VALUE;
  }

  HANDLE get() const { return handle_; }

  // Returns the handle and gives up ownership.
  HANDLE release() {
    HANDLE handle = handle_;
    handle_ = NULL;
    return handle;
  }

  void reset(HANDLE handle) {
    if (handle == handle_) {
      return;
    }
    Close();
    handle_ = (handle == INVALID_HANDLE_VALUE ? NULL : handle);
  }

  // This is a low-level function; prefer reset().
  void Set(HANDLE new_handle) { reset(new_handle); }

 private:
  void Close() {
    if (is_valid()) {
      ::CloseHandle(handle_);
    }
    handle_ = NULL;
  }

  HANDLE handle_;

  DISALLOW_COPY_AND_ASSIGN(ScopedHandle);
};

}  // namespace win
}  // namespace butil

#endif  // BUTIL_WIN_SCOPED_HANDLE_H_

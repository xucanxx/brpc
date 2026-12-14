// Copyright (c) 2011 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Windows implementation of butil::ConditionVariable.
//
// The POSIX implementation (condition_variable_posix.cc) waits on a
// pthread_cond_t paired with the raw pthread_mutex_t behind the user's
// butil::Mutex.  On Windows the same Mutex is backed by a CRITICAL_SECTION
// (see butil/synchronization/lock.h), so the natural counterpart is a
// CONDITION_VARIABLE waited on with SleepConditionVariableCS.  That is what
// ConditionVarImpl below does; the header keeps holding it through an opaque
// pointer so that lock.h does not have to expose <windows.h>.
//
// Waits have to be retried by the caller anyway (spurious wakeups are allowed
// by SleepConditionVariableCS just as they are by pthread_cond_wait), so the
// only thing ConditionVarImpl owes the caller is that the lock is released
// while sleeping and reacquired before returning -- which the Win32 API does
// atomically, exactly like pthread_cond_wait.

#include "butil/synchronization/condition_variable.h"

#include <windows.h>
#include <errno.h>

#include "butil/logging.h"
#include "butil/synchronization/lock.h"
#include "butil/threading/thread_restrictions.h"
#include "butil/time/time.h"

namespace butil {

namespace {

// SleepConditionVariableCS takes a DWORD of milliseconds.  Cap the wait so a
// huge (or negative) relative timeout can never wrap around into INFINITE.
const int64_t kMaxTimeoutMillis = 0x7FFFFFFF;

DWORD RelativeMicrosToMillis(int64_t usecs) {
  if (usecs <= 0) {
    return 0;
  }
  // Round up so a sub-millisecond timeout still yields a real wait.
  int64_t millis = (usecs + 999) / 1000;
  if (millis > kMaxTimeoutMillis) {
    millis = kMaxTimeoutMillis;
  }
  return static_cast<DWORD>(millis);
}

}  // namespace

class ConditionVarImpl {
 public:
  explicit ConditionVarImpl(Mutex* user_lock)
      : user_cs_(user_lock->native_handle()) {
    ::InitializeConditionVariable(&cv_);
  }

  ~ConditionVarImpl() {}

  void Wait() {
    ::SleepConditionVariableCS(&cv_, user_cs_, INFINITE);
  }

  void TimedWait(const TimeDelta& max_time) {
    ::SleepConditionVariableCS(
        &cv_, user_cs_,
        RelativeMicrosToMillis(max_time.InMicroseconds()));
  }

  void Broadcast() { ::WakeAllConditionVariable(&cv_); }

  void Signal() { ::WakeConditionVariable(&cv_); }

 private:
  CONDITION_VARIABLE cv_;
  CRITICAL_SECTION* user_cs_;

  DISALLOW_COPY_AND_ASSIGN(ConditionVarImpl);
};

ConditionVariable::ConditionVariable(Mutex* user_lock)
    : impl_(new ConditionVarImpl(user_lock)) {
}

ConditionVariable::~ConditionVariable() {
  delete impl_;
  impl_ = NULL;
}

void ConditionVariable::Wait() {
  butil::ThreadRestrictions::AssertWaitAllowed();
  impl_->Wait();
}

void ConditionVariable::TimedWait(const TimeDelta& max_time) {
  butil::ThreadRestrictions::AssertWaitAllowed();
  impl_->TimedWait(max_time);
}

void ConditionVariable::Broadcast() {
  impl_->Broadcast();
}

void ConditionVariable::Signal() {
  impl_->Signal();
}

}  // namespace butil

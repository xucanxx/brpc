// Licensed to the Apache Software Foundation (ASF) under one
// or more contributor license agreements.  See the NOTICE file
// distributed with this work for additional information
// regarding copyright ownership.  The ASF licenses this file
// to you under the Apache License, Version 2.0 (the
// "License"); you may not use this file except in compliance
// with the License.  You may obtain a copy of the License at
//
//   http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing,
// software distributed under the License is distributed on an
// "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
// KIND, either express or implied.  See the License for the
// specific language governing permissions and limitations
// under the License.

// POSIX threads emulated on top of the Win32 synchronization primitives.
//
// The type mapping follows one rule: every pthread type is a plain Win32
// object so that static initialisers remain constant expressions and no
// constructor/destructor has to run before main():
//
//   pthread_mutex_t   -> SRWLOCK              (PTHREAD_MUTEX_INITIALIZER = {0})
//   pthread_cond_t    -> CONDITION_VARIABLE   (PTHREAD_COND_INITIALIZER  = {0})
//   pthread_rwlock_t  -> struct, see below    (PTHREAD_RWLOCK_INITIALIZER = {0,...})
//   pthread_spinlock_t-> SRWLOCK
//   pthread_once_t    -> INIT_ONCE            (PTHREAD_ONCE_INIT = {0})
//   pthread_t         -> DWORD                (thread id, an integer)
//   pthread_key_t     -> DWORD                (index into an FLS-backed table)
//
// pthread_mutex_t is SRWLOCK and not CRITICAL_SECTION on purpose: a
// CONDITION_VARIABLE can only be waited on with SleepConditionVariableSRW when
// the associated mutex is an SRWLOCK. butil::Mutex uses CRITICAL_SECTION and is
// served by butil/synchronization/condition_variable_win.cc instead.
//
// pthread_t is an integer because brpc compares it, hashes it, prints it and
// initialises it to 0 (e.g. "pthread_t _thread;" in bthread/timer_thread.h).

#ifndef BUTIL_WIN32_PTHREAD_H_
#define BUTIL_WIN32_PTHREAD_H_

// Must come first: pulls in winsock2.h/windows.h before anything is #defined.
#include "butil/win32/butil_win_port.h"

#include <errno.h>
#include <time.h>

#ifndef __BEGIN_DECLS
#define __BEGIN_DECLS
#define __END_DECLS
#define BUTIL_WIN_DEFINED_DECLS_MACROS 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------
typedef DWORD pthread_t;
typedef DWORD pthread_key_t;
typedef SRWLOCK pthread_mutex_t;
// Not a bare SRWLOCK: butil/scoped_lock.h specialises std::lock_guard and
// std::unique_lock for both pthread_mutex_t and pthread_spinlock_t, and two
// explicit specialisations of the same type are ill-formed. A distinct wrapper
// keeps them apart while still being a plain SRWLOCK underneath.
typedef struct pthread_spinlock_t { SRWLOCK lock; } pthread_spinlock_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef INIT_ONCE pthread_once_t;
typedef int pthread_mutexattr_t;

// SRWLOCK cannot tell whether the caller holds it shared or exclusive, so
// pthread_rwlock_unlock() needs that state recorded explicitly. That forbids a
// bare SRWLOCK typedef here.
typedef struct pthread_rwlock_t {
    SRWLOCK lock;                  // guards every field below
    CONDITION_VARIABLE readers_cv;
    CONDITION_VARIABLE writers_cv;
    int readers;                   // number of shared holders
    int writer_active;             // 1 while an exclusive holder owns the lock
    int writers_waiting;
    DWORD writer_tid;              // which thread is the exclusive holder
} pthread_rwlock_t;

typedef struct pthread_attr_t {
    size_t stacksize;
    int detachstate;
} pthread_attr_t;

// Only the type has to exist; scheduling is not enforced on Windows.
struct sched_param {
    int sched_priority;
};

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
#define PTHREAD_MUTEX_INITIALIZER   SRWLOCK_INIT
#define PTHREAD_COND_INITIALIZER    CONDITION_VARIABLE_INIT
#define PTHREAD_ONCE_INIT           INIT_ONCE_STATIC_INIT
// One initialiser entry per pthread_rwlock_t member, all zero.
#define PTHREAD_RWLOCK_INITIALIZER  { SRWLOCK_INIT, CONDITION_VARIABLE_INIT, \
                                      CONDITION_VARIABLE_INIT, 0, 0, 0, 0 }

#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1

#define PTHREAD_MUTEX_NORMAL     0
#define PTHREAD_MUTEX_DEFAULT    0
#define PTHREAD_MUTEX_RECURSIVE  1
#define PTHREAD_MUTEX_ERRORCHECK 2

#define PTHREAD_PROCESS_PRIVATE 0
#define PTHREAD_PROCESS_SHARED  1

// POSIX guarantees at least 4; the FLS-based key implementation below only
// re-runs a destructor once, but bthread/key.cpp uses this as a loop bound.
#define PTHREAD_DESTRUCTOR_ITERATIONS 4

// ---------------------------------------------------------------------------
// Threads
// ---------------------------------------------------------------------------
int pthread_create(pthread_t* thread, const pthread_attr_t* attr,
                   void* (*start_routine)(void*), void* arg);
int pthread_join(pthread_t thread, void** retval);
int pthread_detach(pthread_t thread);

// Also defined as butil_win_pthread_exit so the definition can live in
// pthread_win.cpp next to the handle bookkeeping.
__declspec(noreturn) void pthread_exit(void* retval);

pthread_t pthread_self(void);
int pthread_equal(pthread_t t1, pthread_t t2);
int pthread_once(pthread_once_t* once_control, void (*init_routine)(void));

int pthread_setname_np(pthread_t thread, const char* name);
int pthread_yield(void);

// Not supported on Windows: brpc only uses these to interrupt a thread blocked
// in a syscall (Linux signals) or to pin/prioritise a bthread worker. They are
// accepted and ignored so that the surrounding code compiles unchanged.
int pthread_kill(pthread_t thread, int sig);
int pthread_sigqueue(pthread_t thread, int sig, const void* value);
int pthread_atfork(void (*prepare)(void), void (*parent)(void),
                   void (*child)(void));
int pthread_setschedparam(pthread_t thread, int policy,
                          const struct sched_param* param);
int pthread_setaffinity_np(pthread_t thread, size_t cpusetsize,
                           const void* cpuset);

// ---------------------------------------------------------------------------
// Attributes
// ---------------------------------------------------------------------------
static __inline int pthread_attr_init(pthread_attr_t* attr) {
    attr->stacksize = 0;
    attr->detachstate = PTHREAD_CREATE_JOINABLE;
    return 0;
}
static __inline int pthread_attr_destroy(pthread_attr_t* attr) {
    (void)attr;
    return 0;
}
static __inline int pthread_attr_setdetachstate(pthread_attr_t* attr, int state) {
    attr->detachstate = state;
    return 0;
}
static __inline int pthread_attr_getdetachstate(const pthread_attr_t* attr,
                                                int* state) {
    *state = attr->detachstate;
    return 0;
}
static __inline int pthread_attr_setstacksize(pthread_attr_t* attr, size_t size) {
    attr->stacksize = size;
    return 0;
}
static __inline int pthread_attr_getstacksize(const pthread_attr_t* attr,
                                              size_t* size) {
    *size = attr->stacksize;
    return 0;
}
// Only reachable from the ASAN-only stack-overflow detector in
// bthread/task_group.cpp; the Win32 thread stack cannot be queried portably.
int pthread_attr_getstack(const pthread_attr_t* attr, void** stackaddr,
                          size_t* stacksize);
int pthread_getattr_np(pthread_t thread, pthread_attr_t* attr);

// ---------------------------------------------------------------------------
// Mutexes (SRWLOCK, exclusive mode)
// ---------------------------------------------------------------------------
static __inline int pthread_mutex_init(pthread_mutex_t* mutex,
                                       const pthread_mutexattr_t* attr) {
    (void)attr;
    InitializeSRWLock(mutex);
    return 0;
}
static __inline int pthread_mutex_destroy(pthread_mutex_t* mutex) {
    (void)mutex;
    return 0;
}
static __inline int pthread_mutex_lock(pthread_mutex_t* mutex) {
    AcquireSRWLockExclusive(mutex);
    return 0;
}
static __inline int pthread_mutex_trylock(pthread_mutex_t* mutex) {
    return TryAcquireSRWLockExclusive(mutex) ? 0 : EBUSY;
}
static __inline int pthread_mutex_unlock(pthread_mutex_t* mutex) {
    ReleaseSRWLockExclusive(mutex);
    return 0;
}
int pthread_mutex_timedlock(pthread_mutex_t* mutex,
                            const struct timespec* abstime);

static __inline int pthread_mutexattr_init(pthread_mutexattr_t* attr) {
    *attr = PTHREAD_MUTEX_NORMAL;
    return 0;
}
static __inline int pthread_mutexattr_destroy(pthread_mutexattr_t* attr) {
    (void)attr;
    return 0;
}
static __inline int pthread_mutexattr_settype(pthread_mutexattr_t* attr, int type) {
    *attr = type;
    return 0;
}
static __inline int pthread_mutexattr_gettype(const pthread_mutexattr_t* attr,
                                              int* type) {
    *type = *attr;
    return 0;
}

// ---------------------------------------------------------------------------
// Read/write locks. A plain SRWLOCK would suffice for the lock itself, but
// pthread_rwlock_unlock() must know whether the caller came in shared or
// exclusive, which SRWLOCK cannot report. The rwlock is therefore a small
// reader/writer lock over an SRWLOCK plus two condition variables.
// ---------------------------------------------------------------------------
int pthread_rwlock_init(pthread_rwlock_t* lock, const void* attr);
int pthread_rwlock_destroy(pthread_rwlock_t* lock);
int pthread_rwlock_rdlock(pthread_rwlock_t* lock);
int pthread_rwlock_wrlock(pthread_rwlock_t* lock);
int pthread_rwlock_unlock(pthread_rwlock_t* lock);
int pthread_rwlock_tryrdlock(pthread_rwlock_t* lock);
int pthread_rwlock_trywrlock(pthread_rwlock_t* lock);
static __inline int pthread_spin_init(pthread_spinlock_t* lock, int pshared) {
    if (pshared != PTHREAD_PROCESS_PRIVATE) {
        return EINVAL;
    }
    InitializeSRWLock(&lock->lock);
    return 0;
}
static __inline int pthread_spin_destroy(pthread_spinlock_t* lock) {
    (void)lock;
    return 0;
}
static __inline int pthread_spin_lock(pthread_spinlock_t* lock) {
    AcquireSRWLockExclusive(&lock->lock);
    return 0;
}
static __inline int pthread_spin_trylock(pthread_spinlock_t* lock) {
    // scoped_lock.h relies on 0 meaning "acquired".
    return TryAcquireSRWLockExclusive(&lock->lock) ? 0 : EBUSY;
}
static __inline int pthread_spin_unlock(pthread_spinlock_t* lock) {
    ReleaseSRWLockExclusive(&lock->lock);
    return 0;
}

// ---------------------------------------------------------------------------
// Condition variables. Waits require the mutex to be held exclusively, which
// is exactly what pthread_mutex_lock() above does.
// ---------------------------------------------------------------------------
static __inline int pthread_cond_init(pthread_cond_t* cond, const void* attr) {
    (void)attr;
    InitializeConditionVariable(cond);
    return 0;
}
static __inline int pthread_cond_destroy(pthread_cond_t* cond) {
    (void)cond;
    return 0;
}
static __inline int pthread_cond_wait(pthread_cond_t* cond,
                                      pthread_mutex_t* mutex) {
    if (!SleepConditionVariableSRW(cond, mutex, INFINITE, 0)) {
        return EINVAL;
    }
    return 0;
}
static __inline int pthread_cond_signal(pthread_cond_t* cond) {
    WakeConditionVariable(cond);
    return 0;
}
static __inline int pthread_cond_broadcast(pthread_cond_t* cond) {
    WakeAllConditionVariable(cond);
    return 0;
}
int pthread_cond_timedwait(pthread_cond_t* cond, pthread_mutex_t* mutex,
                           const struct timespec* abstime);

// ---------------------------------------------------------------------------
// Thread-local storage. pthread_key_t is an FLS index so that per-thread
// destructors (butil/thread_local.cpp, butil/logging.cc) run on thread exit.
// ---------------------------------------------------------------------------
int pthread_key_create(pthread_key_t* key, void (*destructor)(void*));
int pthread_key_delete(pthread_key_t key);
void* pthread_getspecific(pthread_key_t key);
int pthread_setspecific(pthread_key_t key, const void* value);

#ifdef __cplusplus
}  // extern "C"
#endif

#ifdef BUTIL_WIN_DEFINED_DECLS_MACROS
#undef __BEGIN_DECLS
#undef __END_DECLS
#undef BUTIL_WIN_DEFINED_DECLS_MACROS
#endif

#endif  // BUTIL_WIN32_PTHREAD_H_

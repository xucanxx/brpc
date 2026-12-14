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

// Out-of-line part of the pthread emulation declared in
// butil/win32/pthread.h. Only the functions that cannot be expressed as a
// single Win32 call live here: thread lifecycle (handle bookkeeping), timed
// waits, read/write locks and thread-local storage with destructors.

#include "butil/win32/pthread.h"

#include <process.h>

#include <map>

namespace {

// ---------------------------------------------------------------------------
// Thread lifecycle
//
// _beginthreadex() gives us a HANDLE and a thread id, but pthread_join() only
// receives the id and the start routine returns void* while the Win32 exit
// code is a 32-bit unsigned. Both problems are solved by allocating a record
// per thread: the id maps to it, and the trampoline stores the return value
// into it before the thread ends.
// ---------------------------------------------------------------------------
struct ThreadEntry {
    void* (*start_routine)(void*);
    void* arg;
    void* retval;
    HANDLE handle;
    DWORD tid;
    bool detached;
    bool finished;
};

SRWLOCK g_threads_lock = SRWLOCK_INIT;

std::map<DWORD, ThreadEntry*>& Threads() {
    // Function-local static: initialised on first use, thread-safe.
    static std::map<DWORD, ThreadEntry*> instance;
    return instance;
}

unsigned __stdcall ThreadTrampoline(void* p) {
    ThreadEntry* e = static_cast<ThreadEntry*>(p);
    void* retval = e->start_routine(e->arg);

    AcquireSRWLockExclusive(&g_threads_lock);
    e->retval = retval;
    e->finished = true;
    if (e->detached) {
        Threads().erase(e->tid);
        CloseHandle(e->handle);
        delete e;
        e = NULL;
    }
    ReleaseSRWLockExclusive(&g_threads_lock);
    return 0;
}

ThreadEntry* FindThread(DWORD tid) {
    std::map<DWORD, ThreadEntry*>::iterator it = Threads().find(tid);
    return it == Threads().end() ? NULL : it->second;
}

// ---------------------------------------------------------------------------
// Thread-local storage
//
// pthread_key_t is a slot index rather than an FLS index: FlsAlloc() runs one
// callback per index and that callback receives the value but not the index,
// so a slot per key would need one distinct trampoline per key. Instead a
// single FLS index holds a block that owns every key's value for this thread,
// and its callback walks all slots. That is also what makes the
// PTHREAD_DESTRUCTOR_ITERATIONS loop in bthread/key.cpp unnecessary to
// emulate precisely: a destructor that stores a new value is re-run here.
// ---------------------------------------------------------------------------
const int kMaxKeys = 128;

struct KeySlot {
    void (*destructor)(void*);
    bool used;
};

struct TlsBlock {
    void* values[kMaxKeys];
};

SRWLOCK g_keys_lock = SRWLOCK_INIT;
KeySlot g_key_slots[kMaxKeys];
DWORD g_fls_index = FLS_OUT_OF_INDEXES;
__declspec(thread) TlsBlock* g_tls_block = NULL;

VOID CALLBACK TlsBlockCallback(PVOID data) {
    TlsBlock* b = static_cast<TlsBlock*>(data);
    for (int iter = 0; iter < PTHREAD_DESTRUCTOR_ITERATIONS; ++iter) {
        bool ran = false;
        AcquireSRWLockExclusive(&g_keys_lock);
        for (int i = 0; i < kMaxKeys; ++i) {
            if (b->values[i] != NULL && g_key_slots[i].used &&
                g_key_slots[i].destructor != NULL) {
                void* value = b->values[i];
                b->values[i] = NULL;
                void (*fn)(void*) = g_key_slots[i].destructor;
                ReleaseSRWLockExclusive(&g_keys_lock);
                fn(value);
                AcquireSRWLockExclusive(&g_keys_lock);
                ran = true;
            }
        }
        ReleaseSRWLockExclusive(&g_keys_lock);
        if (!ran) {
            break;
        }
    }
    delete b;
}

// Called with g_keys_lock held.
void EnsureFlsIndex() {
    if (g_fls_index != FLS_OUT_OF_INDEXES) {
        return;
    }
    DWORD index = FlsAlloc(TlsBlockCallback);
    if (index != FLS_OUT_OF_INDEXES) {
        g_fls_index = index;
    }
}

TlsBlock* GetTlsBlock(bool create) {
    if (g_tls_block != NULL) {
        return g_tls_block;
    }
    if (!create) {
        return NULL;
    }
    AcquireSRWLockExclusive(&g_keys_lock);
    EnsureFlsIndex();
    if (g_fls_index != FLS_OUT_OF_INDEXES) {
        TlsBlock* b = new TlsBlock;
        for (int i = 0; i < kMaxKeys; ++i) {
            b->values[i] = NULL;
        }
        FlsSetValue(g_fls_index, b);
        g_tls_block = b;
    }
    ReleaseSRWLockExclusive(&g_keys_lock);
    return g_tls_block;
}

// Absolute CLOCK_REALTIME deadline (built by the caller from gettimeofday)
// converted to the relative milliseconds SleepConditionVariableSRW() wants.
DWORD TimespecToRelativeMillis(const struct timespec* abstime) {
    struct timeval now;
    gettimeofday(&now, NULL);
    long long remaining = static_cast<long long>(abstime->tv_sec - now.tv_sec) * 1000
                          + (abstime->tv_nsec / 1000000) - (now.tv_usec / 1000);
    if (remaining <= 0) {
        return 0;
    }
    if (remaining > 0x7fffffffLL) {
        return 0x7fffffff;
    }
    return static_cast<DWORD>(remaining);
}

struct OnceArg {
    void (*routine)(void);
};

BOOL CALLBACK OnceAdapter(PINIT_ONCE, PVOID param, PVOID*) {
    static_cast<OnceArg*>(param)->routine();
    return TRUE;
}

}  // namespace

extern "C" {

int pthread_create(pthread_t* thread, const pthread_attr_t* attr,
                   void* (*start_routine)(void*), void* arg) {
    if (thread == NULL || start_routine == NULL) {
        return EINVAL;
    }
    ThreadEntry* e = new ThreadEntry;
    e->start_routine = start_routine;
    e->arg = arg;
    e->retval = NULL;
    e->handle = NULL;
    e->tid = 0;
    e->detached = false;
    e->finished = false;

    const bool detached = attr != NULL && attr->detachstate == PTHREAD_CREATE_DETACHED;
    const unsigned stack_size = (attr != NULL && attr->stacksize > 0)
                                    ? static_cast<unsigned>(attr->stacksize) : 0;

    // Created suspended so the record is fully populated before the thread can
    // finish and try to erase itself from the map.
    unsigned tid = 0;
    uintptr_t h = _beginthreadex(NULL, stack_size, ThreadTrampoline, e,
                                 CREATE_SUSPENDED, &tid);
    if (h == 0) {
        delete e;
        return EAGAIN;
    }
    e->tid = static_cast<DWORD>(tid);
    e->handle = reinterpret_cast<HANDLE>(h);
    e->detached = detached;

    AcquireSRWLockExclusive(&g_threads_lock);
    Threads()[e->tid] = e;
    ReleaseSRWLockExclusive(&g_threads_lock);

    ResumeThread(e->handle);
    *thread = e->tid;
    return 0;
}

int pthread_join(pthread_t thread, void** retval) {
    AcquireSRWLockExclusive(&g_threads_lock);
    ThreadEntry* e = FindThread(thread);
    if (e != NULL && e->detached) {
        ReleaseSRWLockExclusive(&g_threads_lock);
        return EINVAL;
    }
    ReleaseSRWLockExclusive(&g_threads_lock);

    if (e == NULL) {
        return ESRCH;
    }
    WaitForSingleObject(e->handle, INFINITE);

    AcquireSRWLockExclusive(&g_threads_lock);
    if (retval != NULL) {
        *retval = e->retval;
    }
    Threads().erase(thread);
    ReleaseSRWLockExclusive(&g_threads_lock);

    CloseHandle(e->handle);
    delete e;
    return 0;
}

int pthread_detach(pthread_t thread) {
    AcquireSRWLockExclusive(&g_threads_lock);
    ThreadEntry* e = FindThread(thread);
    if (e == NULL) {
        ReleaseSRWLockExclusive(&g_threads_lock);
        return ESRCH;
    }
    e->detached = true;
    // The thread may already have run past the point where it checks the flag.
    const bool finished = e->finished;
    if (finished) {
        Threads().erase(thread);
    }
    ReleaseSRWLockExclusive(&g_threads_lock);

    if (finished) {
        CloseHandle(e->handle);
        delete e;
    }
    return 0;
}

__declspec(noreturn) void pthread_exit(void* retval) {
    AcquireSRWLockExclusive(&g_threads_lock);
    ThreadEntry* e = FindThread(GetCurrentThreadId());
    if (e != NULL) {
        e->retval = retval;
        e->finished = true;
        if (e->detached) {
            Threads().erase(e->tid);
            CloseHandle(e->handle);
            delete e;
            e = NULL;
        }
    }
    ReleaseSRWLockExclusive(&g_threads_lock);
    _endthreadex(0);
    // _endthreadex never returns.
    for (;;) {
    }
}

pthread_t pthread_self(void) {
    return GetCurrentThreadId();
}

int pthread_equal(pthread_t t1, pthread_t t2) {
    return t1 == t2;
}

int pthread_once(pthread_once_t* once_control, void (*init_routine)(void)) {
    if (once_control == NULL || init_routine == NULL) {
        return EINVAL;
    }
    OnceArg arg;
    arg.routine = init_routine;
    // InitOnceExecuteOnce makes the other callers wait for the callback to
    // return, so the stack-allocated argument is safe.
    if (!InitOnceExecuteOnce(once_control, OnceAdapter, &arg, NULL)) {
        return EINVAL;
    }
    return 0;
}

int pthread_setname_np(pthread_t thread, const char* name) {
    if (name == NULL) {
        return EINVAL;
    }
    wchar_t wide[64];
    const int n = MultiByteToWideChar(CP_UTF8, 0, name, -1, wide,
                                      static_cast<int>(sizeof(wide) / sizeof(wide[0])));
    if (n == 0) {
        return EINVAL;
    }
    HANDLE h = OpenThread(THREAD_SET_LIMITED_INFORMATION, FALSE, thread);
    if (h == NULL) {
        return ESRCH;
    }
    const HRESULT hr = SetThreadDescription(h, wide);
    CloseHandle(h);
    return SUCCEEDED(hr) ? 0 : EINVAL;
}

int pthread_yield(void) {
    SwitchToThread();
    return 0;
}

// No Windows equivalent. brpc uses these to deliver a signal that interrupts a
// blocking syscall on Linux, to pin a bthread worker to a core and to install
// fork handlers; none of them is required for correctness here.
int pthread_kill(pthread_t, int) {
    return 0;
}

int pthread_sigqueue(pthread_t, int, const void*) {
    return 0;
}

int pthread_atfork(void (*)(void), void (*)(void), void (*)(void)) {
    return 0;
}

int pthread_setschedparam(pthread_t, int, const struct sched_param*) {
    return 0;
}

int pthread_setaffinity_np(pthread_t, size_t, const void*) {
    return 0;
}

int pthread_attr_getstack(const pthread_attr_t* attr, void** stackaddr,
                          size_t* stacksize) {
    if (stackaddr != NULL) {
        *stackaddr = NULL;
    }
    if (stacksize != NULL) {
        *stacksize = attr != NULL ? attr->stacksize : 0;
    }
    return 0;
}

int pthread_getattr_np(pthread_t, pthread_attr_t* attr) {
    return pthread_attr_init(attr);
}

int pthread_mutex_timedlock(pthread_mutex_t* mutex,
                            const struct timespec* abstime) {
    if (abstime == NULL) {
        AcquireSRWLockExclusive(mutex);
        return 0;
    }
    for (;;) {
        if (TryAcquireSRWLockExclusive(mutex)) {
            return 0;
        }
        if (TimespecToRelativeMillis(abstime) == 0) {
            return ETIMEDOUT;
        }
        Sleep(1);
    }
}

int pthread_cond_timedwait(pthread_cond_t* cond, pthread_mutex_t* mutex,
                           const struct timespec* abstime) {
    const DWORD timeout = TimespecToRelativeMillis(abstime);
    // A timeout of 0 means "already expired", which is a poll, not INFINITE.
    if (!SleepConditionVariableSRW(cond, mutex, timeout, 0)) {
        const DWORD err = GetLastError();
        return err == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
    }
    return 0;
}

int pthread_key_create(pthread_key_t* key, void (*destructor)(void*)) {
    if (key == NULL) {
        return EINVAL;
    }
    AcquireSRWLockExclusive(&g_keys_lock);
    EnsureFlsIndex();
    if (g_fls_index == FLS_OUT_OF_INDEXES) {
        ReleaseSRWLockExclusive(&g_keys_lock);
        return EAGAIN;
    }
    int slot = -1;
    for (int i = 0; i < kMaxKeys; ++i) {
        if (!g_key_slots[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        ReleaseSRWLockExclusive(&g_keys_lock);
        return EAGAIN;
    }
    g_key_slots[slot].used = true;
    g_key_slots[slot].destructor = destructor;
    ReleaseSRWLockExclusive(&g_keys_lock);

    *key = static_cast<pthread_key_t>(slot);
    return 0;
}

int pthread_key_delete(pthread_key_t key) {
    if (key >= static_cast<pthread_key_t>(kMaxKeys)) {
        return EINVAL;
    }
    AcquireSRWLockExclusive(&g_keys_lock);
    const bool was_used = g_key_slots[key].used;
    g_key_slots[key].used = false;
    g_key_slots[key].destructor = NULL;
    ReleaseSRWLockExclusive(&g_keys_lock);
    return was_used ? 0 : EINVAL;
}

void* pthread_getspecific(pthread_key_t key) {
    if (key >= static_cast<pthread_key_t>(kMaxKeys)) {
        return NULL;
    }
    TlsBlock* b = GetTlsBlock(false);
    return b == NULL ? NULL : b->values[key];
}

int pthread_setspecific(pthread_key_t key, const void* value) {
    if (key >= static_cast<pthread_key_t>(kMaxKeys)) {
        return EINVAL;
    }
    TlsBlock* b = GetTlsBlock(true);
    if (b == NULL) {
        return ENOMEM;
    }
    b->values[key] = const_cast<void*>(value);
    return 0;
}

// ---------------------------------------------------------------------------
// Read/write locks
// ---------------------------------------------------------------------------
int pthread_rwlock_init(pthread_rwlock_t* lock, const void* attr) {
    (void)attr;
    InitializeSRWLock(&lock->lock);
    InitializeConditionVariable(&lock->readers_cv);
    InitializeConditionVariable(&lock->writers_cv);
    lock->readers = 0;
    lock->writer_active = 0;
    lock->writers_waiting = 0;
    lock->writer_tid = 0;
    return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t* lock) {
    (void)lock;
    return 0;
}

int pthread_rwlock_rdlock(pthread_rwlock_t* lock) {
    AcquireSRWLockExclusive(&lock->lock);
    // Writers waiting take priority so that a steady stream of readers cannot
    // starve a writer.
    while (lock->writer_active || lock->writers_waiting > 0) {
        SleepConditionVariableSRW(&lock->readers_cv, &lock->lock, INFINITE, 0);
    }
    ++lock->readers;
    ReleaseSRWLockExclusive(&lock->lock);
    return 0;
}

int pthread_rwlock_tryrdlock(pthread_rwlock_t* lock) {
    int rc = EBUSY;
    AcquireSRWLockExclusive(&lock->lock);
    if (!lock->writer_active && lock->writers_waiting == 0) {
        ++lock->readers;
        rc = 0;
    }
    ReleaseSRWLockExclusive(&lock->lock);
    return rc;
}

int pthread_rwlock_wrlock(pthread_rwlock_t* lock) {
    AcquireSRWLockExclusive(&lock->lock);
    if (lock->writer_active || lock->readers > 0) {
        ++lock->writers_waiting;
        while (lock->writer_active || lock->readers > 0) {
            SleepConditionVariableSRW(&lock->writers_cv, &lock->lock, INFINITE, 0);
        }
        --lock->writers_waiting;
    }
    lock->writer_active = 1;
    lock->writer_tid = GetCurrentThreadId();
    ReleaseSRWLockExclusive(&lock->lock);
    return 0;
}

int pthread_rwlock_trywrlock(pthread_rwlock_t* lock) {
    int rc = EBUSY;
    AcquireSRWLockExclusive(&lock->lock);
    if (!lock->writer_active && lock->readers == 0) {
        lock->writer_active = 1;
        lock->writer_tid = GetCurrentThreadId();
        rc = 0;
    }
    ReleaseSRWLockExclusive(&lock->lock);
    return rc;
}

int pthread_rwlock_unlock(pthread_rwlock_t* lock) {
    bool wake_writers = false;
    bool wake_readers = false;

    AcquireSRWLockExclusive(&lock->lock);
    if (lock->writer_active && lock->writer_tid == GetCurrentThreadId()) {
        lock->writer_active = 0;
        lock->writer_tid = 0;
        wake_writers = true;
        wake_readers = true;
    } else if (lock->readers > 0) {
        if (--lock->readers == 0) {
            wake_writers = true;
        }
    } else {
        ReleaseSRWLockExclusive(&lock->lock);
        return EPERM;
    }
    ReleaseSRWLockExclusive(&lock->lock);

    if (wake_writers) {
        WakeAllConditionVariable(&lock->writers_cv);
    }
    if (wake_readers) {
        WakeAllConditionVariable(&lock->readers_cv);
    }
    return 0;
}

}  // extern "C"

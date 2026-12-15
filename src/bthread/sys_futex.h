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

// bthread - An M:N threading library to make applications more concurrent.

// Date: Tue Jul 10 17:40:58 CST 2012

#ifndef BTHREAD_SYS_FUTEX_H
#define BTHREAD_SYS_FUTEX_H

#include "butil/build_config.h"         // OS_MACOSX
#include <unistd.h>                     // syscall
#include <time.h>                       // timespec
#if defined(OS_LINUX)
#include <syscall.h>                    // SYS_futex
#include <linux/futex.h>                // FUTEX_WAIT, FUTEX_WAKE

namespace bthread {

#ifndef FUTEX_PRIVATE_FLAG
#define FUTEX_PRIVATE_FLAG 128
#endif

inline int futex_wait_private(
    void* addr1, int expected, const timespec* timeout) {
    return syscall(SYS_futex, addr1, (FUTEX_WAIT | FUTEX_PRIVATE_FLAG),
                   expected, timeout, nullptr, 0);
}

inline int futex_wake_private(void* addr1, int nwake) {
    return syscall(SYS_futex, addr1, (FUTEX_WAKE | FUTEX_PRIVATE_FLAG),
                   nwake, nullptr, nullptr, 0);
}

inline int futex_requeue_private(void* addr1, int nwake, void* addr2) {
    return syscall(SYS_futex, addr1, (FUTEX_REQUEUE | FUTEX_PRIVATE_FLAG),
                   nwake, nullptr, addr2, 0);
}

}  // namespace bthread

#elif defined(OS_MACOSX)

namespace bthread {

int futex_wait_private(void* addr1, int expected, const timespec* timeout);

int futex_wake_private(void* addr1, int nwake);

int futex_requeue_private(void* addr1, int nwake, void* addr2);

}  // namespace bthread

#elif defined(OS_WIN)

// Windows has no futex. WaitOnAddress/WakeByAddress* provide the same
// "wait while the 32-bit word still holds this value" primitive, which is
// exactly the contract bthread's futex users rely on. All the addresses
// passed by bthread point to a 4-byte word (butil::atomic<int>, int or a
// mutex word), so a fixed AddressSize of 4 is correct.
namespace bthread {

inline DWORD futex_timespec_to_ms(const timespec* timeout) {
    if (timeout == nullptr) {
        return INFINITE;
    }
    const int64_t us = static_cast<int64_t>(timeout->tv_sec) * 1000000 +
                       timeout->tv_nsec / 1000;
    if (us <= 0) {
        return 0;
    }
    const int64_t ms = (us + 999) / 1000;
    return ms > 0x7fffffffLL ? 0x7fffffff : static_cast<DWORD>(ms);
}

inline int futex_wait_private(
    void* addr1, int expected, const timespec* timeout) {
    // WaitOnAddress compares the value currently at addr1 with `expected` and
    // only sleeps when they match, returning EAGAIN otherwise. This mirrors
    // the Linux failure modes the callers already handle.
    if (!WaitOnAddress(static_cast<volatile void*>(addr1), &expected,
                       sizeof(expected), futex_timespec_to_ms(timeout))) {
        const DWORD e = GetLastError();
        if (e == ERROR_TIMEOUT) {
            errno = ETIMEDOUT;
        } else if (e == ERROR_NOT_SUPPORTED || e == ERROR_INVALID_PARAMETER) {
            errno = EAGAIN;
        } else {
            errno = EINVAL;
        }
        return -1;
    }
    return 0;
}

inline int futex_wake_private(void* addr1, int nwake) {
    if (nwake <= 0) {
        return 0;
    }
    if (nwake == 1) {
        WakeByAddressSingle(addr1);
        // Win32 cannot tell us whether a waiter was actually released.
        // Report 0 so that the caller keeps looking at the remaining
        // parking lots: an extra wakeup costs a little CPU, while a
        // reported-but-missed wakeup would park a worker forever.
        return 0;
    }
    WakeByAddressAll(addr1);
    return nwake;
}

inline int futex_requeue_private(void* addr1, int nwake, void* addr2) {
    // Not used by bthread today; keep the symbol available so that code
    // shared with the Linux build keeps compiling.
    (void)addr1;
    (void)addr2;
    return nwake;
}

}  // namespace bthread

#else
#error "Unsupported OS"
#endif

#endif // BTHREAD_SYS_FUTEX_H

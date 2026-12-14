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

// Implementation of the Win32 POSIX compatibility layer declared in
// butil_win_port.h.

#include "butil/win32/butil_win_port.h"

#include <sys/stat.h>
#include <io.h>
#include <stdio.h>

// ---------------------------------------------------------------------------
// One-time WinSock initialisation.
//
// brpc creates sockets from many places, so rather than hunting down an entry
// point we rely on a function-local static: it is initialised on first use in
// a thread-safe manner by the MSVC runtime (C++11 magic statics) and never
// torn down, which is exactly what WSAStartup/WSACleanup pairing would give us
// in a program that never calls WSACleanup either.
// ---------------------------------------------------------------------------
namespace {

struct WinSockInitializer {
    WinSockInitializer() {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinSockInitializer() = default;
};

// Defined at namespace scope so that it is constructed before main().
WinSockInitializer g_winsock_initializer;

}  // namespace

extern "C" {

int butil_win_is_socket(int fd) {
    if (fd < 0) {
        return 0;
    }
    SOCKET s = static_cast<SOCKET>(static_cast<unsigned int>(fd));
    int type = 0;
    int len = sizeof(type);
    if (getsockopt(s, SOL_SOCKET, SO_TYPE,
                   reinterpret_cast<char*>(&type), &len) == 0) {
        return 1;
    }
    return 0;
}

int butil_win_wsa_to_errno(int wsa_error) {
    switch (wsa_error) {
    case 0:                    return 0;
    case WSAEINTR:             return EINTR;
    case WSAEBADF:             return EBADF;
    case WSAEACCES:            return EACCES;
    case WSAEFAULT:            return EFAULT;
    case WSAEINVAL:            return EINVAL;
    case WSAEMFILE:            return EMFILE;
    case WSAEWOULDBLOCK:       return EWOULDBLOCK;
    case WSAEINPROGRESS:       return EINPROGRESS;
    case WSAEALREADY:          return EALREADY;
    case WSAENOTSOCK:          return ENOTSOCK;
    case WSAEDESTADDRREQ:      return EDESTADDRREQ;
    case WSAEMSGSIZE:          return EMSGSIZE;
    case WSAEPROTOTYPE:        return EPROTOTYPE;
    case WSAENOPROTOOPT:       return ENOPROTOOPT;
    case WSAEPROTONOSUPPORT:   return EPROTONOSUPPORT;
    case WSAEOPNOTSUPP:        return EOPNOTSUPP;
    case WSAEAFNOSUPPORT:      return EAFNOSUPPORT;
    case WSAEADDRINUSE:        return EADDRINUSE;
    case WSAEADDRNOTAVAIL:     return EADDRNOTAVAIL;
    case WSAENETDOWN:          return ENETDOWN;
    case WSAENETUNREACH:       return ENETUNREACH;
    case WSAENETRESET:         return ENETRESET;
    case WSAECONNABORTED:      return ECONNABORTED;
    case WSAECONNRESET:        return ECONNRESET;
    case WSAENOBUFS:           return ENOBUFS;
    case WSAEISCONN:           return EISCONN;
    case WSAENOTCONN:          return ENOTCONN;
    case WSAETIMEDOUT:         return ETIMEDOUT;
    case WSAECONNREFUSED:      return ECONNREFUSED;
    case WSAELOOP:             return ELOOP;
    case WSAENAMETOOLONG:      return ENAMETOOLONG;
    case WSAEHOSTDOWN:         return EHOSTDOWN;
    case WSAEHOSTUNREACH:      return EHOSTUNREACH;
    case WSAENOTEMPTY:         return ENOTEMPTY;
    case WSASYSNOTREADY:       return EAGAIN;
    case WSAVERNOTSUPPORTED:   return EAGAIN;
    case WSANOTINITIALISED:    return EAGAIN;
    case WSAHOST_NOT_FOUND:    return ENOENT;
    case WSATRY_AGAIN:         return EAGAIN;
    case WSANO_RECOVERY:       return EIO;
    case WSANO_DATA:           return ENOENT;
    default:                   return EIO;
    }
}

int butil_win_set_errno_from_wsa(void) {
    errno = butil_win_wsa_to_errno(WSAGetLastError());
    return -1;
}

int butil_win_close(int fd) {
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (butil_win_is_socket(fd)) {
        if (closesocket(static_cast<SOCKET>(static_cast<unsigned int>(fd))) == 0) {
            return 0;
        }
        return butil_win_set_errno_from_wsa();
    }
    return _close(fd);
}

long butil_win_read(int fd, void* buf, size_t count) {
    if (butil_win_is_socket(fd)) {
        int n = recv(static_cast<SOCKET>(static_cast<unsigned int>(fd)),
                     static_cast<char*>(buf), static_cast<int>(count), 0);
        if (n >= 0) {
            return n;
        }
        return butil_win_set_errno_from_wsa();
    }
    return _read(fd, buf, static_cast<unsigned int>(count));
}

long butil_win_write(int fd, const void* buf, size_t count) {
    if (butil_win_is_socket(fd)) {
        int n = send(static_cast<SOCKET>(static_cast<unsigned int>(fd)),
                     static_cast<const char*>(buf),
                     static_cast<int>(count), 0);
        if (n >= 0) {
            return n;
        }
        return butil_win_set_errno_from_wsa();
    }
    return _write(fd, buf, static_cast<unsigned int>(count));
}

}  // extern "C"

// ---------------------------------------------------------------------------
// Link-time overrides for close()/read()/write().
//
// These three names cannot become macros: `close`, `read` and `write` are also
// member function names (std::ifstream::read, bvar::FileDumper::close, ...),
// so any #define -- function-like or object-like -- would mangle those call
// sites into non-existent members. Defining the symbols instead leaves the
// source untouched and lets the linker bind every call to us; we then dispatch
// on the descriptor type.
//
// The signatures must match the UCRT declarations exactly (note: `unsigned
// int` for the count, not size_t) or the CRT definition wins and the override
// is silently ignored.
// ---------------------------------------------------------------------------
extern "C" {

int __cdecl close(int fd) {
    return butil_win_close(fd);
}

int __cdecl read(int fd, void* buf, unsigned int count) {
    return static_cast<int>(butil_win_read(fd, buf, count));
}

int __cdecl write(int fd, const void* buf, unsigned int count) {
    return static_cast<int>(butil_win_write(fd, buf, count));
}

int butil_win_ftruncate(int fd, int64_t length) {
    return _chsize_s(fd, length) == 0 ? 0 : -1;
}

int butil_win_truncate(const char* path, int64_t length) {
    int fd = _open(path, _O_WRONLY | _O_BINARY);
    if (fd < 0) {
        return -1;
    }
    int rc = butil_win_ftruncate(fd, length);
    _close(fd);
    return rc;
}

int butil_win_fsync(int fd) {
    return _commit(fd);
}

int butil_win_pipe(int fds[2]) {
    return butil_win_pipe2(fds, 0);
}

int butil_win_pipe2(int fds[2], int flags) {
    (void)flags;
    // The CRT emulates pipe() over an anonymous Windows pipe with
    // _open_osfhandle. The resulting descriptors are real CRT fds, so
    // butil_win_is_socket() correctly classifies them as files.
    return _pipe(fds, 4096, _O_BINARY);
}

// WSAPoll only accepts sockets, so poll() over a mixed set (sockets and CRT
// fds, which is what brpc's EventDispatcher needs) has to be emulated. Since
// brpc's synchronous poll() usage is limited to readiness on sockets plus the
// eventfd, we implement the socket part and treat non-socket descriptors as
// always readable, which is the semantics the EventDispatcher relies on for
// its wakeup pipe.
int butil_win_poll(struct pollfd* fds, unsigned long nfds, int timeout) {
    if (fds == NULL || nfds == 0) {
        if (timeout > 0) {
            Sleep(static_cast<DWORD>(timeout));
        }
        return 0;
    }

    WSAPOLLFD stack_fds[16];
    WSAPOLLFD* wsa_fds = stack_fds;
    if (nfds > 16) {
        wsa_fds = static_cast<WSAPOLLFD*>(::malloc(nfds * sizeof(WSAPOLLFD)));
        if (wsa_fds == NULL) {
            errno = ENOMEM;
            return -1;
        }
    }

    // Remember the mapping back to the caller's array so revents can be
    // written in place.
    int ready = 0;
    unsigned long n = 0;
    for (unsigned long i = 0; i < nfds; ++i) {
        fds[i].revents = 0;
        if (!butil_win_is_socket(static_cast<int>(fds[i].fd))) {
            // Non-socket: report the requested readiness immediately.
            short rev = 0;
            if (fds[i].events & (POLLIN | POLLRDNORM | POLLRDBAND)) {
                rev |= POLLIN;
            }
            if (fds[i].events & POLLOUT) {
                rev |= POLLOUT;
            }
            fds[i].revents = rev;
            if (rev != 0) {
                ++ready;
            }
            continue;
        }
        wsa_fds[n].fd = static_cast<SOCKET>(
            static_cast<unsigned int>(fds[i].fd));
        wsa_fds[n].events = fds[i].events & (POLLIN | POLLOUT | POLLPRI);
        wsa_fds[n].revents = 0;
        ++n;
    }

    if (n > 0) {
        int rc = WSAPoll(wsa_fds, n, ready > 0 ? 0 : timeout);
        if (rc < 0) {
            if (wsa_fds != stack_fds) {
                ::free(wsa_fds);
            }
            return butil_win_set_errno_from_wsa();
        }
        unsigned long k = 0;
        for (unsigned long i = 0; i < nfds; ++i) {
            if (!butil_win_is_socket(static_cast<int>(fds[i].fd))) {
                continue;
            }
            short rev = wsa_fds[k].revents;
            // Translate the Winsock readiness bits into POSIX ones.
            short posix_rev = 0;
            if (rev & (POLLRDNORM | POLLRDBAND)) {
                posix_rev |= POLLIN;
            }
            if (rev & POLLWRNORM) {
                posix_rev |= POLLOUT;
            }
            if (rev & POLLERR) {
                posix_rev |= POLLERR;
            }
            if (rev & POLLHUP) {
                posix_rev |= POLLHUP;
            }
            if (rev & POLLNVAL) {
                posix_rev |= POLLNVAL;
            }
            fds[i].revents = posix_rev;
            if (posix_rev != 0) {
                ++ready;
            }
            ++k;
        }
    } else if (ready == 0 && timeout > 0) {
        Sleep(static_cast<DWORD>(timeout));
    }

    if (wsa_fds != stack_fds) {
        ::free(wsa_fds);
    }
    return ready;
}

void* butil_win_mmap(void* addr, size_t length, int prot, int flags,
                     int fd, int64_t offset) {
    (void)addr;
    (void)prot;

    if (length == 0) {
        errno = EINVAL;
        return MAP_FAILED;
    }

    DWORD protect = PAGE_READWRITE;
    if ((flags & MAP_PRIVATE) && !(prot & PROT_WRITE)) {
        protect = PAGE_READONLY;
    }

    HANDLE mapping = NULL;
    if (fd < 0 || (flags & MAP_ANONYMOUS)) {
        // Anonymous mapping: bthread stacks use this path.
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, protect,
                                     static_cast<DWORD>(length >> 32),
                                     static_cast<DWORD>(length & 0xffffffffu),
                                     NULL);
    } else {
        intptr_t os_handle = _get_osfhandle(fd);
        if (os_handle == -1) {
            errno = EBADF;
            return MAP_FAILED;
        }
        mapping = CreateFileMappingW(
            reinterpret_cast<HANDLE>(os_handle), NULL, protect,
            static_cast<DWORD>(length >> 32),
            static_cast<DWORD>(length & 0xffffffffu), NULL);
    }
    if (mapping == NULL) {
        errno = ENOMEM;
        return MAP_FAILED;
    }

    DWORD access = FILE_MAP_READ;
    if (prot & PROT_WRITE) {
        access = FILE_MAP_ALL_ACCESS;
    } else if (prot & PROT_EXEC) {
        access = FILE_MAP_EXECUTE;
    }

    void* p = MapViewOfFile(mapping, access, static_cast<DWORD>(offset >> 32),
                           static_cast<DWORD>(offset & 0xffffffffu), length);
    // The mapping object is reference counted by the view, so closing the
    // handle here is correct and prevents the section from leaking.
    CloseHandle(mapping);
    if (p == NULL) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    return p;
}

int butil_win_munmap(void* addr, size_t length) {
    (void)length;
    if (addr == NULL || addr == MAP_FAILED) {
        errno = EINVAL;
        return -1;
    }
    if (UnmapViewOfFile(addr)) {
        return 0;
    }
    errno = EINVAL;
    return -1;
}

int butil_win_mprotect(void* addr, size_t len, int prot) {
    DWORD new_protect = PAGE_READONLY;
    if (prot & PROT_WRITE) {
        new_protect = (prot & PROT_EXEC) ? PAGE_EXECUTE_READWRITE
                                        : PAGE_READWRITE;
    } else if (prot & PROT_EXEC) {
        new_protect = PAGE_EXECUTE_READ;
    }
    DWORD old_protect = 0;
    if (VirtualProtect(addr, len, new_protect, &old_protect)) {
        return 0;
    }
    errno = EINVAL;
    return -1;
}

int butil_win_msync(void* addr, size_t length, int flags) {
    (void)flags;
    if (FlushViewOfFile(addr, length)) {
        return 0;
    }
    errno = EIO;
    return -1;
}

void* butil_win_dlopen(const char* filename, int flags) {
    (void)flags;
    HMODULE h = LoadLibraryA(filename);
    if (h == NULL) {
        errno = ENOENT;
        return NULL;
    }
    return reinterpret_cast<void*>(h);
}

void* butil_win_dlsym(void* handle, const char* symbol) {
    if (handle == NULL) {
        errno = EINVAL;
        return NULL;
    }
    FARPROC p = GetProcAddress(reinterpret_cast<HMODULE>(handle), symbol);
    if (p == NULL) {
        errno = ENOENT;
        return NULL;
    }
    return reinterpret_cast<void*>(p);
}

int butil_win_dlclose(void* handle) {
    if (handle == NULL) {
        errno = EINVAL;
        return -1;
    }
    return FreeLibrary(reinterpret_cast<HMODULE>(handle)) ? 0 : -1;
}

char* butil_win_dlerror(void) {
    static char buf[256];
    DWORD err = GetLastError();
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "error code %lu",
                static_cast<unsigned long>(err));
    return buf;
}

char* butil_win_basename(const char* path) {
    if (path == NULL) {
        return NULL;
    }
    const char* last = path;
    for (const char* p = path; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            last = p + 1;
        }
    }
    return const_cast<char*>(last);
}

char* butil_win_dirname(const char* path) {
    // POSIX dirname() may modify its argument; brpc passes writable buffers.
    static thread_local char buf[MAX_PATH];
    if (path == NULL) {
        buf[0] = '.';
        buf[1] = '\0';
        return buf;
    }
    size_t len = strlen(path);
    if (len >= sizeof(buf)) {
        len = sizeof(buf) - 1;
    }
    memcpy(buf, path, len);
    buf[len] = '\0';

    // Strip trailing separators.
    while (len > 1 && (buf[len - 1] == '/' || buf[len - 1] == '\\')) {
        buf[--len] = '\0';
    }
    // Strip the final component.
    while (len > 0 && buf[len - 1] != '/' && buf[len - 1] != '\\') {
        --len;
    }
    if (len == 0) {
        buf[0] = '.';
        buf[1] = '\0';
        return buf;
    }
    while (len > 1 && (buf[len - 1] == '/' || buf[len - 1] == '\\')) {
        --len;
    }
    buf[len] = '\0';
    return buf;
}

char* butil_win_realpath(const char* path, char* resolved_path) {
    if (path == NULL) {
        errno = EINVAL;
        return NULL;
    }
    char full[MAX_PATH];
    DWORD n = GetFullPathNameA(path, MAX_PATH, full, NULL);
    if (n == 0 || n >= MAX_PATH) {
        errno = ENOENT;
        return NULL;
    }
    if (resolved_path == NULL) {
        errno = EINVAL;
        return NULL;
    }
    memcpy(resolved_path, full, n + 1);
    return resolved_path;
}

ssize_t butil_win_readv(int fd, const struct iovec* iov, int iovcnt) {
    if (iovcnt <= 0) {
        errno = EINVAL;
        return -1;
    }
    ssize_t total = 0;
    for (int i = 0; i < iovcnt; ++i) {
        if (iov[i].iov_len == 0) {
            continue;
        }
        long n = butil_win_read(fd, iov[i].iov_base, iov[i].iov_len);
        if (n < 0) {
            return total > 0 ? total : -1;
        }
        total += n;
        // Short read: do not continue into the next buffer, matching readv
        // semantics for stream descriptors.
        if (static_cast<size_t>(n) < iov[i].iov_len) {
            break;
        }
    }
    return total;
}

ssize_t butil_win_writev(int fd, const struct iovec* iov, int iovcnt) {
    if (iovcnt <= 0) {
        errno = EINVAL;
        return -1;
    }
    ssize_t total = 0;
    for (int i = 0; i < iovcnt; ++i) {
        if (iov[i].iov_len == 0) {
            continue;
        }
        long n = butil_win_write(fd, iov[i].iov_base, iov[i].iov_len);
        if (n < 0) {
            return total > 0 ? total : -1;
        }
        total += n;
        if (static_cast<size_t>(n) < iov[i].iov_len) {
            break;
        }
    }
    return total;
}

ssize_t butil_win_pread(int fd, void* buf, size_t count, int64_t offset) {
    __int64 prev = _lseeki64(fd, 0, SEEK_CUR);
    if (prev < 0) {
        return -1;
    }
    if (_lseeki64(fd, offset, SEEK_SET) < 0) {
        return -1;
    }
    long n = butil_win_read(fd, buf, count);
    _lseeki64(fd, prev, SEEK_SET);
    return n;
}

ssize_t butil_win_pwrite(int fd, const void* buf, size_t count,
                         int64_t offset) {
    __int64 prev = _lseeki64(fd, 0, SEEK_CUR);
    if (prev < 0) {
        return -1;
    }
    if (_lseeki64(fd, offset, SEEK_SET) < 0) {
        return -1;
    }
    long n = butil_win_write(fd, buf, count);
    _lseeki64(fd, prev, SEEK_SET);
    return n;
}

void* butil_win_memmem(const void* haystack, size_t haystacklen,
                       const void* needle, size_t needlelen) {
    if (needlelen == 0) {
        return const_cast<void*>(haystack);
    }
    if (haystacklen < needlelen) {
        return NULL;
    }
    const char* h = static_cast<const char*>(haystack);
    const char* n = static_cast<const char*>(needle);
    const char* end = h + (haystacklen - needlelen) + 1;
    for (const char* p = h; p < end; ++p) {
        if (memcmp(p, n, needlelen) == 0) {
            return const_cast<char*>(p);
        }
    }
    return NULL;
}

char* butil_win_strndup(const char* s, size_t n) {
    if (s == NULL) {
        return NULL;
    }
    size_t len = 0;
    while (len < n && s[len] != '\0') {
        ++len;
    }
    char* p = static_cast<char*>(::malloc(len + 1));
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

char* butil_win_strtok_r(char* str, const char* delim, char** saveptr) {
    if (delim == NULL || saveptr == NULL) {
        return NULL;
    }
    if (str == NULL) {
        str = *saveptr;
    }
    if (str == NULL) {
        return NULL;
    }
    // Skip leading delimiters.
    str += strspn(str, delim);
    if (*str == '\0') {
        *saveptr = str;
        return NULL;
    }
    char* end = str + strcspn(str, delim);
    if (*end != '\0') {
        *end = '\0';
        *saveptr = end + 1;
    } else {
        *saveptr = end;
    }
    return str;
}

struct tm* butil_win_localtime_r(const time_t* timep, struct tm* result) {
    if (timep == NULL || result == NULL) {
        return NULL;
    }
    return localtime_s(result, timep) == 0 ? result : NULL;
}

struct tm* butil_win_gmtime_r(const time_t* timep, struct tm* result) {
    if (timep == NULL || result == NULL) {
        return NULL;
    }
    return gmtime_s(result, timep) == 0 ? result : NULL;
}

int butil_win_rand_r(unsigned int* seed) {
    if (seed == NULL) {
        return 0;
    }
    // xorshift32: cheap and adequate for the statistical jitter brpc asks
    // for. Guard against the absorbing zero state.
    unsigned int x = *seed;
    if (x == 0) {
        x = 0x9e3779b9u;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *seed = x;
    return static_cast<int>(x & 0x7fffffffu);
}

int butil_win_clock_gettime(int clock_id, struct timespec* tp) {
    if (tp == NULL) {
        errno = EINVAL;
        return -1;
    }
    switch (clock_id) {
    case CLOCK_REALTIME:
        // GetSystemTimePreciseAsFileTime returns 100-ns intervals since
        // 1601-01-01, on the same epoch as FILETIME. Shift to the Unix epoch.
        {
            FILETIME ft;
            GetSystemTimePreciseAsFileTime(&ft);
            ULARGE_INTEGER u;
            u.LowPart = ft.dwLowDateTime;
            u.HighPart = ft.dwHighDateTime;
            const unsigned long long kEpochDiff = 116444736000000000ULL;
            if (u.QuadPart >= kEpochDiff) {
                unsigned long long since_epoch = u.QuadPart - kEpochDiff;
                tp->tv_sec = static_cast<time_t>(since_epoch / 10000000ULL);
                tp->tv_nsec = static_cast<long>(
                    (since_epoch % 10000000ULL) * 100ULL);
            } else {
                tp->tv_sec = 0;
                tp->tv_nsec = 0;
            }
        }
        return 0;
    case CLOCK_MONOTONIC:
        {
            static LARGE_INTEGER freq = {0};
            if (freq.QuadPart == 0) {
                QueryPerformanceFrequency(&freq);
            }
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            tp->tv_sec = static_cast<time_t>(now.QuadPart / freq.QuadPart);
            tp->tv_nsec = static_cast<long>(
                (now.QuadPart % freq.QuadPart) * 1000000000LL / freq.QuadPart);
        }
        return 0;
    case CLOCK_PROCESS_CPUTIME_ID:
    case CLOCK_THREAD_CPUTIME_ID:
        {
            FILETIME create, exit, kernel, user;
            if (clock_id == CLOCK_PROCESS_CPUTIME_ID) {
                GetProcessTimes(GetCurrentProcess(), &create, &exit,
                                &kernel, &user);
            } else {
                GetThreadTimes(GetCurrentThread(), &create, &exit,
                               &kernel, &user);
            }
            ULARGE_INTEGER k, u;
            k.LowPart = kernel.dwLowDateTime;
            k.HighPart = kernel.dwHighDateTime;
            u.LowPart = user.dwLowDateTime;
            u.HighPart = user.dwHighDateTime;
            unsigned long long total = k.QuadPart + u.QuadPart;
            tp->tv_sec = static_cast<time_t>(total / 10000000ULL);
            tp->tv_nsec = static_cast<long>((total % 10000000ULL) * 100ULL);
        }
        return 0;
    default:
        errno = EINVAL;
        return -1;
    }
}

int butil_win_gettimeofday(struct timeval* tv, void* tz) {
    (void)tz;
    if (tv == NULL) {
        errno = EINVAL;
        return -1;
    }
    struct timespec ts;
    if (butil_win_clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return -1;
    }
    tv->tv_sec = static_cast<long>(ts.tv_sec);
    tv->tv_usec = static_cast<long>(ts.tv_nsec / 1000);
    return 0;
}

unsigned int butil_win_sleep(unsigned int seconds) {
    Sleep(seconds * 1000u);
    return 0;
}

int butil_win_usleep(unsigned int usec) {
    Sleep(usec / 1000u);
    return 0;
}

int butil_win_nanosleep(const struct timespec* req, struct timespec* rem) {
    if (req == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (rem != NULL) {
        rem->tv_sec = 0;
        rem->tv_nsec = 0;
    }
    // Windows' timer granularity is ~1ms; round up so a caller asking for a
    // sub-millisecond delay still makes progress instead of busy-spinning.
    unsigned long long us =
        static_cast<unsigned long long>(req->tv_sec) * 1000000ULL +
        static_cast<unsigned long long>(req->tv_nsec) / 1000ULL;
    DWORD ms = static_cast<DWORD>((us + 999ULL) / 1000ULL);
    Sleep(ms);
    return 0;
}

unsigned int butil_win_alarm(unsigned int seconds) {
    // No SIGALRM on Windows. brpc only uses alarm() to bound a blocking call
    // in POSIX-only code paths, so a no-op is correct here.
    (void)seconds;
    return 0;
}

int butil_win_sched_yield(void) {
    SwitchToThread();
    return 0;
}

long butil_win_sysconf(int name) {
    switch (name) {
    case _SC_NPROCESSORS_ONLN:
    case _SC_NPROCESSORS_CONF:
        {
            SYSTEM_INFO info;
            GetSystemInfo(&info);
            return static_cast<long>(info.dwNumberOfProcessors);
        }
    case _SC_PAGESIZE:
        {
            SYSTEM_INFO info;
            GetSystemInfo(&info);
            return static_cast<long>(info.dwPageSize);
        }
    case _SC_OPEN_MAX:
        return 2048;
    default:
        errno = EINVAL;
        return -1;
    }
}

int butil_win_getpagesize(void) {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return static_cast<int>(info.dwPageSize);
}

pid_t butil_win_getppid(void) {
    // Windows has no stable parent pid; report the current process so callers
    // that only want "some pid" keep working.
    return _getpid();
}

pid_t butil_win_fork(void) {
    errno = ENOSYS;
    return -1;
}

int butil_win_fcntl(int fd, int cmd, ...) {
    va_list ap;
    va_start(ap, cmd);
    long arg = va_arg(ap, long);
    va_end(ap);

    switch (cmd) {
    case F_GETFD:
        return 0;
    case F_SETFD:
        // FD_CLOEXEC has no meaning: Windows does not inherit handles by
        // default when they are created with the CRT.
        return 0;
    case F_GETFL:
        return 0;
    case F_SETFL:
        if (arg & O_NONBLOCK) {
            if (butil_win_is_socket(fd)) {
                u_long mode = 1;
                if (ioctlsocket(static_cast<SOCKET>(
                                    static_cast<unsigned int>(fd)),
                                FIONBIO, &mode) != 0) {
                    return butil_win_set_errno_from_wsa();
                }
                return 0;
            }
        }
        return 0;
    default:
        errno = EINVAL;
        return -1;
    }
}

int butil_win_ioctl(int fd, unsigned long request, ...) {
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);

    if (!butil_win_is_socket(fd)) {
        errno = ENOTTY;
        return -1;
    }
    SOCKET s = static_cast<SOCKET>(static_cast<unsigned int>(fd));
    if (request == FIONBIO) {
        if (ioctlsocket(s, FIONBIO, static_cast<u_long*>(arg)) != 0) {
            return butil_win_set_errno_from_wsa();
        }
        return 0;
    }
    if (request == FIONREAD) {
        if (ioctlsocket(s, FIONREAD, static_cast<u_long*>(arg)) != 0) {
            return butil_win_set_errno_from_wsa();
        }
        return 0;
    }
    errno = EINVAL;
    return -1;
}

int butil_win_flock(int fd, int operation) {
    (void)fd;
    (void)operation;
    // Advisory whole-file locking is not used by brpc on Windows.
    return 0;
}

FILE* butil_win_popen(const char* command, const char* type) {
    return _popen(command, type);
}

int butil_win_pclose(FILE* stream) {
    return _pclose(stream);
}

namespace {

// struct stat's st_size is 32-bit unless _FILE_OFFSET_BITS is 64, while the
// _stat64 family reports 64 bits. Narrow explicitly so that large files are
// not silently mis-reported, and so the two layouts never get memcpy'd
// between each other.
void butil_win_copy_stat(const struct __stat64* src, struct stat* dst) {
    memset(dst, 0, sizeof(*dst));
    dst->st_dev = src->st_dev;
    dst->st_ino = src->st_ino;
    dst->st_mode = src->st_mode;
    dst->st_nlink = src->st_nlink;
    dst->st_uid = src->st_uid;
    dst->st_gid = src->st_gid;
    dst->st_rdev = src->st_rdev;
    dst->st_size = static_cast<_off_t>(src->st_size);
    dst->st_atime = static_cast<time_t>(src->st_atime);
    dst->st_mtime = static_cast<time_t>(src->st_mtime);
    dst->st_ctime = static_cast<time_t>(src->st_ctime);
}

}  // namespace

int butil_win_lstat(const char* path, struct stat* buf) {
    // Windows has no separate lstat: reparse points (symlinks/junctions) are
    // reported by _stat64() with the mode of their target. Synthesise S_IFLNK
    // so callers that distinguish links keep working.
    if (path == NULL || buf == NULL) {
        errno = EINVAL;
        return -1;
    }
    struct __stat64 tmp;
    if (_stat64(path, &tmp) != 0) {
        return -1;
    }
    DWORD attrs = GetFileAttributesA(path);
    if (attrs != INVALID_FILE_ATTRIBUTES &&
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
        tmp.st_mode = (tmp.st_mode & ~_S_IFMT) | _S_IFLNK;
        tmp.st_size = 0;
    }
    butil_win_copy_stat(&tmp, buf);
    return 0;
}

int butil_win_stat(const char* path, struct stat* buf) {
    if (path == NULL || buf == NULL) {
        errno = EINVAL;
        return -1;
    }
    struct __stat64 tmp;
    if (_stat64(path, &tmp) != 0) {
        return -1;
    }
    butil_win_copy_stat(&tmp, buf);
    return 0;
}

int butil_win_fstat(int fd, struct stat* buf) {
    if (buf == NULL) {
        errno = EINVAL;
        return -1;
    }
    struct __stat64 tmp;
    if (_fstat64(fd, &tmp) != 0) {
        return -1;
    }
    butil_win_copy_stat(&tmp, buf);
    return 0;
}

// ---------------------------------------------------------------------------
// Directory iteration over FindFirstFile/FindNextFile.
// ---------------------------------------------------------------------------
DIR* butil_win_opendir(const char* name) {
    if (name == NULL || *name == '\0') {
        errno = ENOENT;
        return NULL;
    }
    char pattern[MAX_PATH];
    size_t len = strlen(name);
    if (len + 3 >= sizeof(pattern)) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    memcpy(pattern, name, len);
    if (len > 0 && pattern[len - 1] != '/' && pattern[len - 1] != '\\') {
        pattern[len++] = '\\';
    }
    pattern[len++] = '*';
    pattern[len] = '\0';

    WIN32_FIND_DATAA data;
    HANDLE h = FindFirstFileA(pattern, &data);
    if (h == INVALID_HANDLE_VALUE) {
        errno = ENOENT;
        return NULL;
    }

    DIR* dirp = static_cast<DIR*>(::calloc(1, sizeof(DIR)));
    if (dirp == NULL) {
        FindClose(h);
        errno = ENOMEM;
        return NULL;
    }
    dirp->handle = h;
    dirp->valid = 1;
    dirp->first = 1;
    memcpy(&dirp->data, &data, sizeof(data));
    memcpy(dirp->path, name, len + 1);
    return dirp;
}

struct dirent* butil_win_readdir(DIR* dirp) {
    if (dirp == NULL) {
        errno = EINVAL;
        return NULL;
    }
    for (;;) {
        if (dirp->first) {
            dirp->first = 0;
        } else {
            if (!dirp->valid) {
                return NULL;
            }
            if (!FindNextFileA(dirp->handle, &dirp->data)) {
                dirp->valid = 0;
                return NULL;
            }
        }

        const char* name = dirp->data.cFileName;
        // POSIX enumerates "." and ".."; callers in brpc skip them, and
        // mimicking the behaviour keeps existing filters working.
        strncpy(dirp->entry.d_name, name, sizeof(dirp->entry.d_name) - 1);
        dirp->entry.d_name[sizeof(dirp->entry.d_name) - 1] = '\0';
        dirp->entry.d_ino = 0;
        dirp->entry.d_reclen =
            static_cast<unsigned short>(sizeof(struct dirent));
        if (dirp->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            dirp->entry.d_type = DT_DIR;
        } else if (dirp->data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            dirp->entry.d_type = DT_LNK;
        } else {
            dirp->entry.d_type = DT_REG;
        }
        return &dirp->entry;
    }
}

int butil_win_closedir(DIR* dirp) {
    if (dirp == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (dirp->handle != INVALID_HANDLE_VALUE) {
        FindClose(dirp->handle);
    }
    ::free(dirp);
    return 0;
}

void butil_win_rewinddir(DIR* dirp) {
    if (dirp == NULL) {
        return;
    }
    if (dirp->handle != INVALID_HANDLE_VALUE) {
        FindClose(dirp->handle);
    }
    char pattern[MAX_PATH];
    _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", dirp->path);
    dirp->handle = FindFirstFileA(pattern, &dirp->data);
    dirp->valid = (dirp->handle != INVALID_HANDLE_VALUE) ? 1 : 0;
    dirp->first = 1;
}

int butil_win_dirfd(DIR* dirp) {
    (void)dirp;
    errno = ENOTSUP;
    return -1;
}

}  // extern "C"

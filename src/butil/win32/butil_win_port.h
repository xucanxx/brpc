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

// Windows platform layer for brpc.
//
// This header is force-included (/FI) into every translation unit on Windows.
// It maps the subset of the POSIX API that brpc relies on onto Win32/UCRT
// equivalents, using the *same names* so that call sites stay untouched:
//
//   - names the CRT already provides with compatible semantics are used as-is
//   - names the CRT provides under a different name get an object-like alias
//   - names the CRT does not provide get a butil_win_* helper plus an alias
//   - names that collide with a brpc member name cannot become function-like
//     macros (the preprocessor would mangle the member declaration), so those
//     keep an object-like alias where possible and are otherwise wrapped at
//     their (few) call sites.
//
// Winsock's SOCKET fits in an int on the IFS layer, which is why brpc's
// existing int-based descriptor model keeps working unchanged.
//
// Ordering matters: every SDK/CRT header must be included *before* any
// #define below, because macro substitution happens before parsing.

#ifndef BUTIL_WIN32_BUTIL_WIN_PORT_H
#define BUTIL_WIN32_BUTIL_WIN_PORT_H

#if !defined(_WIN32)
#error "butil_win_port.h is Windows only"
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

// butil/containers/stack_container.h still names std::allocator<T>::pointer,
// which C++17 deprecated. brpc targets C++17 on MSVC, so silence the warning
// rather than fork the Chromium-derived container. Must precede <memory>.
#ifndef _SILENCE_CXX17_OLD_ALLOCATOR_MEMBERS_DEPRECATION_WARNING
#define _SILENCE_CXX17_OLD_ALLOCATOR_MEMBERS_DEPRECATION_WARNING
#endif

// ---------------------------------------------------------------------------
// 1. System headers. winsock2.h must precede windows.h.
// ---------------------------------------------------------------------------
// build_config.h defines OS_WIN / COMPILER_MSVC, which every #if below (here
// and in the rest of brpc) relies on.
#include "butil/build_config.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <mstcpip.h>
#include <windows.h>
#include <intrin.h>
#include <process.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/utime.h>
#include <sys/timeb.h>
#include <malloc.h>
#include <stdlib.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>

// ---------------------------------------------------------------------------
// 2. Neutralise identifiers that the Windows SDK steals from brpc.
// ---------------------------------------------------------------------------
// wingdi.h does `#define ERROR 0`. butil/logging.h re-establishes the same
// definition (plus BLOG_0) so that LOG(ERROR) keeps working; nothing else in
// brpc uses ERROR as a name.
#ifdef ERROR
#undef ERROR
#define ERROR 0
#endif

// winnt.h does `#define DELETE (0x00010000L)`, which collides with the HTTP
// verb token and the CouchbaseOperations enum. brpc never requests DELETE
// access rights.
#ifdef DELETE
#undef DELETE
#endif

#ifdef GetMessage
#undef GetMessage
#endif
#ifdef Yield
#undef Yield
#endif
#ifdef CreateFile
#undef CreateFile
#endif

// glibc <sys/cdefs.h> macros that brpc headers rely on arriving transitively.
// Every bthread/butil public header opens with __BEGIN_DECLS and closes with
// __END_DECLS. Those functions are defined in .cpp files inside `extern "C"`,
// so the declarations must carry C linkage too or MSVC rejects the definition
// with C2732 (linkage specification conflict).
#ifndef __BEGIN_DECLS
#ifdef __cplusplus
#define __BEGIN_DECLS extern "C" {
#else
#define __BEGIN_DECLS
#endif
#endif
#ifndef __END_DECLS
#ifdef __cplusplus
#define __END_DECLS }
#else
#define __END_DECLS
#endif
#endif

// GCC attribute syntax. brpc uses __attribute__((noinline)), ((unused)),
// ((format)), ((aligned)) and ((deprecated)) on declarations that must keep
// their signatures. MSVC expresses the same intent with __declspec, which
// butil/compiler_specific.h already applies where it matters, so a blanket
// no-op expansion is correct for the remaining declaration-only uses. This is
// intentionally not the other way round (mapping __declspec onto
// __attribute__) so that system headers stay untouched.
#ifndef __attribute__
#define __attribute__(x)
#endif

// ---------------------------------------------------------------------------
// 3. Types the UCRT does not define.
// ---------------------------------------------------------------------------
#ifndef _SSIZE_T_DEFINED
typedef intptr_t ssize_t;
#define _SSIZE_T_DEFINED
#endif

#ifndef _PID_T_DEFINED
typedef int pid_t;
#define _PID_T_DEFINED
#endif

#ifndef _MODE_T_DEFINED
typedef unsigned short mode_t;
#define _MODE_T_DEFINED
#endif

#ifndef _UID_T_DEFINED
typedef unsigned int uid_t;
#define _UID_T_DEFINED
#endif

#ifndef _GID_T_DEFINED
typedef unsigned int gid_t;
#define _GID_T_DEFINED
#endif

#ifndef _NLINK_T_DEFINED
typedef unsigned short nlink_t;
#define _NLINK_T_DEFINED
#endif

#ifndef _SOCKLEN_T_DEFINED
typedef int socklen_t;
#define _SOCKLEN_T_DEFINED
#endif

#ifndef _IN_ADDR_T_DEFINED
typedef unsigned int in_addr_t;
#define _IN_ADDR_T_DEFINED
#endif

#ifndef _SA_FAMILY_T_DEFINED
typedef unsigned short sa_family_t;
#define _SA_FAMILY_T_DEFINED
#endif

// POSIX guards the clock id declaration behind `_CLOCKID_T_DEFINED`. The UCRT
// already declares struct timespec (VS2015+) and time_t.
#ifndef _CLOCKID_T_DEFINED
typedef int clockid_t;
#define _CLOCKID_T_DEFINED
#endif

// ---------------------------------------------------------------------------
// 3b. GCC compiler builtins used by portable brpc headers and inline
//     templates. Mapping them here lets every call site keep its original
//     spelling instead of sprinkling #ifdef over shared code.
// ---------------------------------------------------------------------------
#ifndef __builtin_expect
#define __builtin_expect(exp, c) (exp)
#endif

#ifndef __builtin_unreachable
#define __builtin_unreachable() __assume(0)
#endif

#ifndef __builtin_offsetof
// MSVC supports __builtin_offsetof natively (VS2019 16.8+); only older
// compilers need the emulation, which would break constexpr uses such as
// `static constexpr size_t n = offsetof(T, m)` in abseil.
#if !defined(_MSC_VER)
#define __builtin_offsetof(type, member) ((size_t)&(((type*)0)->member))
#endif
#endif

// GNU spells the alignment operator with a trailing dunder run; MSVC uses the
// C++11 keyword form.
#ifndef __alignof__
#define __alignof__ __alignof
#endif

#ifndef __builtin_memcpy
#define __builtin_memcpy memcpy
#endif

// Bit-manipulation builtins map onto the <intrin.h> scan intrinsics. Note that
// `unsigned long` is 32-bit on Windows even on x64, so these operate on 32 bits
// just like the GCC originals do on LP64 targets' `unsigned int` variety.
static __inline int butil_win_builtin_ctz(unsigned int x) {
    unsigned long idx;
    _BitScanForward(&idx, x);
    return (int)idx;
}

static __inline int butil_win_builtin_clz(unsigned int x) {
    unsigned long idx;
    _BitScanReverse(&idx, x);
    return 31 - (int)idx;
}

#ifndef __builtin_ctz
#define __builtin_ctz(x) butil_win_builtin_ctz((unsigned int)(x))
#endif

#ifndef __builtin_ctzl
#define __builtin_ctzl(x) butil_win_builtin_ctz((unsigned int)(x))
#endif

#ifndef __builtin_clz
#define __builtin_clz(x) butil_win_builtin_clz((unsigned int)(x))
#endif

#ifndef __builtin_popcount
#define __builtin_popcount(x) __popcnt((unsigned int)(x))
#endif

// ---------------------------------------------------------------------------
// 4. Syscall-style vector/io types (sys/uio.h, dirent.h) that have no UCRT
//    equivalent. Defined here so the helpers in section 8 can use them.
// ---------------------------------------------------------------------------
#if defined(_IOVEC_DEFINED)
// already provided by a real header
#else
#ifndef _IOVEC_DEFINED
#define _IOVEC_DEFINED
struct iovec {
    void* iov_base;
    size_t iov_len;
};
#endif
#endif

#ifndef BUTIL_WIN_DIR_DEFINED
#define BUTIL_WIN_DIR_DEFINED

#define DT_UNKNOWN 0
#define DT_FIFO 1
#define DT_CHR 2
#define DT_DIR 4
#define DT_BLK 6
#define DT_REG 8
#define DT_LNK 10
#define DT_SOCK 12
#define DT_WHT 14

#define IFTODT(mode) (((mode) & 0170000) >> 12)
#define DTTOIF(dirtype) ((dirtype) << 12)

struct dirent {
    // POSIX only guarantees this member; brpc reads d_name and d_type.
    long d_ino;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[MAX_PATH];
};

// Opaque to callers, but fully defined here so that butil_win_port.cpp can
// allocate and mutate it without a second private header.
struct butil_win_DIR {
    HANDLE handle;
    WIN32_FIND_DATAA data;
    struct dirent entry;
    int first;
    int valid;
    char path[MAX_PATH];
};

typedef struct butil_win_DIR DIR;
#endif  // BUTIL_WIN_DIR_DEFINED

// struct pollfd is NOT defined here: winsock2.h already declares
//     typedef struct pollfd { SOCKET fd; SHORT events; SHORT revents; } WSAPOLLFD;
// (under _WIN32_WINNT >= 0x0600), so the tag `pollfd` resolves to WSAPOLLFD and
// call sites keep using the bare tag. Its SOCKET fd field accepts both a raw
// socket (always fits in int in practice) and a CRT file descriptor.

// ---------------------------------------------------------------------------
// 5. Constants and flags.
// ---------------------------------------------------------------------------
// open(2) flags with no Windows meaning.
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0
#endif
#ifndef O_DIRECT
#define O_DIRECT 0
#endif
#ifndef O_SYNC
#define O_SYNC 0
#endif
#ifndef O_DSYNC
#define O_DSYNC 0
#endif
#ifndef O_NOCTTY
#define O_NOCTTY 0
#endif
#ifndef O_ASYNC
#define O_ASYNC 0
#endif
#ifndef O_ACCMODE
#define O_ACCMODE (O_RDONLY | O_WRONLY | O_RDWR)
#endif

// access(2) modes: the UCRT only has 0/2/4/6.
#ifndef F_OK
#define F_OK 0
#endif
#ifndef X_OK
#define X_OK 0
#endif

// Clock ids.
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#endif
#ifndef CLOCK_PROCESS_CPUTIME_ID
#define CLOCK_PROCESS_CPUTIME_ID 2
#endif
#ifndef CLOCK_THREAD_CPUTIME_ID
#define CLOCK_THREAD_CPUTIME_ID 3
#endif
#ifndef TIMER_ABSTIME
#define TIMER_ABSTIME 1
#endif

// mmap(2)
#ifndef PROT_NONE
#define PROT_NONE 0x0
#endif
#ifndef PROT_READ
#define PROT_READ 0x1
#endif
#ifndef PROT_WRITE
#define PROT_WRITE 0x2
#endif
#ifndef PROT_EXEC
#define PROT_EXEC 0x4
#endif

#ifndef MAP_SHARED
#define MAP_SHARED 0x01
#endif
#ifndef MAP_PRIVATE
#define MAP_PRIVATE 0x02
#endif
#ifndef MAP_FIXED
#define MAP_FIXED 0x10
#endif
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS 0x20
#endif
#ifndef MAP_ANON
#define MAP_ANON MAP_ANONYMOUS
#endif
#ifndef MAP_FAILED
#define MAP_FAILED ((void*)-1)
#endif
#ifndef MS_ASYNC
#define MS_ASYNC 1
#endif
#ifndef MS_INVALIDATE
#define MS_INVALIDATE 2
#endif
#ifndef MS_SYNC
#define MS_SYNC 4
#endif

// poll(2). These match WSAPoll's POLLRDNORM/POLLWRNORM/POLLERR values.
#ifndef POLLRDNORM
#define POLLRDNORM 0x0100
#endif
#ifndef POLLRDBAND
#define POLLRDBAND 0x0200
#endif
#ifndef POLLIN
#define POLLIN (POLLRDNORM | POLLRDBAND)
#endif
#ifndef POLLPRI
#define POLLPRI 0x0400
#endif
#ifndef POLLWRNORM
#define POLLWRNORM 0x0010
#endif
#ifndef POLLOUT
#define POLLOUT (POLLWRNORM)
#endif
#ifndef POLLERR
#define POLLERR 0x0001
#endif
#ifndef POLLHUP
#define POLLHUP 0x0002
#endif
#ifndef POLLNVAL
#define POLLNVAL 0x0004
#endif

// errno values that POSIX has but UCRT does not declare. brpc returns them
// from load balancers and Controller::SetFailed, so they must exist.
#ifndef EHOSTDOWN
#define EHOSTDOWN 10050
#endif
#ifndef ESHUTDOWN
#define ESHUTDOWN 10058
#endif
#ifndef EWOULDBLOCK
#define EWOULDBLOCK EAGAIN
#endif

// sysconf(3)
#ifndef _SC_OPEN_MAX
#define _SC_OPEN_MAX 4
#endif
#ifndef _SC_PAGESIZE
#define _SC_PAGESIZE 30
#endif
#ifndef _SC_PAGE_SIZE
#define _SC_PAGE_SIZE _SC_PAGESIZE
#endif
#ifndef _SC_NPROCESSORS_CONF
#define _SC_NPROCESSORS_CONF 83
#endif
#ifndef _SC_NPROCESSORS_ONLN
#define _SC_NPROCESSORS_ONLN 84
#endif

// fcntl(2)
#ifndef F_DUPFD
#define F_DUPFD 0
#endif
#ifndef F_GETFD
#define F_GETFD 1
#endif
#ifndef F_SETFD
#define F_SETFD 2
#endif
#ifndef F_GETFL
#define F_GETFL 3
#endif
#ifndef F_SETFL
#define F_SETFL 4
#endif
#ifndef FD_CLOEXEC
#define FD_CLOEXEC 1
#endif

// ioctl(2)
#ifndef FIONBIO
#define FIONBIO _IOW('f', 126, u_long)
#endif
#ifndef FIONREAD
#define FIONREAD _IOR('f', 127, u_long)
#endif

// flock(2)
#ifndef LOCK_SH
#define LOCK_SH 1
#endif
#ifndef LOCK_EX
#define LOCK_EX 2
#endif
#ifndef LOCK_NB
#define LOCK_NB 4
#endif
#ifndef LOCK_UN
#define LOCK_UN 8
#endif

// dlfcn.h
#ifndef RTLD_LAZY
#define RTLD_LAZY 0
#endif
#ifndef RTLD_NOW
#define RTLD_NOW 0
#endif
#ifndef RTLD_GLOBAL
#define RTLD_GLOBAL 0
#endif
#ifndef RTLD_LOCAL
#define RTLD_LOCAL 0
#endif
#ifndef RTLD_DEFAULT
#define RTLD_DEFAULT ((void*)0)
#endif
#ifndef RTLD_NEXT
#define RTLD_NEXT ((void*)-1)
#endif

// POSIX signal numbers referenced by brpc.
#ifndef SIGHUP
#define SIGHUP 1
#endif
#ifndef SIGINT
#define SIGINT 2
#endif
#ifndef SIGQUIT
#define SIGQUIT 3
#endif
#ifndef SIGILL
#define SIGILL 4
#endif
#ifndef SIGTRAP
#define SIGTRAP 5
#endif
#ifndef SIGABRT
#define SIGABRT 6
#endif
#ifndef SIGBUS
#define SIGBUS 7
#endif
#ifndef SIGFPE
#define SIGFPE 8
#endif
#ifndef SIGKILL
#define SIGKILL 9
#endif
#ifndef SIGUSR1
#define SIGUSR1 10
#endif
#ifndef SIGSEGV
#define SIGSEGV 11
#endif
#ifndef SIGUSR2
#define SIGUSR2 12
#endif
#ifndef SIGPIPE
#define SIGPIPE 13
#endif
#ifndef SIGALRM
#define SIGALRM 14
#endif
#ifndef SIGTERM
#define SIGTERM 15
#endif
#ifndef SIGCHLD
#define SIGCHLD 17
#endif
#ifndef SIGCONT
#define SIGCONT 18
#endif
#ifndef SIGSTOP
#define SIGSTOP 19
#endif
#ifndef SIGTTIN
#define SIGTTIN 21
#endif
#ifndef SIGTTOU
#define SIGTTOU 22
#endif
#ifndef SIGURG
#define SIGURG 23
#endif
#ifndef SIGXCPU
#define SIGXCPU 24
#endif
#ifndef SIGXFSZ
#define SIGXFSZ 25
#endif
#ifndef SIGVTALRM
#define SIGVTALRM 26
#endif
#ifndef SIGPROF
#define SIGPROF 27
#endif
#ifndef SIGWINCH
#define SIGWINCH 28
#endif
#ifndef SIGSYS
#define SIGSYS 31
#endif
#ifndef NSIG
#define NSIG 32
#endif
#ifndef SIG_ERR
#define SIG_ERR ((void (*)(int))-1)
#endif

// The UCRT's <sys/stat.h> knows S_IFREG/S_IFDIR/S_IFCHR/S_IFIFO but not the
// symlink bits, because NTFS reparse points are reported as directories or
// files. butil_win_lstat() synthesises S_IFLNK, so the accessors must handle
// it.
#ifndef _S_IFLNK
#define _S_IFLNK 0xA000
#endif
#ifndef S_IFLNK
#define S_IFLNK _S_IFLNK
#endif
#ifndef S_ISLNK
#define S_ISLNK(m) (((m) & _S_IFMT) == _S_IFLNK)
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_ISCHR
#define S_ISCHR(m) (((m) & _S_IFMT) == _S_IFCHR)
#endif
#ifndef S_ISFIFO
#define S_ISFIFO(m) (((m) & _S_IFMT) == _S_IFIFO)
#endif
#ifndef S_ISBLK
#define S_ISBLK(m) 0
#endif
#ifndef S_ISSOCK
#define S_ISSOCK(m) 0
#endif

// STD* stream numbers (the CRT defines these but some POSIX code re-derives
// them).
#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#endif
#ifndef STDOUT_FILENO
#define STDOUT_FILENO 1
#endif
#ifndef STDERR_FILENO
#define STDERR_FILENO 2
#endif

// ---------------------------------------------------------------------------
// 6. Helpers implemented in butil_win_port.cpp.
// ---------------------------------------------------------------------------
#ifdef __cplusplus
extern "C" {
#endif

// Classifies a descriptor as a WinSock socket (1) or CRT fd (0).
int butil_win_is_socket(int fd);
// Translate a WSA error code into the closest errno value.
int butil_win_wsa_to_errno(int wsa_error);
// Set errno from WSAGetLastError() and return -1.
int butil_win_set_errno_from_wsa(void);

int butil_win_close(int fd);
long butil_win_read(int fd, void* buf, size_t count);
long butil_win_write(int fd, const void* buf, size_t count);

int butil_win_ftruncate(int fd, int64_t length);
int butil_win_truncate(const char* path, int64_t length);
int butil_win_fsync(int fd);
int butil_win_pipe(int fds[2]);
int butil_win_pipe2(int fds[2], int flags);
int butil_win_poll(struct pollfd* fds, unsigned long nfds, int timeout);

void* butil_win_mmap(void* addr, size_t length, int prot, int flags,
                     int fd, int64_t offset);
int butil_win_munmap(void* addr, size_t length);
int butil_win_mprotect(void* addr, size_t len, int prot);
int butil_win_msync(void* addr, size_t length, int flags);

void* butil_win_dlopen(const char* filename, int flags);
void* butil_win_dlsym(void* handle, const char* symbol);
int butil_win_dlclose(void* handle);
char* butil_win_dlerror(void);

char* butil_win_basename(const char* path);
char* butil_win_dirname(const char* path);
char* butil_win_realpath(const char* path, char* resolved_path);

ssize_t butil_win_readv(int fd, const struct iovec* iov, int iovcnt);
ssize_t butil_win_writev(int fd, const struct iovec* iov, int iovcnt);
ssize_t butil_win_pread(int fd, void* buf, size_t count, int64_t offset);
ssize_t butil_win_pwrite(int fd, const void* buf, size_t count, int64_t offset);

void* butil_win_memmem(const void* haystack, size_t haystacklen,
                       const void* needle, size_t needlelen);
char* butil_win_strndup(const char* s, size_t n);
char* butil_win_strtok_r(char* str, const char* delim, char** saveptr);
struct tm* butil_win_localtime_r(const time_t* timep, struct tm* result);
struct tm* butil_win_gmtime_r(const time_t* timep, struct tm* result);
int butil_win_rand_r(unsigned int* seed);
int butil_win_clock_gettime(int clock_id, struct timespec* tp);
int butil_win_gettimeofday(struct timeval* tv, void* tz);
unsigned int butil_win_sleep(unsigned int seconds);
int butil_win_usleep(unsigned int usec);
int butil_win_nanosleep(const struct timespec* req, struct timespec* rem);
unsigned int butil_win_alarm(unsigned int seconds);
int butil_win_sched_yield(void);
long butil_win_sysconf(int name);
int butil_win_getpagesize(void);
pid_t butil_win_getppid(void);
pid_t butil_win_fork(void);

int butil_win_fcntl(int fd, int cmd, ...);
int butil_win_ioctl(int fd, unsigned long request, ...);
int butil_win_flock(int fd, int operation);

FILE* butil_win_popen(const char* command, const char* type);
int butil_win_pclose(FILE* stream);

int butil_win_lstat(const char* path, struct stat* buf);
int butil_win_stat(const char* path, struct stat* buf);
int butil_win_fstat(int fd, struct stat* buf);

DIR* butil_win_opendir(const char* name);
struct dirent* butil_win_readdir(DIR* dirp);
int butil_win_closedir(DIR* dirp);
void butil_win_rewinddir(DIR* dirp);
int butil_win_dirfd(DIR* dirp);

#ifdef __cplusplus
}  // extern "C"
#endif

// ---------------------------------------------------------------------------
// 7. Aliases.
// ---------------------------------------------------------------------------

// 7a. String/time routines that MSVC spells with a leading underscore or that
//     POSIX declares in <strings.h>/<time.h>.
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#define strdup _strdup
#define strndup butil_win_strndup
#define strtok_r butil_win_strtok_r
#define localtime_r butil_win_localtime_r
#define gmtime_r butil_win_gmtime_r
#define rand_r butil_win_rand_r
#define memmem butil_win_memmem
#define basename butil_win_basename
#define dirname butil_win_dirname
#define realpath butil_win_realpath

// 7b. File descriptor routines. The UCRT already declares open/lseek/unlink/
//     access/chmod/dup/dup2/isatty/fileno/chdir/rmdir/getcwd/getpid under
//     their POSIX names (the non-underscore aliases are on by default), so
//     only the genuinely absent ones are mapped here.
#define ftruncate(fd, len) butil_win_ftruncate((fd), (int64_t)(len))
#define truncate(path, len) butil_win_truncate((path), (int64_t)(len))
#define fsync butil_win_fsync
#define fdatasync butil_win_fsync
#define pread butil_win_pread
#define pwrite butil_win_pwrite
#define readv butil_win_readv
#define writev butil_win_writev
#define lstat butil_win_lstat
#define flock butil_win_flock

// `mkdir` takes a mode on POSIX which _mkdir rejects: drop the argument.
#define mkdir(path, mode) _mkdir(path)

// 7c. Process / threading / time.
#define getpid _getpid
#define getppid butil_win_getppid
#define fork butil_win_fork
#define pipe butil_win_pipe
#define pipe2 butil_win_pipe2
#define poll butil_win_poll
#define sched_yield butil_win_sched_yield
#define sysconf butil_win_sysconf
#define getpagesize butil_win_getpagesize
#define sleep butil_win_sleep
#define usleep butil_win_usleep
#define nanosleep butil_win_nanosleep
#define alarm butil_win_alarm
#define clock_gettime butil_win_clock_gettime
#define gettimeofday butil_win_gettimeofday

// 7d. Memory mapping.
#define mmap butil_win_mmap
#define munmap butil_win_munmap
#define mprotect butil_win_mprotect
#define msync butil_win_msync

// 7e. Dynamic loading.
#define dlopen butil_win_dlopen
#define dlsym butil_win_dlsym
#define dlclose butil_win_dlclose
#define dlerror butil_win_dlerror

// 7f. Directory iteration.
#define opendir butil_win_opendir
#define readdir butil_win_readdir
#define closedir butil_win_closedir
#define rewinddir butil_win_rewinddir
#define dirfd butil_win_dirfd

// 7g. Misc.
#define fcntl butil_win_fcntl
#define popen butil_win_popen
#define pclose butil_win_pclose

// 7h. Deliberately NOT aliased:
//   - `close`, `read`, `write`: defined as real symbols in butil_win_port.cpp
//     so they dispatch to closesocket()/recv()/send() when handed a socket and
//     to the CRT otherwise. They cannot be macros because those names are also
//     member functions (std::ifstream::read, bvar::FileDumper::close).
//   - `socket`, `bind`, `connect`, `accept`, `listen`, `send`, `recv`,
//     `getsockopt`, `setsockopt`, `getsockname`, `getpeername`: already
//     exported by ws2_32.dll against the same int-based ABI.
//   - `stat`: collides with a member name, handled at its call sites.
//   - `wait`, `signal`, `eventfd`: collide with member names in brpc.
//   - `ioctl`: brpc only issues FIONBIO, handled in fd_utility.cpp.
//   - `syscall`: brpc only calls SYS_preadv, in code excluded on Windows.

#endif  // BUTIL_WIN32_BUTIL_WIN_PORT_H

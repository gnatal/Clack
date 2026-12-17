#ifndef CLACK_PLATFORM_PLAT_FS_H
#define CLACK_PLATFORM_PLAT_FS_H

// Files and directories on POSIX and Windows (Part 17).
//
// Paths are UTF-8 everywhere. On Windows they are converted to UTF-16 and
// passed to the wide (`_w*`) C runtime calls, so a user name with accents in
// %APPDATA% works; the narrow calls would use the ANSI code page instead.
//
// Descriptors are C runtime descriptors on both systems (open/read/close),
// never sockets: those go through plat_net.h.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "core/err.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
// Windows opens files in text mode unless told otherwise, which rewrites
// "\n" and stops at 0x1A: every open here is binary.
#define PLAT_O_BINARY   O_BINARY
#define PLAT_O_CLOEXEC  O_NOINHERIT
// No symlink to refuse to follow: creating one needs a privilege ordinary
// users lack, and the data directories are per user.
#define PLAT_O_NOFOLLOW 0
#define PLAT_O_NONBLOCK 0  // No FIFOs to hang on.
#ifndef S_ISREG
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#endif
typedef struct _stat64 PlatStat;
#else
#include <fcntl.h>
#include <unistd.h>
#define PLAT_O_BINARY   0
#define PLAT_O_CLOEXEC  O_CLOEXEC
#define PLAT_O_NOFOLLOW O_NOFOLLOW
#define PLAT_O_NONBLOCK O_NONBLOCK
typedef struct stat PlatStat;
#endif

// Owner read/write (0600) for new files; Windows ignores it (the per-user
// profile directory's ACL already keeps other accounts out).
#define PLAT_MODE_PRIVATE_FILE 0600
#define PLAT_MODE_PUBLIC_FILE  0644

// open(2). PLAT_O_BINARY is added automatically. -1 with errno set.
int plat_open(const char *path, int flags, int mode);
int plat_close(int fd);
// Takes an advisory exclusive lock on an open file without blocking: 0, or
// -1 with errno EWOULDBLOCK when another process (or open) holds it. The
// lock ends when fd is closed (Part 22: one writer per segment directory).
int plat_lock_exclusive(int fd);
// read/write that accept any size_t (Windows takes unsigned int) and retry
// on EINTR. They may still return short counts.
ssize_t plat_read(int fd, void *buf, size_t len);
ssize_t plat_write(int fd, const void *buf, size_t len);
// Positioned I/O that leaves the file offset alone on POSIX. On Windows
// the offset moves; no caller mixes them with read/write on one descriptor.
ssize_t plat_pread(int fd, void *buf, size_t len, uint64_t offset);
ssize_t plat_pwrite(int fd, const void *buf, size_t len, uint64_t offset);
int64_t plat_lseek(int fd, int64_t offset, int whence);
int plat_fsync(int fd);
int plat_ftruncate(int fd, uint64_t size);

int plat_stat(const char *path, PlatStat *out);
// lstat: does not follow a final symlink (plain stat on Windows).
int plat_lstat(const char *path, PlatStat *out);
int plat_fstat(int fd, PlatStat *out);

// mkdir with mode 0700 on POSIX. EEXIST is reported like mkdir(2).
int plat_mkdir_private(const char *path);
// chmod 0700 / 0600; no-op on Windows (see above).
void plat_chmod_private_dir(const char *path);
void plat_chmod_private_file(const char *path);
int plat_unlink(const char *path);
int plat_rmdir(const char *path);
// Replaces `to` if it exists, on Windows too (MoveFileEx REPLACE_EXISTING).
int plat_rename(const char *from, const char *to);
bool plat_path_exists(const char *path);
// An existing directory this process may create files in.
bool plat_dir_is_writable(const char *path);

// fopen with UTF-8 paths. "b" is implied: every stream is binary.
FILE *plat_fopen(const char *path, const char *mode);

// Iterates the names in a directory, skipping "." and "..". Names are UTF-8.
typedef struct PlatDir PlatDir;
ErrCode plat_dir_open(const char *path, PlatDir **out_dir);
// Returns NULL at the end. The name is valid until the next call.
const char *plat_dir_next(PlatDir *dir);
void plat_dir_close(PlatDir **dir);

// A read-only view of the first `len` bytes of an open file: mmap(2) or
// MapViewOfFile. The view stays valid after the descriptor is closed.
typedef struct {
    const uint8_t *ptr;
    size_t len;
    void *handle;  // Windows: the file-mapping object.
} PlatFileMap;

ErrCode plat_map_file(int fd, size_t len, PlatFileMap *out_map);
void plat_unmap_file(PlatFileMap *map);
// The granularity offsets into a mapping must be a multiple of.
size_t plat_page_size(void);

#endif

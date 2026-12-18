#ifndef CLACK_PLATFORM_PLAT_FS_H
#define CLACK_PLATFORM_PLAT_FS_H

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
#define PLAT_O_BINARY   O_BINARY
#define PLAT_O_CLOEXEC  O_NOINHERIT
#define PLAT_O_NOFOLLOW 0
#define PLAT_O_NONBLOCK 0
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

#define PLAT_MODE_PRIVATE_FILE 0600
#define PLAT_MODE_PUBLIC_FILE  0644

int plat_open(const char *path, int flags, int mode);
int plat_close(int fd);
int plat_lock_exclusive(int fd);
ssize_t plat_read(int fd, void *buf, size_t len);
ssize_t plat_write(int fd, const void *buf, size_t len);
ssize_t plat_pread(int fd, void *buf, size_t len, uint64_t offset);
ssize_t plat_pwrite(int fd, const void *buf, size_t len, uint64_t offset);
int64_t plat_lseek(int fd, int64_t offset, int whence);
int plat_fsync(int fd);
int plat_ftruncate(int fd, uint64_t size);

int plat_stat(const char *path, PlatStat *out);
int plat_lstat(const char *path, PlatStat *out);
int plat_fstat(int fd, PlatStat *out);

int plat_mkdir_private(const char *path);
void plat_chmod_private_dir(const char *path);
void plat_chmod_private_file(const char *path);
int plat_unlink(const char *path);
int plat_rmdir(const char *path);
int plat_rename(const char *from, const char *to);
bool plat_path_exists(const char *path);
bool plat_dir_is_writable(const char *path);

FILE *plat_fopen(const char *path, const char *mode);

typedef struct PlatDir PlatDir;
ErrCode plat_dir_open(const char *path, PlatDir **out_dir);
const char *plat_dir_next(PlatDir *dir);
void plat_dir_close(PlatDir **dir);

typedef struct {
    const uint8_t *ptr;
    size_t len;
    void *handle;
} PlatFileMap;

ErrCode plat_map_file(int fd, size_t len, PlatFileMap *out_map);
void plat_unmap_file(PlatFileMap *map);
size_t plat_page_size(void);

#endif

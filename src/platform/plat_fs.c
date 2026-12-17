#include "platform/plat_fs.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <aclapi.h>
#include <direct.h>
#include <sddl.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/file.h>
#include <sys/mman.h>
#endif

// ===========================================================================
// Windows
// ===========================================================================

#if defined(_WIN32)

#define PLAT_WPATH_CHARS 1024

// UTF-8 -> UTF-16 into a fixed buffer. Invalid UTF-8 or an overlong path
// fails (EINVAL / ENAMETOOLONG) instead of being mangled into another name.
static bool plat_widen(const char *utf8, wchar_t out[PLAT_WPATH_CHARS]) {
    if (utf8 == NULL) {
        errno = EINVAL;
        return false;
    }
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, out, PLAT_WPATH_CHARS);
    if (n <= 0) {
        errno = (GetLastError() == ERROR_INSUFFICIENT_BUFFER) ? ENAMETOOLONG : EINVAL;
        return false;
    }
    return true;
}

static unsigned int plat_io_len(size_t len) {
    return (len > (size_t)INT_MAX) ? (unsigned int)INT_MAX : (unsigned int)len;
}

int plat_open(const char *path, int flags, int mode) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    if (!plat_widen(path, wpath)) {
        return -1;
    }
    int pmode = ((mode & 0200) != 0) ? (_S_IREAD | _S_IWRITE) : _S_IREAD;
    return _wopen(wpath, flags | O_BINARY, pmode);
}

int plat_close(int fd) {
    return _close(fd);
}

ssize_t plat_read(int fd, void *buf, size_t len) {
    return (ssize_t)_read(fd, buf, plat_io_len(len));
}

ssize_t plat_write(int fd, const void *buf, size_t len) {
    return (ssize_t)_write(fd, buf, plat_io_len(len));
}

static ssize_t plat_positioned(int fd, void *buf, size_t len, uint64_t offset, bool is_write) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.Offset = (DWORD)(offset & 0xFFFFFFFFu);
    ov.OffsetHigh = (DWORD)(offset >> 32);
    DWORD want = (len > (size_t)INT_MAX) ? (DWORD)INT_MAX : (DWORD)len;
    DWORD done = 0;
    BOOL ok = is_write ? WriteFile(h, buf, want, &done, &ov) : ReadFile(h, buf, want, &done, &ov);
    if (!ok) {
        if (!is_write && GetLastError() == ERROR_HANDLE_EOF) {
            return 0;
        }
        errno = EIO;
        return -1;
    }
    return (ssize_t)done;
}

ssize_t plat_pread(int fd, void *buf, size_t len, uint64_t offset) {
    return plat_positioned(fd, buf, len, offset, false);
}

ssize_t plat_pwrite(int fd, const void *buf, size_t len, uint64_t offset) {
    return plat_positioned(fd, (void *)buf, len, offset, true);
}

int64_t plat_lseek(int fd, int64_t offset, int whence) {
    return (int64_t)_lseeki64(fd, offset, whence);
}

int plat_fsync(int fd) {
    return _commit(fd);
}

int plat_ftruncate(int fd, uint64_t size) {
    if (size > (uint64_t)INT64_MAX) {
        errno = EINVAL;
        return -1;
    }
    errno_t rc = _chsize_s(fd, (__int64)size);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

int plat_stat(const char *path, PlatStat *out) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    return plat_widen(path, wpath) ? _wstat64(wpath, out) : -1;
}

int plat_lstat(const char *path, PlatStat *out) {
    return plat_stat(path, out);
}

int plat_fstat(int fd, PlatStat *out) {
    return _fstat64(fd, out);
}

// Part 20: tighten Windows data-directory and secret-file ACLs to owner +
// SYSTEM only (protected DACL, matching POSIX 0700 / 0600).
static void plat_win_restrict_acl(const wchar_t *wpath) {
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;GA;;;OW)(A;OICI;GA;;;SY)", SDDL_REVISION_1, &sd, NULL) ||
        sd == NULL) {
        return;
    }
    BOOL dacl_present = FALSE;
    BOOL dacl_defaulted = FALSE;
    PACL dacl = NULL;
    if (GetSecurityDescriptorDacl(sd, &dacl_present, &dacl, &dacl_defaulted) && dacl_present && dacl != NULL) {
        (void)SetNamedSecurityInfoW((LPWSTR)wpath, SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    NULL, NULL, dacl, NULL);
    }
    LocalFree(sd);
}

int plat_mkdir_private(const char *path) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    if (!plat_widen(path, wpath)) {
        return -1;
    }
    int rc = _wmkdir(wpath);
    if (rc == 0) {
        plat_win_restrict_acl(wpath);
    }
    return rc;
}

void plat_chmod_private_dir(const char *path) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    if (plat_widen(path, wpath)) {
        plat_win_restrict_acl(wpath);
    }
}

bool plat_dir_is_writable(const char *path) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    PlatStat st;
    // _waccess checks only the read-only attribute (mode 2 = write); X_OK
    // does not exist on Windows.
    return plat_widen(path, wpath) && _wstat64(wpath, &st) == 0 && S_ISDIR(st.st_mode) && _waccess(wpath, 2) == 0;
}

void plat_chmod_private_file(const char *path) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    if (plat_widen(path, wpath)) {
        plat_win_restrict_acl(wpath);
    }
}

int plat_unlink(const char *path) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    return plat_widen(path, wpath) ? _wunlink(wpath) : -1;
}

int plat_rmdir(const char *path) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    return plat_widen(path, wpath) ? _wrmdir(wpath) : -1;
}

int plat_rename(const char *from, const char *to) {
    wchar_t wfrom[PLAT_WPATH_CHARS];
    wchar_t wto[PLAT_WPATH_CHARS];
    if (!plat_widen(from, wfrom) || !plat_widen(to, wto)) {
        return -1;
    }
    // Unlike rename(2), _wrename fails when `to` exists; atomic replace is
    // what every caller (write temp file, then rename over) relies on.
    if (!MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        errno = EIO;
        return -1;
    }
    return 0;
}

FILE *plat_fopen(const char *path, const char *mode) {
    wchar_t wpath[PLAT_WPATH_CHARS];
    wchar_t wmode[8];
    size_t n = 0;
    if (!plat_widen(path, wpath) || mode == NULL) {
        return NULL;
    }
    // 'b' goes right after r/w/a: "wx" becomes "wbx" (C11 wants 'x' last).
    bool has_b = strchr(mode, 'b') != NULL;
    for (size_t i = 0; mode[i] != '\0' && n + 2 < sizeof(wmode) / sizeof(wmode[0]); i++) {
        wmode[n++] = (wchar_t)(unsigned char)mode[i];
        if (i == 0 && !has_b) {
            wmode[n++] = L'b';
        }
    }
    wmode[n] = L'\0';
    return _wfopen(wpath, wmode);
}

struct PlatDir {
    HANDLE find;
    bool has_pending;  // FindFirstFile already returned the first entry.
    WIN32_FIND_DATAW data;
    char name[MAX_PATH * 4];
};

ErrCode plat_dir_open(const char *path, PlatDir **out_dir) {
    if (path == NULL || out_dir == NULL) {
        return ERR_INVALID_ARG;
    }
    char pattern[PLAT_WPATH_CHARS];
    int len = snprintf(pattern, sizeof(pattern), "%s\\*", path);
    wchar_t wpattern[PLAT_WPATH_CHARS];
    if (len <= 0 || (size_t)len >= sizeof(pattern) || !plat_widen(pattern, wpattern)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    PlatDir *dir = calloc(1, sizeof(*dir));
    if (dir == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    dir->find = FindFirstFileW(wpattern, &dir->data);
    if (dir->find == INVALID_HANDLE_VALUE) {
        free(dir);
        return ERR_NOT_FOUND;
    }
    dir->has_pending = true;
    *out_dir = dir;
    return ERR_OK;
}

const char *plat_dir_next(PlatDir *dir) {
    while (dir != NULL) {
        if (!dir->has_pending && !FindNextFileW(dir->find, &dir->data)) {
            return NULL;
        }
        dir->has_pending = false;
        const wchar_t *w = dir->data.cFileName;
        if (wcscmp(w, L".") == 0 || wcscmp(w, L"..") == 0) {
            continue;
        }
        int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, dir->name, (int)sizeof(dir->name), NULL, NULL);
        if (n > 0) {
            return dir->name;
        }
    }
    return NULL;
}

void plat_dir_close(PlatDir **dir) {
    if (dir == NULL || *dir == NULL) {
        return;
    }
    FindClose((*dir)->find);
    free(*dir);
    *dir = NULL;
}

ErrCode plat_map_file(int fd, size_t len, PlatFileMap *out_map) {
    memset(out_map, 0, sizeof(*out_map));
    HANDLE file = (HANDLE)_get_osfhandle(fd);
    if (file == INVALID_HANDLE_VALUE || len == 0) {
        return ERR_INVALID_ARG;
    }
    uint64_t size = (uint64_t)len;
    HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, (DWORD)(size >> 32),
                                        (DWORD)(size & 0xFFFFFFFFu), NULL);
    if (mapping == NULL) {
        return ERR_IO;
    }
    void *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, len);
    if (view == NULL) {
        CloseHandle(mapping);
        return ERR_IO;
    }
    out_map->ptr = view;
    out_map->len = len;
    out_map->handle = mapping;
    return ERR_OK;
}

void plat_unmap_file(PlatFileMap *map) {
    if (map == NULL || map->ptr == NULL) {
        return;
    }
    UnmapViewOfFile(map->ptr);
    CloseHandle((HANDLE)map->handle);
    memset(map, 0, sizeof(*map));
}

size_t plat_page_size(void) {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    // MapViewOfFile offsets must be multiples of the allocation granularity
    // (64 KiB), not the 4 KiB page size.
    return (size_t)info.dwAllocationGranularity;
}

// ===========================================================================
// POSIX
// ===========================================================================

#else

int plat_open(const char *path, int flags, int mode) {
    int fd = -1;
    do {
        fd = open(path, flags, (mode_t)mode);
    } while (fd < 0 && errno == EINTR);
    return fd;
}

int plat_close(int fd) {
    return close(fd);
}

ssize_t plat_read(int fd, void *buf, size_t len) {
    ssize_t n = -1;
    do {
        n = read(fd, buf, len);
    } while (n < 0 && errno == EINTR);
    return n;
}

ssize_t plat_write(int fd, const void *buf, size_t len) {
    ssize_t n = -1;
    do {
        n = write(fd, buf, len);
    } while (n < 0 && errno == EINTR);
    return n;
}

ssize_t plat_pread(int fd, void *buf, size_t len, uint64_t offset) {
    if (offset > (uint64_t)INT64_MAX) {
        errno = EINVAL;
        return -1;
    }
    return pread(fd, buf, len, (off_t)offset);
}

ssize_t plat_pwrite(int fd, const void *buf, size_t len, uint64_t offset) {
    if (offset > (uint64_t)INT64_MAX) {
        errno = EINVAL;
        return -1;
    }
    return pwrite(fd, buf, len, (off_t)offset);
}

int64_t plat_lseek(int fd, int64_t offset, int whence) {
    return (int64_t)lseek(fd, (off_t)offset, whence);
}

int plat_fsync(int fd) {
    return fsync(fd);
}

int plat_ftruncate(int fd, uint64_t size) {
    if (size > (uint64_t)INT64_MAX) {
        errno = EINVAL;
        return -1;
    }
    return ftruncate(fd, (off_t)size);
}

int plat_stat(const char *path, PlatStat *out) {
    return stat(path, out);
}

int plat_lstat(const char *path, PlatStat *out) {
    return lstat(path, out);
}

int plat_fstat(int fd, PlatStat *out) {
    return fstat(fd, out);
}

int plat_mkdir_private(const char *path) {
    return mkdir(path, S_IRWXU);
}

void plat_chmod_private_dir(const char *path) {
    (void)chmod(path, S_IRWXU);
}

bool plat_dir_is_writable(const char *path) {
    return access(path, W_OK | X_OK) == 0;
}

void plat_chmod_private_file(const char *path) {
    (void)chmod(path, S_IRUSR | S_IWUSR);
}

int plat_unlink(const char *path) {
    return unlink(path);
}

int plat_rmdir(const char *path) {
    return rmdir(path);
}

int plat_rename(const char *from, const char *to) {
    return rename(from, to);
}

FILE *plat_fopen(const char *path, const char *mode) {
    return fopen(path, mode);
}

struct PlatDir {
    DIR *dir;
};

ErrCode plat_dir_open(const char *path, PlatDir **out_dir) {
    if (path == NULL || out_dir == NULL) {
        return ERR_INVALID_ARG;
    }
    DIR *d = opendir(path);
    if (d == NULL) {
        return ERR_NOT_FOUND;
    }
    PlatDir *dir = calloc(1, sizeof(*dir));
    if (dir == NULL) {
        closedir(d);
        return ERR_OUT_OF_MEMORY;
    }
    dir->dir = d;
    *out_dir = dir;
    return ERR_OK;
}

const char *plat_dir_next(PlatDir *dir) {
    if (dir == NULL) {
        return NULL;
    }
    struct dirent *entry = NULL;
    while ((entry = readdir(dir->dir)) != NULL) {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
            return entry->d_name;
        }
    }
    return NULL;
}

void plat_dir_close(PlatDir **dir) {
    if (dir == NULL || *dir == NULL) {
        return;
    }
    closedir((*dir)->dir);
    free(*dir);
    *dir = NULL;
}

ErrCode plat_map_file(int fd, size_t len, PlatFileMap *out_map) {
    memset(out_map, 0, sizeof(*out_map));
    if (fd < 0 || len == 0) {
        return ERR_INVALID_ARG;
    }
    void *ptr = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        return ERR_IO;
    }
    out_map->ptr = ptr;
    out_map->len = len;
    return ERR_OK;
}

void plat_unmap_file(PlatFileMap *map) {
    if (map == NULL || map->ptr == NULL) {
        return;
    }
    munmap((void *)map->ptr, map->len);
    memset(map, 0, sizeof(*map));
}

size_t plat_page_size(void) {
    long size = sysconf(_SC_PAGESIZE);
    return (size > 0) ? (size_t)size : 4096u;
}

#endif

bool plat_path_exists(const char *path) {
    PlatStat st;
    memset(&st, 0, sizeof(st));
    return path != NULL && plat_stat(path, &st) == 0;
}

// ===========================================================================
// Advisory locks
// ===========================================================================

#if defined(_WIN32)
int plat_lock_exclusive(int fd) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    OVERLAPPED at = {0};
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at)) {
        errno = EWOULDBLOCK;
        return -1;
    }
    return 0;
}
#else
int plat_lock_exclusive(int fd) {
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if (errno == EAGAIN) {
            errno = EWOULDBLOCK;
        }
        return -1;
    }
    return 0;
}
#endif

# `src/platform/` Notes

Extracted code comments for `src/platform/`, anchored by file and nearby symbol.

## `plat_a11y.h`
- **File overview:** Part 22: screen-reader bridge. The UI publishes a flat list of nodes (window points, top-left origin) and the OS layer mirrors it as native accessibility elements: NSAccessibility on macOS, UI Automation on Windows (plat_a11y_win.c) and AT-SPI2 on Linux (plat_a11y_linux.c, which does not register with the AT-SPI registry yet, so Orca does not find it). Elsewhere (plat_a11y_none.c) the calls are no-ops and plat_a11y_is_supported() is false.
- `#include <stdbool.h>` — Labels are copied; nothing is retained after the call returns.
- `const char *label;` — UTF-8.
- `bool plat_a11y_screen_reader_active(void);` — A screen reader is running (VoiceOver). Cheap enough to call per frame.
- `ErrCode plat_a11y_publish(void *native_window, const PlatA11yNode *nodes, size_t count);` — native_window: NSWindow * on macOS (SDL_PROP_WINDOW_COCOA_WINDOW_POINTER).
- `bool plat_a11y_take_press(size_t *out_index);` — Index of a node the screen reader pressed since the last call (VO-Space). The press also wakes the event loop.
- `void plat_a11y_announce(void *native_window, const char *text);` — Speaks text without moving focus (new message in the open channel).

## `plat_a11y_macos.m`
- **File overview:** Part 22: NSAccessibility bridge. The SDL window's content view gets one NSAccessibilityElement per published node, so VoiceOver can read and press Clack's custom-drawn controls. Manual retain/release (no ARC), like the rest of the project's Objective-C.
- `static atomic_long g_pending_press = -1;` — VoiceOver presses arrive on the main thread inside the event pump; the index is read back by the same thread.
- `NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined` — Wake the event loop: the app sleeps in SDL_WaitEvent while idle.
- `label = @"";` — Invalid UTF-8 cannot reach here, but never pass nil.
- `CGFloat height = view.bounds.size.height;` — The content view is not flipped: AppKit's origin is bottom-left.
- `while (g_elements.count < count) {` — Elements are reused by index so VoiceOver keeps its place.

## `plat_a11y_none.c`
- **File overview:** Part 22: platforms without a screen-reader bridge. Keyboard focus navigation still works there; only the OS-level tree is missing.

## `plat_acl_win.c`
- **File overview:** The Windows counterpart of chmod 0700 / 0600: takes access away from broad groups and stops inheritance.
- `static bool acl_is_specific_account(PSID sid) {` — An allow-list, so an unknown group loses access. Kept: SYSTEM, LocalService, NetworkService, Administrators, single services (`S-1-5-80-…`, but not "all services"), Entra ID accounts, owner rights, and local or domain accounts except Guest and the "every user / guest / computer" groups. A group that an administrator added by name is kept.
- `static bool acl_should_keep(` — Entries of named accounts stay because the hub and the operator are often different accounts: replacing the list with only the current user would let `--create-invite` lock a service out of its own database. Deny entries only take access away, so they stay too.
- `scan->has_dropped = old == NULL;` — A missing list means everyone has full access.
- `DWORD plat_win_private_acl(` — Works in memory only, so the rules can be tested under Wine. No list in `out_acl` means nothing to change; writing a folder's list walks every file below it, which would slow each start of a hub with many attachments.
- `((ACE_HEADER *)copy)->AceFlags &= (BYTE)~INHERITED_ACE;` — Inheritance ends here, so copied entries become the object's own.

## `plat_dl.c`
- `DWORD flags = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;` — LOAD_LIBRARY_SEARCH_DEFAULT_DIRS keeps the current directory out of the search order (DLL planting); the application folder is included.
- `return dlopen(path_utf8, RTLD_NOW | RTLD_LOCAL);` — RTLD_LOCAL: FFmpeg's symbols do not leak into later dlsym(RTLD_DEFAULT).
- `memcpy(&fn, &proc, sizeof(fn));` — FARPROC and PlatDlFn are both function pointers: same representation.
- `_Static_assert(sizeof(addr) == sizeof(fn), "function and data pointers differ in size");` — POSIX guarantees dlsym's result converts to a function pointer; ISO C does not allow the cast, so copy the representation instead.

## `plat_dl.h`
- **File overview:** Runtime library loading (Part 22: FFmpeg is loaded on first media use instead of at process start). dlopen/dlsym on POSIX, LoadLibraryW / GetProcAddress on Windows.
- `#include <stddef.h>` — Security: callers pass only names or paths fixed at build time (never anything from the network or a file), so no remote input chooses what code is loaded.
- `ErrCode plat_dl_open(const char *path_utf8, PlatLib **out_lib);` — Loads `path_utf8` (a bare file name uses the OS search order). The handle stays loaded for the whole run unless plat_dl_close is called. ERR_NOT_FOUND when the library cannot be loaded.
- `typedef void (*PlatDlFn)(void);` — The address of exported symbol `name`, or NULL. Returned as a generic function pointer: ISO C forbids converting a data pointer (dlsym's void *) to a function pointer, so the one conversion happens here.
- `ErrCode plat_dl_exe_dir(char *out, size_t out_size);` — The directory holding the running executable (no trailing separator), for libraries bundled next to it (Clack.app/Contents/libs, the AppImage, the Windows install folder). ERR_UNAVAILABLE when it cannot be found.

## `plat_fs.c`
- `#if defined(_WIN32)` — Windows
- `static bool plat_widen(const char *utf8, wchar_t out[PLAT_WPATH_CHARS]) {` — UTF-8 -> UTF-16 into a fixed buffer. Invalid UTF-8 or an overlong path fails (EINVAL / ENAMETOOLONG) instead of being mangled into another name.
- `static void plat_win_restrict(const char *path, bool is_dir) {` — The rules are in `plat_acl_win.c`. A failure is logged and not fatal: the hub may run on a FAT drive.
- `return plat_widen(path, wpath) && _wstat64(wpath, &st) == 0 && S_ISDIR(st.st_mode) && _wacces...` — _waccess checks only the read-only attribute (mode 2 = write); X_OK does not exist on Windows.
- `if (!MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {` — Unlike rename(2), _wrename fails when `to` exists; atomic replace is what every caller (write temp file, then rename over) relies on.
- `bool has_b = strchr(mode, 'b') != NULL;` — 'b' goes right after r/w/a: "wx" becomes "wbx" (C11 wants 'x' last).
- `bool has_pending;` — FindFirstFile already returned the first entry.
- `return (size_t)info.dwAllocationGranularity;` — MapViewOfFile offsets must be multiples of the allocation granularity (64 KiB), not the 4 KiB page size.
- `#else` — POSIX
- `#if defined(_WIN32)` — Advisory locks

## `plat_fs.h`
- **File overview:** Files and directories on POSIX and Windows (Part 17).
- `#include <stdbool.h>` — Paths are UTF-8 everywhere. On Windows they are converted to UTF-16 and passed to the wide (`_w*`) C runtime calls, so a user name with accents in %APPDATA% works; the narrow calls would use the ANSI code page instead.
- `#include <stdbool.h>` — Descriptors are C runtime descriptors on both systems (open/read/close), never sockets: those go through plat_net.h.
- `#define PLAT_O_BINARY   O_BINARY` — Windows opens files in text mode unless told otherwise, which rewrites "\n" and stops at 0x1A: every open here is binary.
- `#define PLAT_O_NOFOLLOW 0` — No symlink to refuse to follow: creating one needs a privilege ordinary users lack, and the data directories are per user.
- `#define PLAT_O_NONBLOCK 0` — No FIFOs to hang on.
- `#define PLAT_MODE_PRIVATE_FILE 0600` — Owner read/write (0600) for new files. Windows ignores it: a new file inherits the access list of its folder.
- `int plat_open(const char *path, int flags, int mode);` — open(2). PLAT_O_BINARY is added automatically. -1 with errno set.
- `int plat_lock_exclusive(int fd);` — Takes an advisory exclusive lock on an open file without blocking: 0, or -1 with errno EWOULDBLOCK when another process (or open) holds it. The lock ends when fd is closed (Part 22: one writer per segment directory).
- `ssize_t plat_read(int fd, void *buf, size_t len);` — read/write that accept any size_t (Windows takes unsigned int) and retry on EINTR. They may still return short counts.
- `ssize_t plat_pread(int fd, void *buf, size_t len, uint64_t offset);` — Positioned I/O that leaves the file offset alone on POSIX. On Windows the offset moves; no caller mixes them with read/write on one descriptor.
- `int plat_lstat(const char *path, PlatStat *out);` — lstat: does not follow a final symlink (plain stat on Windows).
- `int plat_mkdir_private(const char *path);` — mkdir with mode 0700 on POSIX. EEXIST is reported like mkdir(2).
- `void plat_chmod_private_dir(const char *path);` — chmod 0700 / 0600; on Windows an access list (`plat_acl_win.c`).
- `int plat_rename(const char *from, const char *to);` — Replaces `to` if it exists, on Windows too (MoveFileEx REPLACE_EXISTING).
- `bool plat_dir_is_writable(const char *path);` — An existing directory this process may create files in.
- `FILE *plat_fopen(const char *path, const char *mode);` — fopen with UTF-8 paths. "b" is implied: every stream is binary.
- `typedef struct PlatDir PlatDir;` — Iterates the names in a directory, skipping "." and "..". Names are UTF-8.
- `const char *plat_dir_next(PlatDir *dir);` — Returns NULL at the end. The name is valid until the next call.
- `typedef struct {` — A read-only view of the first `len` bytes of an open file: mmap(2) or MapViewOfFile. The view stays valid after the descriptor is closed.
- `void *handle;` — Windows: the file-mapping object.
- `size_t plat_page_size(void);` — The granularity offsets into a mapping must be a multiple of.

## `plat_idle.c`
- `DWORD idle = GetTickCount() - info.dwTime;` — Both are 32-bit tick counts: unsigned subtraction is right across the 49.7-day wrap.
- `static int64_t plat_idle_dbus(GDBusConnection *bus, const char *name, const char *path, const...` — One synchronous call returning a single integer. -1 when the service is missing or answers with anything else.
- `typedef struct {` — libXss's XScreenSaverInfo, declared here so no X11 headers are needed.
- `PlatXOpenDisplayFn open_display = (PlatXOpenDisplayFn)(uintptr_t)plat_dlsym(x11, "XOpenDispla...` — dlsym returns object pointers; POSIX guarantees they convert to function pointers, which ISO C alone does not.
- `#define PLAT_IDLE_WAYLAND_THRESHOLD_MS 10000u` — How long without input before the compositor reports idle. Shorter pauses read as 0 ms, so auto-Away can be up to this late; a smaller value wakes the monitor thread more often while someone types.
- `int64_t ms = plat_idle_wayland_ms(g_wayland_idle);` — Asked first: it is the only source on Sway and Hyprland, and needs no round trip.
- `if (ms < 0 && getenv("WAYLAND_DISPLAY") == NULL) {` — Under Wayland the X server is XWayland, which only sees input to X11 windows and would report someone typing in a Wayland app as idle.

## `plat_idle_wayland.c`
- **File overview:** Idle time from `ext-idle-notify-v1`. The protocol has no "how long" request: it only says when input stops for a while and when it returns, so a thread with its own connection listens from start to exit. libwayland-client is loaded at run time and the protocol tables are written by hand, so no Wayland headers, scanner or link-time library are needed.
- `typedef struct {` — `WlMessage` and `WlInterface` mirror `wl_message` and `wl_interface` from `wayland-util.h`, which are stable ABI.
- `static const WlInterface *k_get_notification_types[] = {&k_notification_interface, NULL, NULL};` — One entry per argument. The seat's interface is only known at run time and libwayland does not check it for requests.
- `static void idle_wl_on_idled(void *data, WlProxy *notification) {` — Input stopped `threshold_ms` ago, not now.
- `static void idle_wl_on_global(void *data, WlProxy *registry, uint32_t name, const char *inter...` — Only the first seat is watched; more than one is rare.
- `uint32_t opcode = (m->notifier_version >= IDLE_NOTIFIER_INPUT_IDLE_VERSION) ? IDLE_NOTIFIER_G...` — Version 2 can ignore idle inhibitors, which is what the other platforms measure. With version 1, a visible window that keeps the screen on (a video, a call) counts as activity.
- `static void idle_wl_on_globals_listed(void *data, WlProxy *callback, uint32_t serial) {` — The sync reply arrives after every global was announced. Without the protocol the thread ends here.
- `m->api.cancel_read(m->display);` — Required after every successful prepare_read that is not followed by read_events.

## `plat_idle.h`
- **File overview:** How long the whole desktop has had no keyboard or mouse input (Part 17), so a person typing in another app is not marked Away.
- `#include <stdint.h>` — macOS CGEventSourceSecondsSinceLastEventType Windows GetLastInputInfo Linux D-Bus: GNOME's org.gnome.Mutter.IdleMonitor, then the freedesktop org.freedesktop.ScreenSaver (KDE and others); both work on Wayland and X11. On Wayland compositors with ext-idle-notify-v1 (Sway, Hyprland and others) that comes first; see `plat_idle_wayland.c`. Without WAYLAND_DISPLAY, X11's MIT-SCREEN-SAVER extension is last, loaded at run time so the client never requires X11 libraries.
- `#include <stdint.h>` — May block for up to ~250 ms on Linux (a D-Bus round trip), so call it rarely: the client asks only when its own idle timer has already expired.
- `void plat_idle_start(void);` — Linux: starts the Wayland monitor, which cannot see input from before it started, so call it early. Main thread only, like the other two functions. A no-op elsewhere.
- `int64_t plat_idle_ms(void);` — Milliseconds since the last input anywhere; -1 when the OS does not say.

## `plat_mem.c`
- `#define PLAT_MEM_SMAPS_MAX_BYTES 4096u` — smaps_rollup is a few hundred bytes; anything larger is not what we expect.
- `static bool plat_mem_kb_after(const char *text, const char *key, uint64_t *out_kb) {` — Reads the number of kB after a "Key:" label at the start of a line.
- `const uint64_t cap_kb = UINT64_C(1) << 40;` — Both come from a kernel text file: cap them so the sum cannot wrap.
- `static bool plat_mem_malloc_dirty(uint64_t *out_bytes) {` — Walks this task's VM regions (what vmmap does) and sums dirty and swapped pages of the malloc regions. Only the benchmark calls it: a few hundred regions, well under a millisecond.
- `break;` — KERN_INVALID_ADDRESS: past the last region.
- `malloc_zone_statistics(NULL, &stats);` — NULL: every zone.
- `_HEAPINFO info = {0};` — The CRT heap walk counts every block in use; it is only run by the benchmark, never per frame.
- `static void plat_mem_query_linux_status_rss(PlatMemStats *out) {` — Fallback for Linux environments where /proc/self/smaps_rollup is absent or unreadable; parses VmRSS from /proc/self/status into rss_bytes.

## `plat_mem.h`
- **File overview:** Process memory figures for the Part 22 benchmarks (--bench-startup).
- `#include <stdbool.h>` — The numbers mean different things per OS, so each is named for what it measures rather than for an OS API: rss_bytes Resident pages, shared ones included (fonts, GPU driver and system libraries inflate it). footprint_bytes What the OS charges this process for: macOS phys_footprint, Linux Private_Dirty + swap from /proc/self/smaps_rollup, Windows PrivateUsage (private bytes). heap_in_use_bytes Bytes handed out by malloc and not yet freed (macOS malloc zones, glibc mallinfo2 uordblks + hblkhd, Windows CRT _heapwalk). heap_dirty_bytes CPU heap for the Part 22 `< 10 MB` app heap metric: macOS sums dirty + swapped pages of the MALLOC_* VM regions like vmmap does; Linux and Windows use heap_in_use_bytes when available (excluding GPU/Mesa/Direct3D private pages), falling back to footprint_bytes only when the C runtime exposes no heap query (e.g. musl). A figure the platform cannot report is 0 and its has_* flag is false.
- `void plat_mem_query(PlatMemStats *out);` — Fills *out (zeroed first). Never fails outright: unknown figures stay 0.
- `bool plat_proc_cpu_ns(uint64_t *out_cpu_ns);` — Total process CPU time (user + system across all threads) in nanoseconds (`getrusage(RUSAGE_SELF)` on POSIX, `GetProcessTimes` on Windows), used by `--bench-idle`.
- `bool plat_mem_parse_smaps_rollup(const char *text, uint64_t *out_private_bytes);` — Parses the "Private_Dirty:" and "Swap:" lines of a Linux smaps_rollup text into bytes. Pure; exposed for tests on every OS. Returns false when neither line is present.

## `plat_net.c`
- `#define PLAT_SEND_FLAGS 0` — macOS: SO_NOSIGPIPE per socket; Windows has no SIGPIPE.
- `#if defined(_WIN32)` — Windows: handle conversion and error mapping
- `static int plat_fd(SOCKET s) {` — See the header: socket handles fit in 24 bits, so this never truncates.
- `static void plat_set_errno_from_wsa(void) {` — Translates the last Winsock error into errno, so callers test errno only.
- `static atomic_int g_wsa_state;` — 0 = not started, 1 = starting, 2 = ready, 3 = failed.
- `Sleep(0);` — Another thread is starting Winsock right now.
- `SOCKET s = WSASocketW(family, type, protocol, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HAND...` — WSA_FLAG_NO_HANDLE_INHERIT: the Windows equivalent of SOCK_CLOEXEC.
- `BOOL report = FALSE;` — Otherwise an ICMP "port unreachable" from one peer makes the next recvfrom() fail with WSAECONNRESET, stalling a UDP relay loop.
- `return ioctlsocket(plat_sock(fd), (long)FIONBIO, &on) == 0;` — FIONBIO is defined as an unsigned bit pattern; ioctlsocket takes it as long.
- `errno = EINPROGRESS;` — Winsock's name for a non-blocking connect in flight.
- `return plat_send(fd, a, a_len);` — Huge: one buffer at a time.
- `ErrCode plat_wake_open(int *out_read_fd, int *out_write_fd) {` — A connected loopback TCP pair: WSAPoll cannot wait on a pipe. Bound to 127.0.0.1 with an ephemeral port, accepted once, then the listener closes, so nothing else can connect in between and stay connected unnoticed: the accepted peer must be the socket we just connected (checked by port).
- `#else` — POSIX
- `struct iovec iov[2] = {` — sendmsg's iovec is not const for historical reasons; it is only read.

## `plat_net.h`
- **File overview:** Sockets on POSIX and Windows (Part 17).
- `#include <stdbool.h>` — Every module that touches a socket includes this header instead of <sys/socket.h>, <netinet/*>, <arpa/inet.h>, <netdb.h> or <poll.h>.
- `#include <stdbool.h>` — Handles stay `int` everywhere (-1 = none), as OpenSSL's SSL_set_fd does on Windows too: a Winsock SOCKET is a kernel handle, and Windows keeps handle values below 2^24, so the narrowing in this file is lossless. Only this file converts between the two.
- `#include <stdbool.h>` — The wrappers set `errno` on failure (EAGAIN, EINPROGRESS, EINTR, ECONNRESET, ...) on every platform, so callers keep one error-handling path. Use plat_socket_close() for sockets, never close(): on Windows a socket is not a C runtime file descriptor.
- `ErrCode plat_net_init(void);` — Starts Winsock once per process (no-op elsewhere). Thread-safe; every plat_socket() call also makes sure it ran, so forgetting it is harmless.
- `int plat_socket(int family, int type, int protocol);` — A new socket that is not inherited by child processes. -1 on failure.
- `int plat_connect(int fd, const struct sockaddr *addr, socklen_t len);` — 0 on success, -1 with errno set. A non-blocking connect that is still running fails with errno == EINPROGRESS on every platform.
- `int plat_accept(int fd, struct sockaddr *addr, socklen_t *len);` — The accepted socket is also not inheritable. -1 with errno set.
- `void plat_socket_set_listen_reuse(int fd);` — For a listening socket: rebind right after a restart (SO_REUSEADDR) on POSIX. On Windows SO_REUSEADDR would let another process steal the port, so it sets SO_EXCLUSIVEADDRUSE instead.
- `ssize_t plat_send(int fd, const void *buf, size_t len);` — send/recv never raise SIGPIPE. -1 with errno set (EAGAIN when it would block).
- `ssize_t plat_send2(int fd, const void *a, size_t a_len, const void *b, size_t b_len);` — Sends two buffers in one call (sendmsg / WSASend), for a wrapped ring.
- `PlatPollFd plat_pollfd(int fd, short events);` — poll() / WSAPoll(). Entries made with plat_pollfd(-1, ...) are ignored.
- `bool plat_pollfd_is(const PlatPollFd *entry, int fd);` — Whether a poll entry watches `fd` (the handle types differ on Windows).
- `int plat_pollfd_fd(const PlatPollFd *entry);` — The entry's socket as a plain `int`, so the `poll()` backend never touches a Windows `SOCKET`.
- `ErrCode plat_wake_open(int *out_read_fd, int *out_write_fd);` — The two ends of a self-wake channel for a poll() loop: a non-blocking pipe on POSIX, a connected loopback TCP pair on Windows (WSAPoll only polls sockets). Close both with plat_wake_close().
- `void plat_wake_signal(int write_fd);` — Never blocks; a full channel already means "wake".

## `plat_paths.c`
- `static bool plat_app_is_valid(const char *app) {` — A relative app name made of plain components: no "..", no "." and no separators at either end, so it can never climb out of the base.
- `static bool plat_pick_base(PlatOs os, PlatDirKind kind, const PlatEnv *env, const char **base...` — Picks the base directory and the suffix appended to it.
- `base_len--;` — "/home/me/" and "/home/me" give the same answer.
- `size_t first = 1;` — A UNC path (\\server\share\..., e.g. a redirected %APPDATA%) starts creating after the share: "\\server" is not a directory.
- `continue;` — "C:\" is a drive root, not a directory to create.
- `bool is_dir = plat_mkdir_private(path) == 0 || plat_path_exists(path);` — EEXIST is fine.

## `plat_paths.h`
- **File overview:** Per-user application directories (Part 17).
- `#include <stddef.h>` — data macOS ~/Library/Application Support/<app>/ Linux $XDG_DATA_HOME/<app>/ (default ~/.local/share/<app>/) Windows %APPDATA%\<app>\ (backslash separators) config macOS ~/Library/Application Support/<app>/ Linux $XDG_CONFIG_HOME/<app>/ (default ~/.config/<app>/) Windows %APPDATA%\<app>\ (backslash separators)
- `#include <stddef.h>` — These match SDL_GetPrefPath's layout, so data from earlier releases is found where it was. The resolver is pure (environment passed in) so the rules are tested for every OS on any OS.
- `typedef struct {` — The variables the rules read. NULL or "" means unset.
- `const char *home;` — HOME (POSIX)
- `const char *xdg_data_home;` — XDG_DATA_HOME (Linux)
- `const char *xdg_config_home;` — XDG_CONFIG_HOME (Linux)
- `const char *appdata;` — APPDATA (Windows, roaming profile)
- `ErrCode plat_resolve_dir(PlatOs os, PlatDirKind kind, const PlatEnv *env, const char *app, ch...` — Writes the directory, ending with the OS's separator. `app` is a relative name such as "clack/clack" ('/' becomes '\' on Windows) and must not contain "..", a drive or a leading separator. ERR_NOT_FOUND when the variables the OS needs are missing or not absolute (XDG paths that are relative are ignored, as the XDG spec requires).
- `ErrCode plat_user_dir(PlatDirKind kind, const char *app, char *out, size_t cap);` — plat_resolve_dir for this process, then creates the directory (and its parents); the last component is made owner-only (0700) on POSIX.
- `ErrCode plat_make_dirs(const char *path);` — mkdir -p for an absolute path ending with a separator. Directories it creates are 0700; existing ones keep their permissions.

## `plat_poller.h`
- **File overview:** Server Part 6: one readiness API with a backend picked at build time by CMake (`CLACK_POLLER_BACKENDS`: kqueue on macOS/BSD, epoll on Linux, poll elsewhere, including Windows via WSAPoll). There is no vtable: exactly one `plat_poller_<backend>.c` is linked into `clack_platform`, the same way the `crypto/keychain_*.c` backends work. Each backend also builds its own `test_poller_<backend>` from the same conformance test.
- `#define PLAT_POLLER_IN 0x1u` — Interest is level-triggered on every backend: a readable fd keeps reporting until it is drained, which is what the hub loop already expects from poll().
- `#define PLAT_POLLER_MAX_FD (1 << 20)` — Registries are indexed by fd. The cap bounds that table (16 MiB worst case at 16 bytes an entry) whatever fd number the kernel hands out.
- `ErrCode plat_poller_modify(PlatPoller *poller, int fd, uint32_t events);` — Contract: after modify, the kernel interest is exactly `events`, even if the fd was closed and its number reused since it was added (epoll falls back from MOD to ADD on ENOENT, kqueue re-applies EV_ADD/EV_DELETE for both filters). The pollset relies on this to handle fd reuse.
- `ErrCode plat_poller_remove(PlatPoller *poller, int fd);` — The user-space registry is the source of truth. Kernel errors on delete (the fd is already closed, so it already left the epoll/kqueue set) are ignored.
- `ErrCode plat_poller_wait(...)` — EINTR returns ERR_OK with zero events, so a signal just ends the iteration early. kqueue reports read and write as separate filters, so one fd can appear twice in one wait. Callers OR the flags together.

## `plat_poller_table.c`
- **File overview:** fd-indexed registry shared by all backends: `{is_registered, events, slot}` per fd, grown by doubling up to PLAT_POLLER_MAX_FD. `capacity` caps how many fds may be registered (ERR_LIMIT_REACHED), not the fd numbers themselves. `slot` is only used by the poll backend (its index into the dense pollfd array).

## `plat_poller_kqueue.c`
- `static bool kq_change(int kq, int fd, int16_t filter, uint16_t flags) {` — One kevent() call per change, not a batched changelist: with a batch, one failing change (ENOENT deleting a filter that was never added) would hide whether the others applied.
- `static uint32_t kq_events_of(const struct kevent *ev) {` — EV_EOF maps to HUP, plus ERR when fflags carries a socket error. The hub reads on HUP, so it sees the close through link_read just as it did with poll(). With no filter registered (events == 0, only while an auth job is on the worker) kqueue reports nothing, not even hangup. That is fine: the worker result arrives through the wake fd and the next iteration registers IN again.

## `plat_poller_epoll.c`
- `static ErrCode ep_ctl(int ep, int op, int fd, uint32_t events) {` — Exactly one fallback attempt: ADD→MOD on EEXIST, MOD→ADD on ENOENT (a closed fd leaves the epoll set on its own, so a reused number is "missing" in the kernel while still registered in our table). epoll always reports EPOLLERR/EPOLLHUP, even with an empty interest mask.

## `plat_poller_poll.c`
- **File overview:** Portable fallback over plat_poll (poll / WSAPoll). Dense pollfd array with swap-remove; the table records each fd's slot. Still O(n) per wait, but n only counts registered fds and the interface is the same as the O(ready) backends.

## `plat_pollset.h`
- **File overview:** Adapter that lets a caller keep rebuilding a poll()-style `PlatPollFd` array every iteration (as hub_iterate does) while using the O(ready) backend underneath. Each call diffs the array against what is registered: unseen fds are added, fds missing from this call are removed, and kernel calls happen only for changes. The user-space walk over the array is still O(n), but those are cheap memory reads; the syscalls are O(changes) and the wait is O(ready).
- `#define PLAT_POLLSET_KEY_REFRESH 0u` — Keys identify what owns an fd. Same fd and same key means the same object, so no syscall is made when the interest is unchanged. A different key means the fd was closed and its number reused, so the interest is re-applied with modify. Key 0 re-applies every call, which is safe for short lists whose owners do not carry a stable id (admin and fed dial sockets).
- `ErrCode plat_pollset_poll(...)` — A negative fd is skipped and gets revents 0, as with poll(). The same fd twice in one call is ERR_INVALID_ARG. An fd that cannot be registered gets POLLNVAL and the wait does not block, so the caller handles it right away, as it would with poll(). Only POLLIN/POLLOUT the caller asked for are reported; ERR and HUP are always reported.

## `plat_proc.c`
- `char *const *args = (char *const *)argv;` — posix_spawnp's argv is `char *const[]` for historical reasons; it never writes through it.
- `return ERR_UNAVAILABLE;` — Helper not installed.
- `child->pid = 0;` — Exited, or already reaped elsewhere.
- `static const char *const EXTRA_DIRS[] = {` — Apps started from Finder or a desktop launcher do not get the shell's PATH, so Homebrew programs would be missed.
- `static bool proc_open_channel(int fds[2]) {` — One socket pair serves as the child's stdin and stdout. Unlike a pipe, a socket can refuse SIGPIPE, which would kill the app if the child exits early.
- `POSIX_SPAWN_CLOEXEC_DEFAULT` — macOS: the child gets only the three standard descriptors, never the app's sockets or database.
- `sent = input.len;` — In `proc_send_input`: the child stopped reading. Its exit code decides whether that was a failure.
- `signal(SIGPIPE, SIG_IGN);` — A client vanishing mid-write must not kill the server.

## `plat_proc.h`
- **File overview:** Helper processes and process-wide server setup (Part 17).
- `typedef struct {` — A child started by plat_spawn. Zero-initialised means "none".
- `int64_t pid;` — POSIX pid; 0 = no child.
- `ErrCode plat_spawn(const char *const argv[], PlatChild *out_child);` — Starts argv[0] (looked up in PATH) with exactly these arguments: no shell ever sees them, so text inside an argument can never become a command. argv must end with NULL. POSIX only (posix_spawnp); ERR_UNAVAILABLE on Windows, whose integrations use Win32 APIs directly instead of helpers.
- `bool plat_child_reap(PlatChild *child);` — Non-blocking reap: true once the child has exited (and clears it).
- `int plat_child_wait(PlatChild *child);` — Blocking wait (tests). The exit status, or -1 if it did not exit normally.
- `bool plat_find_program(const char *name, char *out, size_t cap);` — Absolute path of an executable from PATH (absolute entries only) or the Homebrew folders. Always false on Windows.
- `ErrCode plat_run_filter(const char *const argv[], const PlatFilterRun *run, size_t *out_len);` — Runs argv with `input` on stdin and collects stdout, NUL-terminated and cut at `out_cap`; stderr is discarded. Blocking: worker threads only. ERR_IO for a non-zero exit, ERR_TIMEOUT after `timeout_ms`, ERR_UNAVAILABLE if it cannot start or `should_cancel` turns true. The child has always exited or been killed when this returns.
- `void plat_server_process_setup(void);` — Process-wide setup for a long-running server: ignore SIGPIPE and raise the open-file limit to 4096 where the OS has such limits (POSIX); starts Winsock on Windows. Safe to call more than once.

## `plat_reload_win.c`
- `ErrCode plat_reload_identity(` — One spelling per file: absolute and lowercase, as Windows ignores case. Symbolic links and mapped drives are not resolved.
- `"Global\\ClackServerReload-%s"` — Global, because a service and its operator are in different sessions. Creating a global event needs no privilege.
- `static HANDLE reload_create_event(` — By default an event made by a service is closed to other administrators, so access is given explicitly.
- `return (GetLastError() == ERROR_ACCESS_DENIED) ? ERR_FORBIDDEN : ERR_NOT_FOUND;` — An elevated hub also refuses a non-elevated prompt of the same user.

## `plat_time.c`
- `int32_t days = 0;` — Both describe one instant, so they are at most one calendar day apart: a year change means the day of year wrapped around.

## `plat_time.h`
- **File overview:** Calendar time helpers (Part 17). struct tm's tm_gmtoff is a BSD/glibc extension (hidden by strict POSIX builds on Linux, absent on Windows), so the UTC offset is computed from localtime and gmtime instead.
- `bool plat_localtime(time_t t, struct tm *out);` — Thread-safe localtime_r / gmtime_r (localtime_s / gmtime_s on Windows).
- `bool plat_tm_to_utc_seconds(const struct tm *utc, int64_t *out_seconds);` — Pure Gregorian calendar-to-epoch conversion for UTC struct tm (no timezone state, portable across POSIX and Windows); used for X.509 certificate expiry timestamps.
- `int32_t plat_tm_offset_seconds(const struct tm *local, const struct tm *utc);` — Difference between two broken-down times of the same instant, in seconds (local - utc). Pure; exposed for tests.
- `int32_t plat_utc_offset_seconds(time_t t);` — This computer's offset from UTC at time t (e.g. -10800 for UTC-3).

## `plat_toast.h`
- **File overview:** Native Windows notifications. Only `plat_toast_xml` exists on other systems, so its tests run everywhere.
- `typedef void (*PlatToastClickFn)(void *userdata, PlatToastTarget target);` — Called on the thread that created the toasts, while it dispatches window messages.
- `ErrCode plat_toast_create(` — Call after SDL has opened its window: both want this thread to be a COM single-threaded apartment.

## `plat_toast_xml.c`
- `static bool toast_xml_is_noncharacter(` — U+FFFE and U+FFFF are valid UTF-8 but not allowed in XML: one in a message would make Windows reject the whole toast. Control characters are skipped for the same reason.
- `static void toast_xml_append_text(` — Message text is hostile. Escaping keeps it from adding elements, such as an image fetched from a remote server.
- `<audio silent="true"/>` — Clack plays its own chime.

## `plat_toast_win.c`
- `#define INITGUID` — Emits the WinRT interface ids here; no import library has them.
- `#define TOAST_APP_ID` — The installers delete this registry key by name (`tools/package/clack.iss`, `clack.wxs`): change them together. The process does not take this id for itself (`SetCurrentProcessExplicitAppUserModelID`), because taskbar pins made from shortcuts without the id would stop grouping with the window.
- `#define TOAST_MAX_LIVE     20u` — The notification center keeps at most 20 toasts per app. Holding a reference to each keeps its click handler connected.
- `static HRESULT STDMETHODCALLTYPE toast_handler_query(` — `IAgileObject` lets Windows call the handler on its own thread instead of marshalling it to ours.
- `static HRESULT STDMETHODCALLTYPE toast_handler_invoke(` — Runs on a Windows thread and may outlive `PlatToast`, so it touches only its own fields. Posting to a window that is gone fails harmlessly.
- `static ErrCode toast_create_window(` — A message-only window: SDL's event loop dispatches messages for every window of the thread, and a posted message also wakes it.
- `static ErrCode toast_register_app(void) {` — Rewritten at each start, because a portable copy may have moved.
- `toast->is_ro_initialized` — SDL has usually initialized COM already. A different apartment type is an error here but does not stop the calls from working; only a successful call is undone.
- `static void toast_clear_history(` — A toast left behind after quitting could not open anything.

## `plat_udp.c`
- **File overview:** Dual-stack UDP for call media: one socket and one address type for IPv4 and IPv6, used by the hub's relay and the client's call engine.
- `bool plat_udp_addr_for_socket(const PlatUdpAddr *addr, const PlatUdpSocket *socket, PlatUdpA...` — A dual-stack socket reaches IPv4 peers only through IPv4-mapped IPv6 addresses.
- `if (port != 0) {` — An OS-chosen port must not be shared with another socket.
- `is_ready = plat_setsockopt_int(fd, IPPROTO_IPV6, IPV6_V6ONLY, is_loopback ? 1 : 0);` — Set both ways: the system default differs (Windows and some Linux setups).
- `bool plat_udp_has_route(const PlatUdpAddr *addr) {` — connect() on a UDP socket sends nothing; it only fails when there is no route.
- `bool is_found = udp_pick_family(list, AF_INET, out_addr) || udp_pick_family(list, AF_INET6, o...` — IPv4 first: a host with an AAAA record but a broken IPv6 path must keep working. IPv6 is used when there is no A record or no IPv4 route.

## `plat_udp.h`
- `bool plat_udp_addr_from_ip(const uint8_t ip[PLAT_UDP_IP_BYTES], uint16_t port, PlatUdpAddr *out_addr);` — A 16-byte address holds IPv6, or IPv4 as ::ffff:a.b.c.d, which comes out as plain IPv4. False for all zeros or port 0.
- `bool plat_udp_peer_ip(int connected_fd, uint8_t out_ip[PLAT_UDP_IP_BYTES]);` — The other end of a connected socket. Reads into `sockaddr_storage`: on a dual-stack listener even IPv4 clients have an AF_INET6 address. False, with all zeros, for link-local addresses, which mean nothing on another machine.
- `PLAT_UDP_ANY,` — Every interface, IPv4 and IPv6; IPv4 only when the system has no IPv6.
- `uint16_t port;` — The bound port, also when 0 was asked for.
- `bool plat_udp_addr_get_ipv4(const PlatUdpAddr *addr, uint32_t *out_ip_host_order);` — Also unwraps IPv4-mapped addresses. False for real IPv6.

## `plat_url_scheme.c`
- `static bool url_append(char *out, size_t cap, size_t *n, const char *text) {` — Pure helpers
- `static const char *url_desktop_escape(char c) {` — The desktop-entry spec applies two layers: the quoting rule (a backslash before each of: double quote, backtick, dollar, backslash, inside double quotes), then the string escape that doubles every backslash. '%' introduces field codes, so a literal one is "%%".
- `return ERR_INVALID_ARG;` — A newline would start a new key.
- `#if defined(_WIN32)` — Windows: HKCU\Software\Classes\clack
- `#elif defined(__APPLE__)` — macOS: the bundle declares the scheme
- `#else` — Linux and other freedesktop systems
- `static bool url_exe_path(char *out, size_t cap) {` — The program to register: the AppImage file when running from one (its mount point changes every launch), else this executable.
- `static int url_run(const char *const argv[]) {` — Runs a helper to completion; a missing helper is not an error.
- `(void)url_run(update_argv);` — Optional: refreshes the MIME cache sooner.

## `plat_url_scheme.h`
- **File overview:** Registers this executable as the current user's handler for clack:// links (Part 17). No administrator rights are needed.
- `#include <stddef.h>` — Windows HKCU\Software\Classes\clack, command: "<exe>" --url-handler "%1" Linux $XDG_DATA_HOME/applications/clack.desktop, Exec: "<exe>" --url-handler %u then `xdg-mime default clack.desktop x-scheme-handler/clack`. macOS the app bundle's Info.plist declares the scheme (deploy/url-scheme/Info.plist.snippet): ERR_UNAVAILABLE here.
- `#include <stddef.h>` — --url-handler makes the client accept exactly one argument, the link, and nothing else: a link crafted to break out of the quotes cannot smuggle in options such as --data-dir or --font (see cli.c).
- `ErrCode plat_desktop_exec_line(const char *exe, char *out, size_t cap);` — Pure helpers, exposed for tests. The .desktop Exec= value for `exe`: the path double-quoted with the desktop-entry escapes (\\", \\`, \\$, \\\\, %%), then the flag and %u. ERR_INVALID_ARG for control characters or a relative path.
- `ErrCode plat_windows_url_command(const char *exe, char *out, size_t cap);` — The Windows registry command for `exe` (UTF-8). ERR_INVALID_ARG when the path contains a double quote (impossible in a real Windows path).


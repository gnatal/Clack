# `tests/` Notes

Extracted code comments for `tests/`, anchored by file and nearby symbol.

## `test_util.h`
- **File overview:** Minimal dependency-free test harness: CHECK records a failure and keeps going so one run reports every broken expectation.
- `static inline void test_sleep_us(long usec) {` — usleep() is not in POSIX.1-2008 (glibc hides it under _POSIX_C_SOURCE), so tests sleep through this instead.
- `}` — Interrupted by a signal: sleep for the remainder.


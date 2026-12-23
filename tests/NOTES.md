# `tests/` Notes

Extracted code comments for `tests/`, anchored by file and nearby symbol.

## `test_util.h`
- **File overview:** Minimal dependency-free test harness: CHECK records a failure and keeps going so one run reports every broken expectation.
- `static inline void test_sleep_us(long usec) {` — usleep() is not in POSIX.1-2008 (glibc hides it under _POSIX_C_SOURCE), so tests sleep through this instead.
- `}` — Interrupted by a signal: sleep for the remainder.

## `test_tmpdir.h`
- **File overview:** Private temp directories for tests and fuzz targets (`$TMPDIR`, else `%TEMP%`, else `/tmp`; `clack-test-tmp-<tag>-<16 random hex>`, mode 0700) and their removal through `platform/plat_fs.h`, without shelling out to `rm -rf`.
- `static inline void test_tmp_clear_dir(const char *dir, uint32_t depth) {` — Removes every entry and recurses at most `TEST_TMP_MAX_DEPTH` levels (the hub's blob dir holds `segments/`). `plat_unlink` fails on a directory, which is how a subdirectory is told apart without a separate stat.
- `static inline void test_tmp_remove_dir(const char *dir) {` — Refuses any path without the `clack-test-tmp-` prefix, so a bad argument cannot delete anything else.

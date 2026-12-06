#ifndef CLACK_CORE_BIGBUF_H
#define CLACK_CORE_BIGBUF_H

#include <stddef.h>

// Large, short-lived byte buffers: attachment files, downloads, decoded
// pictures.
//
// Why not malloc: macOS's allocator keeps freed large blocks resident for
// reuse (measured: a freed 30 MB block still counted in the footprint), so
// every video played or picture decoded would leave its size behind. Big
// buffers are mapped directly and their pages go back to the OS on free.
//
// Ownership: memory from bigbuf_alloc must be released with bigbuf_free,
// never free(). A size header plus a magic number turns a mismatched free
// into an immediate abort instead of heap corruption.

// Zero-initialised, 16-byte aligned like malloc. NULL when size is 0 or on failure.
void *bigbuf_alloc(size_t size);
// NULL-safe.
void bigbuf_free(void *ptr);

#endif

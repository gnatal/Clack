#ifndef CLACK_CORE_ERR_H
#define CLACK_CORE_ERR_H

// Shared error codes. Every fallible function returns one of these and writes
// its results through out-pointers. ERR_OK is always zero.
typedef enum {
    ERR_OK = 0,
    ERR_INVALID_ARG,
    ERR_OUT_OF_MEMORY,
    ERR_BUFFER_TOO_SMALL,
    ERR_FRAME_TOO_LARGE,
    ERR_FRAME_EMPTY,
    ERR_MALFORMED_PACKET,
    ERR_UNSUPPORTED_VERSION,
    ERR_INVALID_UTF8,
    ERR_QUEUE_FULL,
    ERR_QUEUE_EMPTY,
    ERR_TIMEOUT,
    ERR_THREAD,
    ERR_IO,
    ERR_NET,
    ERR_ADDRESS_IN_USE,
    ERR_PEER_CLOSED,
    ERR_NOT_CONNECTED,
    ERR_CRYPTO,
    ERR_DB,
} ErrCode;

// Human-readable name for logs and UI notices. Never returns NULL.
const char *err_str(ErrCode code);

#endif

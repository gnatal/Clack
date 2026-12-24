#include "core/err.h"

const char *err_str(ErrCode code) {
    switch (code) {
    case ERR_OK:                  return "ok";
    case ERR_INVALID_ARG:         return "invalid argument";
    case ERR_OUT_OF_MEMORY:       return "out of memory";
    case ERR_BUFFER_TOO_SMALL:    return "buffer too small";
    case ERR_FRAME_TOO_LARGE:     return "frame too large";
    case ERR_FRAME_EMPTY:         return "empty frame";
    case ERR_MALFORMED_PACKET:    return "malformed packet";
    case ERR_UNSUPPORTED_VERSION: return "unsupported protocol version";
    case ERR_INVALID_UTF8:        return "invalid UTF-8";
    case ERR_QUEUE_FULL:          return "queue full";
    case ERR_QUEUE_EMPTY:         return "queue empty";
    case ERR_TIMEOUT:             return "timed out";
    case ERR_THREAD:              return "thread error";
    case ERR_IO:                  return "I/O error";
    case ERR_NET:                 return "network error";
    case ERR_ADDRESS_IN_USE:      return "port already in use by another program";
    case ERR_PEER_CLOSED:         return "peer closed the connection";
    case ERR_NOT_CONNECTED:       return "not connected";
    case ERR_CRYPTO:              return "cryptographic failure";
    case ERR_DB:                  return "database error";
    case ERR_NAME_TAKEN:          return "that name is already taken";
    case ERR_AUTH_FAILED:         return "authentication failed";
    case ERR_FORBIDDEN:           return "not allowed";
    case ERR_NOT_FOUND:           return "not found";
    case ERR_ALREADY_EXISTS:      return "already exists";
    case ERR_RATE_LIMITED:        return "rate limited: slow down";
    case ERR_LIMIT_REACHED:       return "server limit reached";
    case ERR_SLOW_CONSUMER:       return "connection too slow to keep up";
    case ERR_INTEGRITY:           return "file is corrupted (digest mismatch)";
    case ERR_TOO_LARGE:           return "file too large";
    case ERR_BUSY:                return "another transfer is in progress";
    case ERR_NO_SUCH_BLOB:        return "file not available";
    case ERR_UNSUPPORTED_FORMAT:  return "unsupported file format";
    case ERR_UNKNOWN_EMOJI:       return "unknown emoji";
    case ERR_EMOTE_EXISTS:        return "emote name taken";
    case ERR_SESSION_EXPIRED:     return "session expired";
    case ERR_IDENTITY_CHANGED:    return "the server's identity key changed";
    case ERR_UNAVAILABLE:         return "not available on this system";
    case ERR_CALL_BUSY:           return "user is already on a call";
    case ERR_NO_SUCH_CALL:        return "that call has already ended";
    case ERR_PEER_OFFLINE:        return "user is offline";
    case ERR_INVALID_INVITE:      return "invalid, expired or used-up invite code";
    case ERR_REGISTRATION_CLOSED: return "this workspace is not accepting new accounts";
    case ERR_CONFIG:              return "invalid configuration";
    case ERR_ARCHIVED:            return "this channel is archived";
    case ERR_ACCOUNT_DISABLED:    return "this account was deactivated by an admin";
    case ERR_POSTING_RESTRICTED:  return "only channel managers can post here";
    case ERR_INFO_BARRIER:        return "an information barrier prevents this";
    case ERR_APP_OFFLINE:         return "that app is not running right now";
    case ERR_NO_SUCH_COMMAND:     return "no app in this channel has that command";
    }
    return "unknown error";
}

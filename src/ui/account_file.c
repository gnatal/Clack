#include "ui/account_file.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static bool account_is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// An IPv6 literal (without brackets): hex digits, ':' and at most one "::"
// shape is left to getaddrinfo; we only bound the alphabet and length. An
// embedded IPv4 tail ("::ffff:1.2.3.4") is allowed. No zone ids ('%').
static bool account_ipv6_is_valid(StrSlice host) {
    if (host.len < 2 || host.len > 45) {
        return false;
    }
    size_t colons = 0;
    for (size_t i = 0; i < host.len; i++) {
        char c = host.ptr[i];
        if (c == ':') {
            colons++;
        } else if (!account_is_hex_digit(c) && c != '.') {
            return false;
        }
    }
    return colons >= 2 && colons <= 7;
}

// Hostnames and IPv4 literals (letters, digits, '.' and '-'), or an IPv6
// literal. Neither can contain '/' or form a path.
static bool account_host_is_valid(StrSlice host) {
    if (host.len == 0 || host.len > NET_MAX_HOST_BYTES) {
        return false;
    }
    if (memchr(host.ptr, ':', host.len) != NULL) {
        return account_ipv6_is_valid(host);
    }
    for (size_t i = 0; i < host.len; i++) {
        char c = host.ptr[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                     c == '-';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

// 1-65535, digits only (no sign, no spaces, at most 5 digits).
static bool account_port_parse(StrSlice text, uint16_t *out_port) {
    if (text.len == 0 || text.len > 5) {
        return false;
    }
    uint32_t value = 0;
    for (size_t i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10u + (uint32_t)(c - '0');
    }
    if (value < 1u || value > 65535u) {
        return false;
    }
    *out_port = (uint16_t)value;
    return true;
}

static StrSlice account_trim(StrSlice text) {
    while (text.len > 0 && (text.ptr[0] == ' ' || text.ptr[0] == '\t')) {
        text.ptr++;
        text.len--;
    }
    while (text.len > 0 && (text.ptr[text.len - 1] == ' ' || text.ptr[text.len - 1] == '\t')) {
        text.len--;
    }
    return text;
}

bool account_endpoint_parse(StrSlice text, char host[NET_MAX_HOST_BYTES + 1], uint16_t *out_port) {
    if (text.ptr == NULL || host == NULL || out_port == NULL) {
        return false;
    }
    text = account_trim(text);
    StrSlice host_part = {0};
    StrSlice port_part = {0};
    if (text.len > 0 && text.ptr[0] == '[') {
        // "[v6]:port": the brackets are mandatory around an IPv6 literal.
        const char *close = memchr(text.ptr, ']', text.len);
        size_t end = (close != NULL) ? (size_t)(close - text.ptr) : text.len;
        if (end + 1 >= text.len || text.ptr[end + 1] != ':') {
            return false;
        }
        host_part = str_make(text.ptr + 1, end - 1);
        port_part = str_make(text.ptr + end + 2, text.len - end - 2);
        if (memchr(host_part.ptr, ':', host_part.len) == NULL) {
            return false;  // "[name]:port" is not an IPv6 literal.
        }
    } else {
        const char *colon = memchr(text.ptr, ':', text.len);
        if (colon == NULL) {
            return false;
        }
        size_t at = (size_t)(colon - text.ptr);
        host_part = str_make(text.ptr, at);
        port_part = str_make(text.ptr + at + 1, text.len - at - 1);
        if (memchr(port_part.ptr, ':', port_part.len) != NULL) {
            return false;  // A bare IPv6 literal is ambiguous: use brackets.
        }
    }
    uint16_t port = 0;
    if (!account_host_is_valid(host_part) || !account_port_parse(port_part, &port)) {
        return false;
    }
    memcpy(host, host_part.ptr, host_part.len);
    host[host_part.len] = '\0';
    *out_port = port;
    return true;
}

// The next line of `*rest` (without its '\n'), advancing past it.
static StrSlice account_next_line(StrSlice *rest) {
    size_t i = 0;
    while (i < rest->len && rest->ptr[i] != '\n') {
        i++;
    }
    StrSlice line = str_make(rest->ptr, i);
    size_t skip = (i < rest->len) ? i + 1 : i;
    rest->ptr += skip;
    rest->len -= skip;
    if (line.len > 0 && line.ptr[line.len - 1] == '\r') {
        line.len--;
    }
    return line;
}

bool account_file_parse(StrSlice contents, AccountRef *out_ref) {
    if (contents.ptr == NULL || out_ref == NULL || contents.len > ACCOUNT_FILE_MAX_BYTES) {
        return false;
    }
    StrSlice rest = contents;
    StrSlice name = account_trim(account_next_line(&rest));
    StrSlice endpoint = account_next_line(&rest);
    if (rest.len != 0 || !proto_user_name_is_valid(name)) {
        return false;  // Anything after the second line: not our file.
    }
    AccountRef ref = {0};
    if (!account_endpoint_parse(endpoint, ref.host, &ref.port)) {
        return false;
    }
    memcpy(ref.user_name, name.ptr, name.len);  // proto_user_name_is_valid bounds it.
    ref.user_name[name.len] = '\0';
    *out_ref = ref;
    return true;
}

ErrCode account_file_format(const AccountRef *ref, char *out, size_t cap, size_t *out_len) {
    if (ref == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t name_len = strnlen(ref->user_name, sizeof(ref->user_name));
    size_t host_len = strnlen(ref->host, sizeof(ref->host));
    if (!proto_user_name_is_valid(str_make(ref->user_name, name_len)) ||
        !account_host_is_valid(str_make(ref->host, host_len)) || ref->port == 0) {
        return ERR_INVALID_ARG;
    }
    char endpoint[ACCOUNT_ENDPOINT_MAX_BYTES];
    ErrCode err = account_endpoint_format(ref->host, ref->port, endpoint, sizeof(endpoint));
    int n = (err == ERR_OK) ? snprintf(out, cap, "%s\n%s\n", ref->user_name, endpoint) : 0;
    if (n <= 0 || (size_t)n >= cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = (size_t)n;
    return ERR_OK;
}

ErrCode account_file_load(const char *path, AccountRef *out_ref) {
    if (path == NULL || out_ref == NULL) {
        return ERR_INVALID_ARG;
    }
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info)) {
        return ERR_NOT_FOUND;
    }
    if (info.type != SDL_PATHTYPE_FILE || info.size > ACCOUNT_FILE_MAX_BYTES) {
        return ERR_INVALID_ARG;  // Checked before reading: never load a huge file.
    }
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (io == NULL) {
        return ERR_IO;
    }
    char buf[ACCOUNT_FILE_MAX_BYTES];
    size_t len = SDL_ReadIO(io, buf, sizeof(buf));
    SDL_CloseIO(io);
    return account_file_parse(str_make(buf, len), out_ref) ? ERR_OK : ERR_INVALID_ARG;
}

ErrCode account_file_save(const char *path, const AccountRef *ref) {
    if (path == NULL || ref == NULL) {
        return ERR_INVALID_ARG;
    }
    char contents[ACCOUNT_FILE_MAX_BYTES];
    size_t len = 0;
    ErrCode err = account_file_format(ref, contents, sizeof(contents), &len);
    char temp[1024];
    int n = snprintf(temp, sizeof(temp), "%s.tmp", path);
    if (err == ERR_OK && (n <= 0 || (size_t)n >= sizeof(temp))) {
        err = ERR_BUFFER_TOO_SMALL;
    }
    if (err != ERR_OK) {
        return err;
    }
    SDL_IOStream *io = SDL_IOFromFile(temp, "wb");
    if (io == NULL) {
        return ERR_IO;
    }
    bool is_written = SDL_WriteIO(io, contents, len) == len;
    bool is_closed = SDL_CloseIO(io);
    if (!is_written || !is_closed || !SDL_RenamePath(temp, path)) {
        SDL_RemovePath(temp);
        return ERR_IO;
    }
    return ERR_OK;
}

ErrCode account_db_path(const char *data_dir, const AccountRef *ref, char *out, size_t cap) {
    if (data_dir == NULL || ref == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t name_len = strnlen(ref->user_name, sizeof(ref->user_name));
    size_t host_len = strnlen(ref->host, sizeof(ref->host));
    if (!proto_user_name_is_valid(str_make(ref->user_name, name_len)) ||
        !account_host_is_valid(str_make(ref->host, host_len)) || ref->port == 0) {
        return ERR_INVALID_ARG;
    }
    // One cache per (account, server): ids from different hubs must never
    // mix. Behind the "clack-" prefix, the validated parts cannot form "..".
    // IPv6 colons become '_' (':' is not allowed in Windows file names).
    char host[NET_MAX_HOST_BYTES + 1];
    memcpy(host, ref->host, host_len);
    host[host_len] = '\0';
    for (size_t i = 0; i < host_len; i++) {
        if (host[i] == ':') {
            host[i] = '_';
        }
    }
    int n = snprintf(out, cap, "%sclack-%s@%s-%u.db", data_dir, ref->user_name, host, (unsigned)ref->port);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}

ErrCode account_endpoint_format(const char *host, uint16_t port, char *out, size_t cap) {
    if (host == NULL || out == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    size_t host_len = strnlen(host, NET_MAX_HOST_BYTES + 1u);
    if (!account_host_is_valid(str_make(host, host_len)) || port == 0) {
        return ERR_INVALID_ARG;
    }
    bool is_v6 = memchr(host, ':', host_len) != NULL;
    int n = is_v6 ? snprintf(out, cap, "[%s]:%u", host, (unsigned)port) : snprintf(out, cap, "%s:%u", host, (unsigned)port);
    return (n > 0 && (size_t)n < cap) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

bool account_host_text_is_valid(StrSlice host) {
    return account_host_is_valid(host);
}

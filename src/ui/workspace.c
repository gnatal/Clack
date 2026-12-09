#include "ui/workspace.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#define WORKSPACE_MAX_USER_ID_DIGITS 19u

// ===========================================================================
// Small parsers
// ===========================================================================

static StrSlice ws_next_line(StrSlice *rest) {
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

// The next space-separated token (exactly one space between tokens).
static StrSlice ws_next_token(StrSlice *rest) {
    size_t i = 0;
    while (i < rest->len && rest->ptr[i] != ' ') {
        i++;
    }
    StrSlice token = str_make(rest->ptr, i);
    size_t skip = (i < rest->len) ? i + 1 : i;
    rest->ptr += skip;
    rest->len -= skip;
    return token;
}

static bool ws_parse_u64(StrSlice text, uint64_t *out) {
    if (text.len == 0 || text.len > WORKSPACE_MAX_USER_ID_DIGITS) {
        return false;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < text.len; i++) {
        if (text.ptr[i] < '0' || text.ptr[i] > '9') {
            return false;
        }
        value = value * 10u + (uint64_t)(text.ptr[i] - '0');  // 19 digits cannot overflow.
    }
    *out = value;
    return true;
}

static bool ws_is_lower_hex(StrSlice text) {
    for (size_t i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool ws_copy(char *dst, size_t cap, StrSlice src) {
    if (src.len >= cap) {
        return false;
    }
    memcpy(dst, src.ptr, src.len);
    dst[src.len] = '\0';
    return true;
}

// ===========================================================================
// Entries
// ===========================================================================

bool workspace_entry_is_valid(const WorkspaceEntry *e) {
    size_t name_len = strnlen(e->user_name, sizeof(e->user_name));
    size_t ws_len = strnlen(e->name, sizeof(e->name));
    size_t id_len = strnlen(e->identity_hex, sizeof(e->identity_hex));
    char endpoint[ACCOUNT_ENDPOINT_MAX_BYTES];
    bool has_identity = id_len == WORKSPACE_IDENTITY_HEX && ws_is_lower_hex(str_make(e->identity_hex, id_len));
    return proto_user_name_is_valid(str_make(e->user_name, name_len)) &&
           account_endpoint_format(e->host, e->port, endpoint, sizeof(endpoint)) == ERR_OK &&
           (id_len == 0 || has_identity) && (ws_len == 0 || proto_workspace_name_is_valid(str_make(e->name, ws_len)));
}

static bool ws_parse_entry(StrSlice line, WorkspaceEntry *out) {
    WorkspaceEntry e = {0};
    StrSlice rest = line;
    StrSlice user = ws_next_token(&rest);
    StrSlice endpoint = ws_next_token(&rest);
    StrSlice tls = ws_next_token(&rest);
    StrSlice user_id = ws_next_token(&rest);
    StrSlice identity = ws_next_token(&rest);
    StrSlice name = rest;  // The remainder: workspace names may hold spaces.
    bool is_tls_ok = tls.len == 1 && (tls.ptr[0] == '0' || tls.ptr[0] == '1');
    bool has_identity = !(identity.len == 1 && identity.ptr[0] == '-');
    if (identity.len == 0 || (has_identity && identity.len != WORKSPACE_IDENTITY_HEX)) {
        return false;  // Every field is present: "-" or the full identity.
    }
    if (!ws_copy(e.user_name, sizeof(e.user_name), user) || !is_tls_ok || !ws_parse_u64(user_id, &e.user_id) ||
        !account_endpoint_parse(endpoint, e.host, &e.port) || !ws_copy(e.name, sizeof(e.name), name)) {
        return false;
    }
    if (has_identity && !ws_copy(e.identity_hex, sizeof(e.identity_hex), identity)) {
        return false;
    }
    e.use_tls = tls.ptr[0] == '1';
    if (!workspace_entry_is_valid(&e)) {
        return false;
    }
    *out = e;
    return true;
}

// ===========================================================================
// List
// ===========================================================================

int32_t workspace_list_find_endpoint(const WorkspaceList *list, const char *user_name, const char *host,
                                     uint16_t port) {
    for (uint32_t i = 0; i < list->count; i++) {
        const WorkspaceEntry *e = &list->entries[i];
        if (e->port == port && strcmp(e->user_name, user_name) == 0 && strcmp(e->host, host) == 0) {
            return (int32_t)i;
        }
    }
    return -1;
}

int32_t workspace_list_find_identity(const WorkspaceList *list, const char *identity_hex, uint64_t user_id) {
    if (identity_hex == NULL || identity_hex[0] == '\0' || user_id == 0) {
        return -1;  // Not known yet: nothing to compare.
    }
    for (uint32_t i = 0; i < list->count; i++) {
        const WorkspaceEntry *e = &list->entries[i];
        if (e->user_id == user_id && strcmp(e->identity_hex, identity_hex) == 0) {
            return (int32_t)i;
        }
    }
    return -1;
}

ErrCode workspace_list_upsert(WorkspaceList *list, const WorkspaceEntry *entry, uint32_t *out_index) {
    if (list == NULL || entry == NULL || !workspace_entry_is_valid(entry)) {
        return ERR_INVALID_ARG;
    }
    int32_t at = workspace_list_find_endpoint(list, entry->user_name, entry->host, entry->port);
    int32_t same = workspace_list_find_identity(list, entry->identity_hex, entry->user_id);
    if (same >= 0 && same != at) {
        return ERR_ALREADY_EXISTS;
    }
    if (at < 0) {
        if (list->count >= WORKSPACE_MAX) {
            return ERR_LIMIT_REACHED;
        }
        at = (int32_t)list->count;
        list->count++;
    }
    list->entries[at] = *entry;
    if (out_index != NULL) {
        *out_index = (uint32_t)at;
    }
    return ERR_OK;
}

void workspace_list_remove(WorkspaceList *list, uint32_t index) {
    if (list == NULL || index >= list->count) {
        return;
    }
    for (uint32_t i = index; i + 1 < list->count; i++) {
        list->entries[i] = list->entries[i + 1];
    }
    list->count--;
    memset(&list->entries[list->count], 0, sizeof(list->entries[0]));
}

bool workspace_list_parse(StrSlice contents, WorkspaceList *out_list) {
    if (contents.ptr == NULL || out_list == NULL || contents.len > WORKSPACE_FILE_MAX_BYTES ||
        !utf8_is_valid(contents.ptr, contents.len)) {
        return false;
    }
    StrSlice rest = contents;
    if (!str_equals(ws_next_line(&rest), str_from_cstr(WORKSPACE_FILE_MAGIC))) {
        return false;
    }
    WorkspaceList list = {0};
    while (rest.len > 0) {
        StrSlice line = ws_next_line(&rest);
        WorkspaceEntry e = {0};
        uint32_t index = 0;
        if (!ws_parse_entry(line, &e) ||
            workspace_list_find_endpoint(&list, e.user_name, e.host, e.port) >= 0 ||
            workspace_list_upsert(&list, &e, &index) != ERR_OK) {
            return false;  // Invalid, duplicate, or too many.
        }
    }
    *out_list = list;
    return true;
}

ErrCode workspace_list_format(const WorkspaceList *list, char *out, size_t cap, size_t *out_len) {
    if (list == NULL || out == NULL || out_len == NULL || list->count > WORKSPACE_MAX) {
        return ERR_INVALID_ARG;
    }
    int n = snprintf(out, cap, "%s\n", WORKSPACE_FILE_MAGIC);
    size_t used = (n > 0) ? (size_t)n : cap;
    for (uint32_t i = 0; i < list->count && used < cap; i++) {
        const WorkspaceEntry *e = &list->entries[i];
        char endpoint[ACCOUNT_ENDPOINT_MAX_BYTES];
        if (!workspace_entry_is_valid(e) ||
            account_endpoint_format(e->host, e->port, endpoint, sizeof(endpoint)) != ERR_OK) {
            return ERR_INVALID_ARG;
        }
        n = snprintf(out + used, cap - used, "%s %s %c %llu %s %s\n", e->user_name, endpoint,
                     e->use_tls ? '1' : '0', (unsigned long long)e->user_id,
                     (e->identity_hex[0] != '\0') ? e->identity_hex : "-", e->name);
        used = (n > 0) ? used + (size_t)n : cap;
    }
    if (used >= cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = used;
    return ERR_OK;
}

ErrCode workspace_list_load(const char *path, WorkspaceList *out_list) {
    if (path == NULL || out_list == NULL) {
        return ERR_INVALID_ARG;
    }
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info)) {
        return ERR_NOT_FOUND;
    }
    if (info.type != SDL_PATHTYPE_FILE || info.size > WORKSPACE_FILE_MAX_BYTES) {
        return ERR_INVALID_ARG;  // Checked before reading.
    }
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (io == NULL) {
        return ERR_IO;
    }
    static char buf[WORKSPACE_FILE_MAX_BYTES];  // UI thread only.
    size_t len = SDL_ReadIO(io, buf, sizeof(buf));
    SDL_CloseIO(io);
    return workspace_list_parse(str_make(buf, len), out_list) ? ERR_OK : ERR_INVALID_ARG;
}

ErrCode workspace_list_save(const char *path, const WorkspaceList *list) {
    if (path == NULL || list == NULL) {
        return ERR_INVALID_ARG;
    }
    static char contents[WORKSPACE_FILE_MAX_BYTES];  // UI thread only.
    size_t len = 0;
    ErrCode err = workspace_list_format(list, contents, sizeof(contents), &len);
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

// ===========================================================================
// Identity and tiles
// ===========================================================================

bool workspace_identity_from_fingerprint(const char *fingerprint, char out_hex[WORKSPACE_IDENTITY_HEX + 1]) {
    size_t n = 0;
    size_t len = strnlen(fingerprint, AUTH_FINGERPRINT_CHARS);
    for (size_t i = 0; i < len; i++) {
        char c = fingerprint[i];
        if (c == ' ') {
            continue;
        }
        if (c >= 'A' && c <= 'F') {
            c = (char)(c - 'A' + 'a');
        }
        if (n >= WORKSPACE_IDENTITY_HEX || !ws_is_lower_hex(str_make(&c, 1))) {
            return false;
        }
        out_hex[n] = c;
        n++;
    }
    out_hex[n] = '\0';
    return n == WORKSPACE_IDENTITY_HEX;
}

static bool ws_is_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static char ws_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

// Up to two initials: the first alphanumeric of each of the first two words.
static size_t ws_take_initials(const char *text, char out[8]) {
    size_t n = 0;
    bool at_word_start = true;
    for (size_t i = 0; text != NULL && text[i] != '\0' && n < 2; i++) {
        char c = text[i];
        if (!ws_is_alnum(c)) {
            at_word_start = true;  // Any separator (or a non-ASCII letter) starts a word.
            continue;
        }
        if (at_word_start) {
            out[n] = ws_upper(c);
            n++;
        }
        at_word_start = false;
    }
    out[n] = '\0';
    return n;
}

void workspace_initials(const char *name, const char *fallback, char out[8]) {
    if (ws_take_initials(name, out) > 0 || ws_take_initials(fallback, out) > 0) {
        return;
    }
    out[0] = '?';
    out[1] = '\0';
}

// ===========================================================================
// Invite links
// ===========================================================================

bool workspace_invite_link_parse(StrSlice text, WorkspaceInvite *out_invite) {
    if (text.ptr == NULL || out_invite == NULL || text.len > WORKSPACE_INVITE_LINK_MAX_BYTES) {
        return false;
    }
    StrSlice prefix = str_from_cstr(WORKSPACE_INVITE_PREFIX);
    if (text.len <= prefix.len || memcmp(text.ptr, prefix.ptr, prefix.len) != 0) {
        return false;
    }
    StrSlice rest = str_make(text.ptr + prefix.len, text.len - prefix.len);
    const char *slash = memchr(rest.ptr, '/', rest.len);
    if (slash == NULL) {
        return false;
    }
    size_t endpoint_len = (size_t)(slash - rest.ptr);
    StrSlice code = str_make(slash + 1, rest.len - endpoint_len - 1);
    StrSlice query = {0};
    const char *mark = memchr(code.ptr, '?', code.len);
    if (mark != NULL) {
        size_t code_len = (size_t)(mark - code.ptr);
        query = str_make(mark + 1, code.len - code_len - 1);
        code.len = code_len;
    }
    WorkspaceInvite inv = {0};
    bool is_ok = account_endpoint_parse(str_make(rest.ptr, endpoint_len), inv.host, &inv.port) &&
                 reset_code_normalize(code, inv.code);
    if (is_ok && mark != NULL) {
        // The only option: tls=1 (or tls=0). Anything else is not our link.
        is_ok = str_equals(query, str_from_cstr("tls=1")) || str_equals(query, str_from_cstr("tls=0"));
        inv.use_tls = str_equals(query, str_from_cstr("tls=1"));
    }
    if (is_ok) {
        *out_invite = inv;
    }
    memset(&inv, 0, sizeof(inv));
    return is_ok;
}

ErrCode workspace_invite_link_format(const WorkspaceInvite *invite, char *out, size_t cap) {
    if (invite == NULL || out == NULL || !reset_code_is_valid(str_make(invite->code, RESET_CODE_CHARS))) {
        return ERR_INVALID_ARG;
    }
    char endpoint[ACCOUNT_ENDPOINT_MAX_BYTES];
    ErrCode err = account_endpoint_format(invite->host, invite->port, endpoint, sizeof(endpoint));
    if (err != ERR_OK) {
        return err;
    }
    const char *c = invite->code;
    int n = snprintf(out, cap, "%s%s/%.5s-%.5s-%.5s-%.5s%s", WORKSPACE_INVITE_PREFIX, endpoint, c, c + 5, c + 10,
                     c + 15, invite->use_tls ? "?tls=1" : "");
    return (n > 0 && (size_t)n < cap) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

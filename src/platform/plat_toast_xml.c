#include "platform/plat_toast.h"

#include <stdbool.h>
#include <string.h>

#include "core/str.h"

typedef struct {
    char *out;
    size_t cap;
    size_t len;
    bool is_full;
} ToastXml;

static void toast_xml_append(ToastXml *xml, const char *text, size_t len) {
    if (xml->is_full || len >= xml->cap - xml->len) {
        xml->is_full = true;
        return;
    }
    memcpy(&xml->out[xml->len], text, len);
    xml->len += len;
    xml->out[xml->len] = '\0';
}

static void toast_xml_append_raw(ToastXml *xml, const char *text) {
    toast_xml_append(xml, text, strlen(text));
}

static bool toast_xml_is_noncharacter(const char *text, size_t left) {
    return left >= 3u && (memcmp(text, "\xEF\xBF\xBE", 3) == 0 || memcmp(text, "\xEF\xBF\xBF", 3) == 0);
}

static void toast_xml_append_text(ToastXml *xml, const char *text) {
    size_t len = strlen(text);
    toast_xml_append_raw(xml, "<text>");
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x20u) {
            continue;
        }
        if (toast_xml_is_noncharacter(&text[i], len - i)) {
            i += 2u;
            continue;
        }
        switch (c) {
        case '&': toast_xml_append_raw(xml, "&amp;"); break;
        case '<': toast_xml_append_raw(xml, "&lt;"); break;
        case '>': toast_xml_append_raw(xml, "&gt;"); break;
        default:  toast_xml_append(xml, &text[i], 1u); break;
        }
    }
    toast_xml_append_raw(xml, "</text>");
}

ErrCode plat_toast_xml(const char *title, const char *body, char *out, size_t cap) {
    if (title == NULL || body == NULL || out == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    out[0] = '\0';
    if (!utf8_is_valid(title, strlen(title)) || !utf8_is_valid(body, strlen(body))) {
        return ERR_INVALID_UTF8;
    }
    ToastXml xml = {.out = out, .cap = cap};
    toast_xml_append_raw(&xml, "<toast><visual><binding template=\"ToastGeneric\">");
    toast_xml_append_text(&xml, title);
    toast_xml_append_text(&xml, body);
    toast_xml_append_raw(&xml, "</binding></visual><audio silent=\"true\"/></toast>");
    if (xml.is_full) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}

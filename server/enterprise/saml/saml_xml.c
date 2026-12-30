#include "enterprise/saml/saml_xml.h"

#include <libxml/c14n.h>
#include <libxml/parser.h>
#include <libxml/xmlIO.h>
#include <libxml/xmlerror.h>
#include <string.h>

#include "enterprise/saml/saml_response.h"

#define SAML_MAX_C14N_BYTES    (4u * SAML_MAX_XML_BYTES)
#define SAML_MAX_PREFIXES      16u
#define SAML_MAX_PREFIX_BYTES  256u

static bool saml_xml_is_plain(StrSlice xml) {
    if (xml.ptr == NULL || xml.len == 0 || xml.len > SAML_MAX_XML_BYTES || memchr(xml.ptr, '\0', xml.len) != NULL ||
        !utf8_is_valid(xml.ptr, xml.len)) {
        return false;
    }
    static const char DECLARATION[] = "<?xml ";
    size_t start = 0;
    if (xml.len > sizeof(DECLARATION) && memcmp(xml.ptr, DECLARATION, sizeof(DECLARATION) - 1u) == 0) {
        start = 1;
    }
    for (size_t i = start; i + 1u < xml.len; i++) {
        if (xml.ptr[i] == '<' && (xml.ptr[i + 1u] == '!' || xml.ptr[i + 1u] == '?')) {
            return false;
        }
    }
    return true;
}

static void saml_xml_discard_error(void *ctx, const char *format, ...) {
    (void)ctx;
    (void)format;
}

ErrCode saml_xml_parse(StrSlice xml, xmlDoc **out_doc) {
    if (!saml_xml_is_plain(xml)) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    xmlParserCtxt *ctx = xmlNewParserCtxt();
    if (ctx == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    xmlSetGenericErrorFunc(NULL, saml_xml_discard_error);
    const int options = XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING;
    xmlDoc *doc = xmlCtxtReadMemory(ctx, xml.ptr, (int)xml.len, NULL, "UTF-8", options);
    xmlFreeParserCtxt(ctx);
    if (doc == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    if (doc->intSubset != NULL || doc->extSubset != NULL || xmlDocGetRootElement(doc) == NULL) {
        xmlFreeDoc(doc);
        return ERR_UNSUPPORTED_FORMAT;
    }
    *out_doc = doc;
    return ERR_OK;
}

bool saml_xml_is(const xmlNode *node, const char *ns, const char *name) {
    return node != NULL && node->type == XML_ELEMENT_NODE && node->ns != NULL && node->ns->href != NULL &&
           strcmp((const char *)node->ns->href, ns) == 0 && strcmp((const char *)node->name, name) == 0;
}

static xmlNode *saml_xml_skip_to_element(xmlNode *node) {
    while (node != NULL && node->type != XML_ELEMENT_NODE) {
        node = node->next;
    }
    return node;
}

xmlNode *saml_xml_first_child(const xmlNode *parent) {
    return (parent != NULL) ? saml_xml_skip_to_element(parent->children) : NULL;
}

xmlNode *saml_xml_next(const xmlNode *node) {
    return (node != NULL) ? saml_xml_skip_to_element(node->next) : NULL;
}

xmlNode *saml_xml_walk(const xmlNode *node, const xmlNode *root) {
    xmlNode *child = saml_xml_first_child(node);
    if (child != NULL) {
        return child;
    }
    while (node != NULL && node != root) {
        xmlNode *next = saml_xml_next(node);
        if (next != NULL) {
            return next;
        }
        node = node->parent;
    }
    return NULL;
}

size_t saml_xml_count_children(const xmlNode *parent, const char *ns, const char *name) {
    size_t count = 0;
    for (const xmlNode *n = saml_xml_first_child(parent); n != NULL; n = saml_xml_next(n)) {
        count += saml_xml_is(n, ns, name) ? 1u : 0u;
    }
    return count;
}

xmlNode *saml_xml_only_child(const xmlNode *parent, const char *ns, const char *name) {
    xmlNode *found = NULL;
    for (xmlNode *n = saml_xml_first_child(parent); n != NULL; n = saml_xml_next(n)) {
        if (!saml_xml_is(n, ns, name)) {
            continue;
        }
        if (found != NULL) {
            return NULL;
        }
        found = n;
    }
    return found;
}

static bool saml_xml_copy(const xmlNode *text, char *out, size_t cap) {
    size_t len = 0;
    out[0] = '\0';
    for (const xmlNode *n = text; n != NULL; n = n->next) {
        if (n->type != XML_TEXT_NODE || n->content == NULL) {
            return false;
        }
        size_t part = strlen((const char *)n->content);
        if (part >= cap - len) {
            out[0] = '\0';
            return false;
        }
        memcpy(out + len, n->content, part);
        len += part;
        out[len] = '\0';
    }
    return true;
}

static const xmlAttr *saml_xml_find_attribute(const xmlNode *node, const char *name) {
    for (const xmlAttr *a = (node != NULL) ? node->properties : NULL; a != NULL; a = a->next) {
        if (a->ns == NULL && strcmp((const char *)a->name, name) == 0) {
            return a;
        }
    }
    return NULL;
}

bool saml_xml_has_attribute(const xmlNode *node, const char *name) {
    return saml_xml_find_attribute(node, name) != NULL;
}

bool saml_xml_attribute(const xmlNode *node, const char *name, char *out, size_t cap) {
    const xmlAttr *a = saml_xml_find_attribute(node, name);
    out[0] = '\0';
    return a != NULL && saml_xml_copy(a->children, out, cap) && out[0] != '\0';
}

bool saml_xml_attribute_is(const xmlNode *node, const char *name, const char *expected) {
    char value[512];
    return saml_xml_attribute(node, name, value, sizeof(value)) && strcmp(value, expected) == 0;
}

bool saml_xml_text(const xmlNode *node, char *out, size_t cap) {
    out[0] = '\0';
    return node != NULL && saml_xml_copy(node->children, out, cap) && out[0] != '\0';
}

typedef struct {
    const xmlNode *root;
    const xmlNode *excluded;
} SamlNodeSet;

static int saml_c14n_is_visible(void *ctx, xmlNode *node, xmlNode *parent) {
    const SamlNodeSet *set = ctx;
    bool is_element_like = node != NULL && node->type != XML_NAMESPACE_DECL && node->type != XML_ATTRIBUTE_NODE;
    const xmlNode *at = is_element_like ? node : parent;
    while (at != NULL && at != set->root) {
        if (at == set->excluded) {
            return 0;
        }
        at = at->parent;
    }
    return at != NULL;
}

typedef struct {
    SamlXmlSinkFn sink;
    void *sink_ctx;
    size_t written;
    ErrCode err;
} SamlC14nOut;

static int saml_c14n_write(void *ctx, const char *data, int len) {
    SamlC14nOut *out = ctx;
    if (len < 0 || out->err != ERR_OK) {
        return -1;
    }
    if ((size_t)len > SAML_MAX_C14N_BYTES - out->written) {
        out->err = ERR_TOO_LARGE;
        return -1;
    }
    out->written += (size_t)len;
    out->err = out->sink(out->sink_ctx, data, (size_t)len);
    return (out->err == ERR_OK) ? len : -1;
}

static bool saml_c14n_split_prefixes(char *text, xmlChar *out[SAML_MAX_PREFIXES + 1u]) {
    size_t count = 0;
    char *at = text;
    while (*at != '\0') {
        at += strspn(at, " \t\r\n");
        if (*at == '\0') {
            break;
        }
        if (count == SAML_MAX_PREFIXES) {
            return false;
        }
        out[count++] = (xmlChar *)at;
        at += strcspn(at, " \t\r\n");
        if (*at != '\0') {
            *at = '\0';
            at++;
        }
    }
    out[count] = NULL;
    return true;
}

ErrCode saml_xml_canonicalize(const xmlNode *root, const xmlNode *excluded, const char *prefixes, SamlXmlSinkFn sink,
                              void *sink_ctx) {
    char text[SAML_MAX_PREFIX_BYTES] = {0};
    xmlChar *list[SAML_MAX_PREFIXES + 1u] = {0};
    if (strlen(prefixes) >= sizeof(text)) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    memcpy(text, prefixes, strlen(prefixes));
    if (!saml_c14n_split_prefixes(text, list)) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    SamlNodeSet set = {.root = root, .excluded = excluded};
    SamlC14nOut out = {.sink = sink, .sink_ctx = sink_ctx, .err = ERR_OK};
    xmlOutputBuffer *buf = xmlOutputBufferCreateIO(saml_c14n_write, NULL, &out, NULL);
    if (buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    int rc = xmlC14NExecute(root->doc, saml_c14n_is_visible, &set, XML_C14N_EXCLUSIVE_1_0, list, 0, buf);
    int closed = xmlOutputBufferClose(buf);
    if (out.err != ERR_OK) {
        return out.err;
    }
    return (rc >= 0 && closed >= 0 && out.written > 0) ? ERR_OK : ERR_CRYPTO;
}

#ifndef CLACK_SERVER_ENTERPRISE_SAML_SAML_XML_H
#define CLACK_SERVER_ENTERPRISE_SAML_SAML_XML_H

#include <libxml/tree.h>
#include <stdbool.h>
#include <stddef.h>

#include "core/err.h"
#include "core/str.h"

#define SAML_NS_PROTOCOL  "urn:oasis:names:tc:SAML:2.0:protocol"
#define SAML_NS_ASSERTION "urn:oasis:names:tc:SAML:2.0:assertion"
#define SAML_NS_DSIG      "http://www.w3.org/2000/09/xmldsig#"
#define SAML_NS_EXC_C14N  "http://www.w3.org/2001/10/xml-exc-c14n#"

typedef ErrCode (*SamlXmlSinkFn)(void *ctx, const char *data, size_t len);

ErrCode saml_xml_parse(StrSlice xml, xmlDoc **out_doc);

bool saml_xml_is(const xmlNode *node, const char *ns, const char *name);
xmlNode *saml_xml_first_child(const xmlNode *parent);
xmlNode *saml_xml_next(const xmlNode *node);
xmlNode *saml_xml_walk(const xmlNode *node, const xmlNode *root);
size_t saml_xml_count_children(const xmlNode *parent, const char *ns, const char *name);
xmlNode *saml_xml_only_child(const xmlNode *parent, const char *ns, const char *name);

bool saml_xml_attribute(const xmlNode *node, const char *name, char *out, size_t cap);
bool saml_xml_has_attribute(const xmlNode *node, const char *name);
bool saml_xml_attribute_is(const xmlNode *node, const char *name, const char *expected);
bool saml_xml_text(const xmlNode *node, char *out, size_t cap);

ErrCode saml_xml_canonicalize(const xmlNode *root, const xmlNode *excluded, const char *prefixes, SamlXmlSinkFn sink,
                              void *sink_ctx);

#endif

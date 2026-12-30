#ifndef CLACK_TESTS_FAKE_SAML_IDP_H
#define CLACK_TESTS_FAKE_SAML_IDP_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fake_idp.h"
#include "net/sso_callback.h"
#include "platform/plat_net.h"
#include "saml_signer.h"
#include "test_util.h"

#define SAML_IDP_REPLY_BYTES 16384u
#define SAML_IDP_FORM_BYTES  60000u

typedef struct {
    SamlSigner signer;
    SamlDoc doc;
    uint16_t sp_port;
    char acs_url[64];
} FakeSamlIdp;

static inline uint16_t saml_idp_free_port(void) {
    int fd = plat_socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = (socklen_t)sizeof(addr);
    CHECK(plat_bind(fd, (const struct sockaddr *)&addr, len) == 0);
    CHECK(plat_getsockname(fd, (struct sockaddr *)&addr, &len) == 0);
    plat_socket_close(fd);
    return ntohs(addr.sin_port);
}

static inline void saml_idp_open(FakeSamlIdp *idp) {
    memset(idp, 0, sizeof(*idp));
    signer_open(&idp->signer, EVP_RSA_gen(2048));
    idp->doc = signer_doc((int64_t)time(NULL));
    idp->sp_port = saml_idp_free_port();
    snprintf(idp->acs_url, sizeof(idp->acs_url), "http://127.0.0.1:%u/saml/acs", (unsigned)idp->sp_port);
    idp->doc.acs_url = idp->acs_url;
}

static inline int saml_idp_exchange(int fd, const char *request, size_t len, char reply[SAML_IDP_REPLY_BYTES]) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = plat_send(fd, request + sent, len - sent);
        if (n <= 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    size_t got = 0;
    ssize_t n = 0;
    while (got + 1u < SAML_IDP_REPLY_BYTES &&
           (n = plat_recv(fd, reply + got, SAML_IDP_REPLY_BYTES - 1u - got)) > 0) {
        got += (size_t)n;
    }
    reply[got] = '\0';
    return http_parse_status(str_make(reply, got));
}

static inline int saml_idp_request(uint16_t port, const char *method, const char *target, const char *body,
                                   char reply[SAML_IDP_REPLY_BYTES]) {
    static char request[SAML_IDP_FORM_BYTES + 4096u];
    int len = snprintf(request, sizeof(request),
                       "%s %s HTTP/1.1\r\nHost: hub\r\nContent-Type: application/x-www-form-urlencoded\r\n"
                       "Content-Length: %zu\r\n\r\n%s",
                       method, target, strlen(body), body);
    CHECK(len > 0 && (size_t)len < sizeof(request));
    int fd = plat_socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    reply[0] = '\0';
    bool is_open = plat_connect(fd, (const struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0;
    CHECK(is_open);
    int status = is_open ? saml_idp_exchange(fd, request, (size_t)len, reply) : -1;
    plat_socket_close(fd);
    return status;
}

static inline bool saml_idp_location(const char *reply, char *out, size_t cap) {
    return http_find_header(str_from_cstr(reply), "Location", out, cap);
}

static inline void saml_idp_browse(FakeSamlIdp *idp, const char *url) {
    static char reply[SAML_IDP_REPLY_BYTES];
    static char location[SAML_IDP_REPLY_BYTES];
    static char xml[SIGNER_DOC_BYTES];
    static char encoded[SIGNER_DOC_BYTES * 2u];
    static char form[SAML_IDP_FORM_BYTES];
    char request_id[IDP_VALUE_BYTES];
    const char *path = strstr(url, "/saml/login?");
    CHECK(path != NULL);
    if (path == NULL) {
        return;
    }
    CHECK(saml_idp_request(idp->sp_port, "GET", path, "", reply) == 303);
    CHECK(saml_idp_location(reply, location, sizeof(location)));
    CHECK(strncmp(location, "https://idp.example.com/sso?SAMLRequest=", 40) == 0);
    CHECK(idp_param(location, "RelayState", request_id));

    idp->doc.request_id = request_id;
    signer_response(&idp->signer, &idp->doc, xml);
    signer_encode((const uint8_t *)xml, strlen(xml), encoded, sizeof(encoded));
    form[0] = '\0';
    CHECK(sso_query_append(form, sizeof(form), "SAMLResponse", encoded));
    CHECK(sso_query_append(form, sizeof(form), "RelayState", request_id));
    CHECK(saml_idp_request(idp->sp_port, "POST", "/saml/acs", form, reply) == 303);
    CHECK(saml_idp_location(reply, location, sizeof(location)));
    CHECK(strncmp(location, "http://127.0.0.1:", 17) == 0);
    CHECK(saml_idp_request(idp->sp_port, "POST", "/saml/acs", form, reply) == 400);

    HttpGetOptions opts = {.max_body_bytes = 65536u, .timeout_ms = 5000u, .allow_private = true};
    CHECK(http_get(str_from_cstr(location), &opts, idp_ignore_body, NULL) == ERR_OK);
}

#endif

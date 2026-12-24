#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clack/clack_client.h"

#define WAVE_CARD \
    "{\"status\":\"success\",\"title\":\"Hello from C!\"," \
    "\"actions\":[{\"type\":\"button\",\"id\":\"wave\",\"label\":\"Wave back\"}]}"

static volatile sig_atomic_t g_should_stop;

static void bot_on_signal(int sig) {
    (void)sig;
    g_should_stop = 1;
}

static void bot_check(const char *what, int32_t rc) {
    if (rc != CLACK_OK) {
        fprintf(stderr, "%s: %s\n", what, clack_error_string(rc));
    }
}

static void bot_on_interaction(ClackClient *client) {
    ClackInteraction in = {.struct_size = sizeof(in)};
    if (clack_client_interaction(client, &in) != 1) {
        return;
    }
    if (in.kind == CLACK_INTERACTION_COMMAND && strcmp(in.name, "hello") == 0) {
        bot_check("respond", clack_client_respond(client, in.interaction_id, 1, "Hello from C!", WAVE_CARD));
    } else if (in.kind == CLACK_INTERACTION_ACTION && strcmp(in.name, "wave") == 0) {
        bot_check("respond", clack_client_respond(client, in.interaction_id, 0,
                                                  "You waved. Only you can see this.", NULL));
    }
}

static int bot_on_event(ClackClient *client, const ClackEvent *event) {
    switch ((ClackEventType)event->type) {
    case CLACK_EVENT_SECURED:
        if (event->is_new_identity) {
            fprintf(stderr, "first contact: set CLACK_HUB_KEY to pin this hub: ");
            for (size_t i = 0; i < CLACK_IDENTITY_BYTES; i++) {
                fprintf(stderr, "%02x", (unsigned)event->identity[i]);
            }
            fprintf(stderr, "\n");
        }
        break;
    case CLACK_EVENT_SIGNED_IN:
        fprintf(stderr, "signed in\n");
        bot_check("register", clack_client_register_command(client, "hello", "", "Say hello"));
        break;
    case CLACK_EVENT_INTERACTION:
        bot_on_interaction(client);
        break;
    case CLACK_EVENT_ERROR:
        fprintf(stderr, "refused: %s\n", clack_error_string(event->error));
        break;
    case CLACK_EVENT_DISCONNECTED:
        fprintf(stderr, "disconnected: %s\n", clack_error_string(event->error));
        return event->will_retry;
    case CLACK_EVENT_NONE:
    case CLACK_EVENT_CHANNEL:
    case CLACK_EVENT_USER:
    case CLACK_EVENT_MESSAGE:
    case CLACK_EVENT_SYNC_DONE:
    case CLACK_EVENT_EPHEMERAL:
        break;
    }
    return 1;
}

static int bot_parse_port(const char *text, uint16_t *out) {
    char *end = NULL;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < 1 || value > 65535) {
        return 0;
    }
    *out = (uint16_t)value;
    return 1;
}

static int bot_hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

static int bot_parse_key(const char *hex, uint8_t out[CLACK_IDENTITY_BYTES]) {
    if (strlen(hex) != 2u * CLACK_IDENTITY_BYTES) {
        return 0;
    }
    for (size_t i = 0; i < CLACK_IDENTITY_BYTES; i++) {
        int high = bot_hex_digit(hex[2u * i]);
        int low = bot_hex_digit(hex[2u * i + 1u]);
        if (high < 0 || low < 0) {
            return 0;
        }
        out[i] = (uint8_t)(high * 16 + low);
    }
    return 1;
}

static int bot_run(ClackClient *client, const ClackConnectOptions *options, const char *token) {
    int32_t rc = clack_client_connect_bot(client, options, token);
    if (rc != CLACK_OK) {
        bot_check("connect", rc);
        return EXIT_FAILURE;
    }
    int is_running = 1;
    while (is_running && !g_should_stop) {
        clack_client_wait(client, 500);
        ClackEvent event = {0};
        while (is_running && clack_client_poll(client, &event) == 1) {
            is_running = bot_on_event(client, &event);
        }
    }
    return is_running ? EXIT_SUCCESS : EXIT_FAILURE;
}

int main(void) {
    const char *host = getenv("CLACK_HOST");
    const char *name = getenv("CLACK_BOT_NAME");
    const char *token = getenv("CLACK_BOT_TOKEN");
    const char *port = getenv("CLACK_PORT");
    const char *tls = getenv("CLACK_TLS");
    const char *hub_key = getenv("CLACK_HUB_KEY");
    uint8_t pinned[CLACK_IDENTITY_BYTES] = {0};
    ClackConnectOptions options = {
        .struct_size = sizeof(options),
        .host = host,
        .port = 7200,
        .use_tls = (tls == NULL || strcmp(tls, "0") != 0) ? 1 : 0,
        .user_name = name,
        .pinned_identity = (hub_key != NULL) ? pinned : NULL,
    };
    if (host == NULL || name == NULL || token == NULL || (port != NULL && !bot_parse_port(port, &options.port)) ||
        (hub_key != NULL && !bot_parse_key(hub_key, pinned))) {
        fprintf(stderr, "Set CLACK_HOST, CLACK_BOT_NAME and CLACK_BOT_TOKEN (see tools/bots/README.md).\n");
        return EXIT_FAILURE;
    }
    if (clack_abi_version() != CLACK_ABI_VERSION) {
        fprintf(stderr, "libclack_client has another ABI version\n");
        return EXIT_FAILURE;
    }
    signal(SIGINT, bot_on_signal);
    signal(SIGTERM, bot_on_signal);
    ClackClient *client = NULL;
    int32_t rc = clack_client_create(&client);
    if (rc != CLACK_OK) {
        bot_check("create", rc);
        return EXIT_FAILURE;
    }
    int status = bot_run(client, &options, token);
    clack_client_destroy(client);
    client = NULL;
    return status;
}

#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "clack/clack_client.h"
#include "core/card.h"
#include "crypto/crypto.h"
#include "hub/hub.h"
#include "net/transport.h"
#include "test_util.h"

#define TEST_PASSWORD "apps-test-password"
#define SCOPES_ALL    ((uint32_t)PROTO_SCOPE_MASK)
#define CARD_JSON     "{\"title\":\"Vote\",\"actions\":[{\"type\":\"button\",\"id\":\"yes\",\"label\":\"Yes\",\"value\":\"y1\"}]}"

typedef struct {
    Hub *hub;
    pthread_t thread;
    char dir[128];
    char db_path[160];
    char seg_dir[160];
    char blob_dir[160];
} LiveHub;

typedef struct {
    Transport *t;
    uint64_t user_id;
    uint64_t general_id;
    uint64_t bot_id;
    uint32_t results;
    ErrCode result_error;
    uint64_t result_target;
    uint64_t result_value;
    char result_text[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    uint32_t commands;
    bool command_deleted;
    char usage[PROTO_MAX_COMMAND_USAGE_BYTES + 1];
    uint32_t errors;
    ErrCode last_error;
    uint32_t messages;
    uint64_t message_id;
    uint64_t message_author;
    uint32_t e2ee_messages;
    uint64_t e2ee_message_id;
    char text[PROTO_MAX_TEXT_BYTES + 1];
    uint32_t ephemerals;
    char ephemeral[512];
    uint32_t bots;
    uint32_t bot_channels;
    bool bot_online;
    uint32_t hooks;
    uint32_t hook_delivered;
    uint32_t hook_failed;
    uint32_t deliveries;
    char delivery[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    uint32_t list_done;
} Human;

typedef struct {
    ClackClient *c;
    bool is_signed_in;
    bool is_refused;
    uint32_t channels;
    uint32_t messages;
    uint32_t errors;
    int32_t last_error;
    uint32_t interactions;
    ClackInteraction last;
    char value[256];
} Bot;

static LiveHub g_lh;
static Human g_alice;
static Human g_mallory;
static Bot g_bot;
static char g_token[PROTO_MAX_ADMIN_TEXT_BYTES + 1];

static void *hub_thread_fn(void *arg) {
    LiveHub *lh = arg;
    CHECK(hub_run(lh->hub) == ERR_OK);
    return NULL;
}

static void hub_launch(LiveHub *lh) {
    HubConfig cfg = {0};
    cfg.is_loopback_only = true;
    cfg.db_path = lh->db_path;
    cfg.blob_dir = lh->blob_dir;
    cfg.seg_dir = lh->seg_dir;
    cfg.live.user_rate = (RateLimit){.burst = 200u, .per_second = 200u};
    cfg.password_cost = AUTH_COST_MIN;
    cfg.has_webhook_listener = true;
    CHECK(hub_create(&cfg, &lh->hub) == ERR_OK);
    CHECK(pthread_create(&lh->thread, NULL, hub_thread_fn, lh) == 0);
}

static void hub_halt(LiveHub *lh) {
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
}

static void rm_tree_shallow(const char *dir) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return;
    }
    struct dirent *ent = NULL;
    char path[512];
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
            unlink(path);
        }
    }
    closedir(d);
    rmdir(dir);
}

static void human_admin_event(Human *h, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_ADMIN_RESULT:
        h->results++;
        h->result_error = evt->data.admin_result.error;
        h->result_target = evt->data.admin_result.target_id;
        h->result_value = evt->data.admin_result.value;
        snprintf(h->result_text, sizeof(h->result_text), "%s", evt->data.admin_result.text);
        break;
    case NET_EVT_ADMIN_BOT:
        h->bots++;
        h->bot_channels = evt->data.admin_bot.channel_count;
        h->bot_online = evt->data.admin_bot.is_online;
        break;
    case NET_EVT_ADMIN_WEBHOOK:
        h->hooks++;
        h->hook_delivered = evt->data.admin_webhook.delivered;
        h->hook_failed = evt->data.admin_webhook.failed;
        break;
    case NET_EVT_ADMIN_DELIVERY:
        h->deliveries++;
        if (h->deliveries == 1) {
            snprintf(h->delivery, sizeof(h->delivery), "%s", evt->data.admin_delivery.detail);
        }
        break;
    case NET_EVT_ADMIN_LIST_DONE: h->list_done++; break;
    default: break;
    }
}

static void human_event(Human *h, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_WELCOME: h->user_id = evt->data.welcome.user_id; break;
    case NET_EVT_USER:
        if (evt->data.user.is_bot) {
            h->bot_id = evt->data.user.user_id;
        }
        break;
    case NET_EVT_CHANNEL:
        if (h->general_id == 0) {
            NetCommand sync = {.type = NET_CMD_SYNC};
            h->general_id = evt->data.channel.channel_id;
            sync.data.sync.channel_id = h->general_id;
            CHECK(transport_send(h->t, &sync) == ERR_OK);
        }
        break;
    case NET_EVT_MESSAGE:
        h->messages++;
        h->message_id = evt->data.message.message_id;
        h->message_author = evt->data.message.author_id;
        snprintf(h->text, sizeof(h->text), "%s", evt->data.message.text);
        break;
    case NET_EVT_E2EE_MESSAGE:
        h->e2ee_messages++;
        h->e2ee_message_id = evt->data.e2ee_message.message_id;
        break;
    case NET_EVT_COMMAND:
        h->commands++;
        h->command_deleted = evt->data.command.is_deleted;
        snprintf(h->usage, sizeof(h->usage), "%s", evt->data.command.usage);
        break;
    case NET_EVT_EPHEMERAL:
        h->ephemerals++;
        snprintf(h->ephemeral, sizeof(h->ephemeral), "%s", evt->data.ephemeral.text);
        break;
    case NET_EVT_SERVER_ERROR:
        h->errors++;
        h->last_error = evt->data.server_error.code;
        break;
    default: human_admin_event(h, evt); break;
    }
}

static void bot_pump(Bot *b) {
    ClackEvent evt;
    while (b->c != NULL && clack_client_poll(b->c, &evt) == 1) {
        switch (evt.type) {
        case CLACK_EVENT_SIGNED_IN: b->is_signed_in = true; break;
        case CLACK_EVENT_CHANNEL: b->channels++; break;
        case CLACK_EVENT_MESSAGE: b->messages++; break;
        case CLACK_EVENT_DISCONNECTED:
            b->is_refused = !evt.will_retry || evt.error != 0;
            break;
        case CLACK_EVENT_ERROR:
            b->errors++;
            b->last_error = evt.error;
            break;
        case CLACK_EVENT_INTERACTION:
            b->last.struct_size = sizeof(b->last);
            CHECK(clack_client_interaction(b->c, &b->last) == 1);
            snprintf(b->value, sizeof(b->value), "%s", b->last.value);
            b->last.value = NULL;
            b->interactions++;
            break;
        default: break;
        }
    }
}

static void pump_all(void) {
    Human *humans[] = {&g_alice, &g_mallory};
    for (size_t i = 0; i < 2; i++) {
        NetEvent evt = {0};
        while (humans[i]->t != NULL && transport_poll_event(humans[i]->t, &evt)) {
            human_event(humans[i], &evt);
            net_event_release(&evt);
        }
    }
    bot_pump(&g_bot);
}

#define WAIT_FOR(cond)                                        \
    do {                                                      \
        for (int w_ = 0; w_ < 2000 && !(cond); w_++) {        \
            pump_all();                                       \
            test_sleep_us(3000);                              \
        }                                                     \
        CHECK(cond);                                          \
    } while (0)

static void settle(void) {
    for (int i = 0; i < 30; i++) {
        pump_all();
        test_sleep_us(3000);
    }
}

static void human_connect(Human *h, const char *name, NetAuthMethod method) {
    memset(h, 0, sizeof(*h));
    NetCredentials creds = {.method = method, .password_len = sizeof(TEST_PASSWORD) - 1u};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", name);
    memcpy(creds.password, TEST_PASSWORD, creds.password_len);
    CHECK(transport_start(&creds, NULL, NULL, &h->t) == ERR_OK);
    NetCommand cmd = {.type = NET_CMD_CONNECT};
    snprintf(cmd.data.connect.host, sizeof(cmd.data.connect.host), "127.0.0.1");
    cmd.data.connect.port = hub_port(g_lh.hub);
    CHECK(transport_send(h->t, &cmd) == ERR_OK);
    WAIT_FOR(h->user_id != 0 && h->general_id != 0);
}

static void bot_connect(const char *token) {
    clack_client_destroy(g_bot.c);
    memset(&g_bot, 0, sizeof(g_bot));
    CHECK(clack_client_create(&g_bot.c) == CLACK_OK);
    ClackConnectOptions o = {.struct_size = sizeof(o), .host = "127.0.0.1", .port = hub_port(g_lh.hub),
                             .user_name = "deploybot"};
    CHECK(clack_client_connect_bot(g_bot.c, &o, "clackbot-nope") == CLACK_E_INVALID_ARG);
    CHECK(clack_client_connect_bot(g_bot.c, &o, token) == CLACK_OK);
}

static void admin(Human *h, ProtoAdminOp op, uint64_t target, uint64_t target2, uint32_t value, const char *text) {
    NetCommand cmd = {0};
    uint32_t before = h->results + h->list_done;
    CHECK(net_command_make_admin(op, target, target2, value, str_from_cstr(text), &cmd) == ERR_OK);
    CHECK(transport_send(h->t, &cmd) == ERR_OK);
    WAIT_FOR(h->results + h->list_done > before);
}

static void invoke(Human *h, const char *name, const char *args) {
    NetCommand cmd = {0};
    CHECK(net_command_make_command_invoke(h->general_id, str_from_cstr(name), str_from_cstr(args), &cmd) == ERR_OK);
    CHECK(transport_send(h->t, &cmd) == ERR_OK);
}

static void press(Human *h, uint64_t message_id, uint8_t action) {
    NetCommand cmd = {0};
    CHECK(net_command_make_card_action(h->general_id, message_id, action, 0, &cmd) == ERR_OK);
    CHECK(transport_send(h->t, &cmd) == ERR_OK);
}

static int hook_post(const char *path, const char *body) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(hub_webhook_port(g_lh.hub))};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    char req[2048];
    int n = snprintf(req, sizeof(req), "POST %s HTTP/1.1\r\nHost: x\r\nContent-Length: %zu\r\n\r\n%s", path,
                     strlen(body), body);
    CHECK(send(fd, req, (size_t)n, 0) == n);
    char resp[512] = {0};
    size_t got = 0;
    ssize_t r = 0;
    while (got < sizeof(resp) - 1u && (r = recv(fd, resp + got, sizeof(resp) - 1u - got, 0)) > 0) {
        got += (size_t)r;
    }
    close(fd);
    return (strncmp(resp, "HTTP/1.1 ", 9) == 0) ? (int)strtol(resp + 9, NULL, 10) : -1;
}

static void test_only_admins_manage_bots(void) {
    admin(&g_mallory, PROTO_ADMIN_BOT_CREATE, 0, 0, SCOPES_ALL, "evilbot");
    CHECK(g_mallory.result_error == ERR_FORBIDDEN && g_mallory.result_text[0] == '\0');
    admin(&g_alice, PROTO_ADMIN_BOT_CREATE, 0, 0, 0, "deploybot");
    CHECK(g_alice.result_error == ERR_FORBIDDEN);
    admin(&g_alice, PROTO_ADMIN_BOT_CREATE, 0, 0, SCOPES_ALL, "mallory");
    CHECK(g_alice.result_error == ERR_NAME_TAKEN);
    admin(&g_alice, PROTO_ADMIN_BOT_CREATE, 0, 0, SCOPES_ALL, "deploybot");
    CHECK(g_alice.result_error == ERR_OK && strncmp(g_alice.result_text, "clackbot-", 9) == 0);
    snprintf(g_token, sizeof(g_token), "%s", g_alice.result_text);
    WAIT_FOR(g_alice.bot_id != 0 && g_alice.bot_id == g_alice.result_target);
    uint64_t bot_id = g_alice.bot_id;
    admin(&g_alice, PROTO_ADMIN_SET_ROLE, bot_id, 0, PROTO_ROLE_ADMIN, "");
    CHECK(g_alice.result_error != ERR_OK);
    admin(&g_alice, PROTO_ADMIN_RESET_CODE, bot_id, 0, 0, "");
    CHECK(g_alice.result_error != ERR_OK && g_alice.result_text[0] == '\0');
}

static void test_command_flow(void) {
    bot_connect(g_token);
    WAIT_FOR(g_bot.is_signed_in);
    CHECK(clack_client_register_command(g_bot.c, "Bad Name", "", "") == CLACK_E_INVALID_ARG);
    CHECK(clack_client_register_command(g_bot.c, "deploy", "<env>", "Ship it") == CLACK_OK);
    WAIT_FOR(g_alice.commands == 1 && g_mallory.commands == 1);
    CHECK(strcmp(g_alice.usage, "<env>") == 0);

    invoke(&g_alice, "deploy", "prod");
    WAIT_FOR(g_alice.errors == 1);
    CHECK(g_alice.last_error == ERR_NO_SUCH_COMMAND && g_bot.interactions == 0);
    admin(&g_alice, PROTO_ADMIN_BOT_CHANNEL, g_alice.bot_id, g_alice.general_id, 1, "");
    CHECK(g_alice.result_error == ERR_OK);
    WAIT_FOR(g_bot.channels == 1);

    invoke(&g_alice, "deploy", "prod --now");
    WAIT_FOR(g_bot.interactions == 1);
    CHECK(g_bot.last.kind == CLACK_INTERACTION_COMMAND && strcmp(g_bot.last.name, "deploy") == 0);
    CHECK(strcmp(g_bot.value, "prod --now") == 0 && strcmp(g_bot.last.user_name, "alice") == 0);
    CHECK(clack_client_respond(g_bot.c, g_bot.last.interaction_id, 0, "only you", NULL) == CLACK_OK);
    WAIT_FOR(g_alice.ephemerals == 1);
    CHECK(strcmp(g_alice.ephemeral, "only you") == 0);
    settle();
    CHECK(g_mallory.ephemerals == 0 && g_mallory.messages == 0 && g_alice.messages == 0);
}

static void test_card_flow(void) {
    CHECK(clack_client_respond(g_bot.c, g_bot.last.interaction_id, 1, "Vote now", "{bad") == CLACK_E_INVALID_ARG);
    CHECK(clack_client_respond(g_bot.c, g_bot.last.interaction_id, 1, "Vote now", CARD_JSON) == CLACK_OK);
    WAIT_FOR(g_alice.messages == 1 && g_mallory.messages == 1);
    CHECK(strstr(g_mallory.text, CARD_MARKER) != NULL && g_mallory.message_author == g_alice.bot_id);

    press(&g_mallory, g_mallory.message_id, 0);
    WAIT_FOR(g_bot.interactions == 2);
    CHECK(g_bot.last.kind == CLACK_INTERACTION_ACTION && strcmp(g_bot.last.name, "yes") == 0);
    CHECK(strcmp(g_bot.value, "y1") == 0 && g_bot.last.message_id == g_mallory.message_id);
    CHECK(strcmp(g_bot.last.user_name, "mallory") == 0);
    uint32_t errors = g_mallory.errors;
    press(&g_mallory, g_mallory.message_id, 4);
    press(&g_mallory, g_mallory.message_id + 99u, 0);
    WAIT_FOR(g_mallory.errors == errors + 2u);
    CHECK(g_bot.interactions == 2);
}

static void test_people_cannot_forge_cards(void) {
    char body[512];
    int n = snprintf(body, sizeof(body), "fake%s%s", CARD_MARKER, CARD_JSON);
    NetCommand cmd = {0};
    uint32_t seen = g_alice.messages;
    uint32_t mallory_errors = g_mallory.errors;
    CHECK(net_command_make_send_text(g_mallory.general_id, str_make(body, (size_t)n), &cmd) == ERR_OK);
    CHECK(transport_send(g_mallory.t, &cmd) == ERR_OK);
    WAIT_FOR(g_mallory.errors == mallory_errors + 1u);
    CHECK(g_mallory.last_error == ERR_FORBIDDEN && g_alice.messages == seen);

    uint32_t e2ee_seen = g_alice.e2ee_messages;
    CHECK(net_command_make_send_e2ee(g_mallory.general_id, 0u, bytes_make((const uint8_t *)body, (size_t)n), &cmd) ==
          ERR_OK);
    CHECK(transport_send(g_mallory.t, &cmd) == ERR_OK);
    WAIT_FOR(g_alice.e2ee_messages == e2ee_seen + 1u);
    uint32_t errors = g_alice.errors;
    uint32_t interactions = g_bot.interactions;
    press(&g_alice, g_alice.e2ee_message_id, 0);
    WAIT_FOR(g_alice.errors == errors + 1u);
    CHECK(net_command_make_bot_respond(1, true, str_from_cstr("x"), &cmd) == ERR_OK);
    CHECK(transport_send(g_alice.t, &cmd) == ERR_OK);
    WAIT_FOR(g_alice.errors == errors + 2u);
    CHECK(g_alice.last_error == ERR_FORBIDDEN && g_bot.interactions == interactions);
}

static void test_response_limits(void) {
    uint64_t id = g_bot.last.interaction_id;
    uint32_t errors = g_bot.errors;
    uint32_t seen = g_mallory.ephemerals;
    for (int i = 0; i < 7; i++) {
        CHECK(clack_client_respond(g_bot.c, id, 0, "again", NULL) == CLACK_OK);
    }
    WAIT_FOR(g_bot.errors == errors + 2u);
    CHECK(g_mallory.ephemerals == seen + 5u);
    CHECK(clack_client_respond(g_bot.c, id + 1u, 0, "guess", NULL) == CLACK_OK);
    WAIT_FOR(g_bot.errors == errors + 3u);
}

static void test_scopes(void) {
    admin(&g_alice, PROTO_ADMIN_BOT_SCOPES, g_alice.bot_id, 0,
          (uint32_t)PROTO_SCOPE_COMMANDS_HANDLE | (uint32_t)PROTO_SCOPE_REACTIONS_WRITE, "");
    CHECK(g_alice.result_error == ERR_OK);
    bot_connect(g_token);
    WAIT_FOR(g_bot.is_signed_in && g_bot.channels == 1);
    CHECK(clack_client_send_text(g_bot.c, g_alice.general_id, "denied", 6) == CLACK_OK);
    CHECK(clack_client_request_history(g_bot.c, g_alice.general_id, 0) == CLACK_OK);
    WAIT_FOR(g_bot.errors == 2);
    CHECK(g_bot.last_error == (int32_t)ERR_FORBIDDEN && g_bot.messages == 0);
    invoke(&g_alice, "deploy", "");
    WAIT_FOR(g_bot.interactions == 1);
    CHECK(clack_client_respond(g_bot.c, g_bot.last.interaction_id, 1, "public", NULL) == CLACK_OK);
    WAIT_FOR(g_bot.errors == 3);
    admin(&g_alice, PROTO_ADMIN_BOT_SCOPES, g_alice.bot_id, 0, SCOPES_ALL, "");
    bot_connect(g_token);
    WAIT_FOR(g_bot.is_signed_in && g_bot.channels == 1);
    uint32_t seen = g_alice.messages;
    CHECK(clack_client_request_history(g_bot.c, g_alice.general_id, CLACK_HISTORY_NONE) == CLACK_OK);
    settle();
    CHECK(g_bot.messages == 0);
    CHECK(clack_client_send_card(g_bot.c, g_alice.general_id, "card", CARD_JSON) == CLACK_OK);
    WAIT_FOR(g_alice.messages == seen + 1u && g_bot.messages == 1);
}

static void test_webhooks(void) {
    admin(&g_alice, PROTO_ADMIN_WEBHOOK_CREATE, g_alice.user_id, g_alice.general_id, 0, "ci");
    CHECK(g_alice.result_error != ERR_OK);
    admin(&g_alice, PROTO_ADMIN_WEBHOOK_CREATE, g_alice.bot_id, g_alice.general_id, 0, "ci");
    CHECK(g_alice.result_error == ERR_OK);
    char url[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    snprintf(url, sizeof(url), "%s", g_alice.result_text);
    uint64_t hook_id = g_alice.result_value;
    const char *path = strstr(url, "/hooks/");
    CHECK(path != NULL);
    uint32_t seen = g_alice.messages;
    CHECK(hook_post(path, "{\"text\":\"build passed\"}") == 200);
    WAIT_FOR(g_alice.messages == seen + 1u);
    CHECK(strcmp(g_alice.text, "build passed") == 0 && g_alice.message_author == g_alice.bot_id);
    CHECK(hook_post(path, "{\"attachments\":[{\"color\":\"good\",\"title\":\"CI\"}]}") == 200);
    WAIT_FOR(g_alice.messages == seen + 2u);
    CHECK(strstr(g_alice.text, "\"success\"") != NULL);
    CHECK(hook_post(path, "not json") == 400);
    CHECK(hook_post("/hooks/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "{\"text\":\"x\"}") == 404);
    CHECK(hook_post("/", "{}") == 404);
    admin(&g_alice, PROTO_ADMIN_WEBHOOK_LIST, 0, 0, 0, "");
    WAIT_FOR(g_alice.hooks == 1);
    CHECK(g_alice.hook_delivered == 2 && g_alice.hook_failed == 1);
    admin(&g_alice, PROTO_ADMIN_DELIVERY_LIST, 0, 0, 0, "");
    CHECK(g_alice.deliveries >= 1 && strncmp(g_alice.delivery, "ci: ", 4) == 0);
    CHECK(strstr(g_alice.delivery, path + 7) == NULL);
    admin(&g_alice, PROTO_ADMIN_WEBHOOK_REVOKE, hook_id, 0, 0, "");
    CHECK(g_alice.result_error == ERR_OK);
    CHECK(hook_post(path, "{\"text\":\"x\"}") == 404);
}

static void test_state_survives_restart(void) {
    admin(&g_alice, PROTO_ADMIN_WEBHOOK_CREATE, g_alice.bot_id, g_alice.general_id, 0, "kept");
    char path[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    snprintf(path, sizeof(path), "%s", strstr(g_alice.result_text, "/hooks/"));
    transport_stop(&g_alice.t);
    transport_stop(&g_mallory.t);
    clack_client_destroy(g_bot.c);
    g_bot.c = NULL;
    hub_halt(&g_lh);
    hub_launch(&g_lh);
    human_connect(&g_alice, "alice", NET_AUTH_LOGIN);
    human_connect(&g_mallory, "mallory", NET_AUTH_LOGIN);
    WAIT_FOR(g_alice.commands == 1 && g_alice.bot_id != 0);
    invoke(&g_alice, "deploy", "");
    WAIT_FOR(g_alice.errors == 1);
    CHECK(g_alice.last_error == ERR_APP_OFFLINE);
    CHECK(hook_post(path, "{\"text\":\"after restart\"}") == 200);
    WAIT_FOR(strcmp(g_alice.text, "after restart") == 0);
}

static void test_rotate_and_revoke(void) {
    char old[sizeof(g_token)];
    snprintf(old, sizeof(old), "%s", g_token);
    bot_connect(old);
    WAIT_FOR(g_bot.is_signed_in);
    admin(&g_alice, PROTO_ADMIN_BOT_ROTATE, g_alice.bot_id, 0, 0, "");
    snprintf(g_token, sizeof(g_token), "%s", g_alice.result_text);
    CHECK(g_alice.result_error == ERR_OK && strcmp(g_token, old) != 0);
    bot_connect(old);
    WAIT_FOR(g_bot.is_refused);
    CHECK(!g_bot.is_signed_in);
    bot_connect(g_token);
    WAIT_FOR(g_bot.is_signed_in);
    g_alice.bots = 0;
    admin(&g_alice, PROTO_ADMIN_BOT_LIST, 0, 0, 0, "");
    CHECK(g_alice.bots == 1 && g_alice.bot_online && g_alice.bot_channels == 1);

    uint32_t commands = g_alice.commands;
    admin(&g_alice, PROTO_ADMIN_BOT_REVOKE, g_alice.bot_id, 0, 0, "");
    CHECK(g_alice.result_error == ERR_OK);
    WAIT_FOR(g_alice.commands == commands + 1u);
    CHECK(g_alice.command_deleted);
    bot_connect(g_token);
    WAIT_FOR(g_bot.is_refused);
    CHECK(!g_bot.is_signed_in);
    g_alice.hooks = 0;
    admin(&g_alice, PROTO_ADMIN_WEBHOOK_LIST, 0, 0, 0, "");
    CHECK(g_alice.hooks == 0);
    admin(&g_alice, PROTO_ADMIN_BOT_ROTATE, g_alice.bot_id, 0, 0, "");
    CHECK(g_alice.result_error != ERR_OK);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    snprintf(g_lh.dir, sizeof(g_lh.dir), "/tmp/clack-apps-XXXXXX");
    CHECK(mkdtemp(g_lh.dir) != NULL);
    snprintf(g_lh.db_path, sizeof(g_lh.db_path), "%s/server.db", g_lh.dir);
    snprintf(g_lh.seg_dir, sizeof(g_lh.seg_dir), "%s/segments", g_lh.dir);
    snprintf(g_lh.blob_dir, sizeof(g_lh.blob_dir), "%s/blobs", g_lh.dir);
    hub_launch(&g_lh);
    human_connect(&g_alice, "alice", NET_AUTH_REGISTER);
    human_connect(&g_mallory, "mallory", NET_AUTH_REGISTER);
    RUN_TEST(test_only_admins_manage_bots);
    RUN_TEST(test_command_flow);
    RUN_TEST(test_card_flow);
    RUN_TEST(test_people_cannot_forge_cards);
    RUN_TEST(test_response_limits);
    RUN_TEST(test_scopes);
    RUN_TEST(test_webhooks);
    RUN_TEST(test_state_survives_restart);
    RUN_TEST(test_rotate_and_revoke);
    transport_stop(&g_alice.t);
    transport_stop(&g_mallory.t);
    clack_client_destroy(g_bot.c);
    hub_halt(&g_lh);
    rm_tree_shallow(g_lh.seg_dir);
    rm_tree_shallow(g_lh.blob_dir);
    rm_tree_shallow(g_lh.dir);
    return test_finish("apps");
}

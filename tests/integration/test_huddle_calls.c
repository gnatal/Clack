#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "crypto/crypto.h"
#include "hub/hub.h"
#include "media/call_video.h"
#include "net/call_wire.h"
#include "platform/plat_net.h"
#include "test_util.h"
#include "ui/app/app_internal.h"

#define PASSWORD     "huddle-calls-password"
#define WAIT_MS      8000u
#define MIC_RATE     48000u
#define MIC_SECONDS  60u
#define SCREEN_W     320u
#define SCREEN_H     180u

typedef struct {
    Hub *hub;
    pthread_t thread;
    char dir[128];
} LiveHub;

typedef struct {
    AppState *state;
    uint64_t general_id;
} Client;

static void *hub_main(void *arg) {
    (void)hub_run(arg);
    return NULL;
}

static void remove_tree(const char *path) {
    DIR *dir = opendir(path);
    if (dir == NULL) {
        unlink(path);
        return;
    }
    for (struct dirent *ent = readdir(dir); ent != NULL; ent = readdir(dir)) {
        char child[512];
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
            remove_tree(child);
        }
    }
    closedir(dir);
    rmdir(path);
}

static void hub_open(LiveHub *lh) {
    char db[160];
    char blobs[160];
    char segments[160];
    snprintf(db, sizeof(db), "%s/server.db", lh->dir);
    snprintf(blobs, sizeof(blobs), "%s/blobs", lh->dir);
    snprintf(segments, sizeof(segments), "%s/segments", lh->dir);
    HubConfig cfg = {.is_loopback_only = true, .db_path = db, .blob_dir = blobs, .seg_dir = segments};
    cfg.live.user_rate = (RateLimit){.burst = 400u, .per_second = 400u};
    cfg.live.register_rate = (RateLimit){.burst = 40u, .per_second = 40u};
    cfg.password_cost = AUTH_COST_MIN;
    CHECK(hub_create(&cfg, &lh->hub) == ERR_OK);
    CHECK(pthread_create(&lh->thread, NULL, hub_main, lh->hub) == 0);
}

static void hub_close(LiveHub *lh) {
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
}

static void write_pulsing_tone(const char *path) {
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file == NULL) {
        return;
    }
    for (uint32_t i = 0; i < MIC_RATE * MIC_SECONDS; i++) {
        bool is_on = (i / (MIC_RATE / 4u)) % 2u == 0u;
        int16_t level = (i % 160u < 80u) ? 12000 : -12000;
        int16_t sample = is_on ? level : 0;
        (void)fwrite(&sample, sizeof(sample), 1u, file);
    }
    fclose(file);
}

static void client_open(Client *client, const LiveHub *lh, const char *name, SDL_Renderer *renderer) {
    AppState *state = calloc(1, sizeof(*state));
    CHECK(state != NULL);
    if (state == NULL) {
        exit(1);
    }
    client->state = state;
    state->renderer = renderer;
    snprintf(state->config.server_host, sizeof(state->config.server_host), "127.0.0.1");
    snprintf(state->config.data_dir, sizeof(state->config.data_dir), "%s/%s", lh->dir, name);
    CHECK(mkdir(state->config.data_dir, 0700) == 0);
    int path_len = snprintf(state->prefs_path, sizeof(state->prefs_path), "%s/prefs.json", state->config.data_dir);
    CHECK(path_len > 0 && (size_t)path_len < sizeof(state->prefs_path));
    CHECK(dir_init(&state->dir) == ERR_OK);
    CHECK(app_call_init(state, NULL, NULL) == ERR_OK);
    app_huddle_init(state);

    NetCredentials creds = {.method = NET_AUTH_REGISTER, .password_len = strlen(PASSWORD)};
    snprintf(creds.user_name, sizeof(creds.user_name), "%s", name);
    snprintf(creds.password, sizeof(creds.password), "%s", PASSWORD);
    CHECK(transport_start(&creds, NULL, NULL, &state->transport) == ERR_OK);
    NetCommand cmd = {.type = NET_CMD_CONNECT};
    snprintf(cmd.data.connect.host, sizeof(cmd.data.connect.host), "127.0.0.1");
    cmd.data.connect.port = hub_port(lh->hub);
    CHECK(transport_send(state->transport, &cmd) == ERR_OK);
}

static void client_close(Client *client) {
    app_huddle_shutdown(client->state);
    app_call_shutdown(client->state);
    transport_stop(&client->state->transport);
    dir_destroy(&client->state->dir);
    free(client->state);
    client->state = NULL;
}

static void client_drain(Client *client) {
    AppState *state = client->state;
    NetEvent evt;
    while (transport_poll_event(state->transport, &evt)) {
        if (evt.type == NET_EVT_WELCOME) {
            state->self_user_id = evt.data.welcome.user_id;
            state->conn_status = CONN_STATUS_ONLINE;
        } else if (evt.type == NET_EVT_CHANNEL && strcmp(evt.data.channel.name, "general") == 0) {
            DirChannel *channel = NULL;
            client->general_id = evt.data.channel.channel_id;
            CHECK(dir_upsert_channel(&state->dir, client->general_id, str_from_cstr("general"), &channel) == ERR_OK);
            state->active_channel_id = client->general_id;
        } else if (evt.type == NET_EVT_SERVER_ERROR) {
            (void)app_huddle_on_server_error(state, evt.data.server_error.code);
        }
        app_huddle_on_net_event(state, &evt);
        net_event_release(&evt);
    }
    app_huddle_drain(state);
}

typedef bool (*Condition)(const Client *alice, const Client *bob);

static bool wait_until(Client *alice, Client *bob, Condition is_met) {
    for (Uint64 end = SDL_GetTicks() + WAIT_MS; SDL_GetTicks() < end; SDL_Delay(5)) {
        client_drain(alice);
        client_drain(bob);
        if (is_met(alice, bob)) {
            return true;
        }
    }
    return false;
}

static bool both_online(const Client *alice, const Client *bob) {
    return alice->general_id != 0 && bob->general_id != 0 && alice->state->self_user_id != 0 &&
           bob->state->self_user_id != 0;
}

static bool alice_is_alone(const Client *alice, const Client *bob) {
    const AppHuddleRoom *room = app_huddle_find_channel(bob->state, bob->general_id);
    return alice->state->huddle.is_media_running && room != NULL && room->count == 1u;
}

static bool both_running(const Client *alice, const Client *bob) {
    const AppHuddleRoom *room = app_huddle_find_channel(alice->state, alice->general_id);
    return alice->state->huddle.is_media_running && bob->state->huddle.is_media_running && room != NULL &&
           room->count == 2u;
}

static bool bob_hears_alice(const Client *alice, const Client *bob) {
    return bob->state->huddle.active_speaker_id == alice->state->self_user_id;
}

static bool alice_sees_recording(const Client *alice, const Client *bob) {
    (void)bob;
    return alice->state->huddle.any_recording;
}

static bool bob_sees_screen(const Client *alice, const Client *bob) {
    const AppHuddleVideo *video = app_huddle_video(bob->state, alice->state->self_user_id);
    return video != NULL && video->has_video && video->is_screen && video->texture != NULL;
}

static bool bob_left(const Client *alice, const Client *bob) {
    const AppHuddleRoom *room = app_huddle_find_channel(alice->state, alice->general_id);
    return !bob->state->huddle.is_joined && room != NULL && room->count == 1u;
}

static bool bob_reads_alice(const Client *alice, const Client *bob) {
    const CaptionBuffer *captions = &bob->state->huddle.captions;
    (void)alice;
    return captions->count > 0 && strcmp(captions->lines[0].speaker, "alice") == 0 &&
           strcmp(captions->lines[0].text, "Ship it.") == 0;
}

static bool bob_captions_failed(const Client *alice, const Client *bob) {
    (void)alice;
    return bob->state->huddle.caption_status == APP_CAPTIONS_FAILED;
}

static size_t recorded_sound_bytes(const Client *client) {
    char dir_path[APP_MAX_PATH_BYTES + 32];
    char path[APP_MAX_PATH_BYTES + 400];
    size_t sound = 0;
    snprintf(dir_path, sizeof(dir_path), "%s/recordings", client->state->config.data_dir);
    DIR *dir = opendir(dir_path);
    CHECK(dir != NULL);
    for (struct dirent *ent = (dir != NULL) ? readdir(dir) : NULL; ent != NULL; ent = readdir(dir)) {
        snprintf(path, sizeof(path), "%s/%s", dir_path, ent->d_name);
        FILE *file = (strstr(ent->d_name, ".mkv") != NULL) ? fopen(path, "rb") : NULL;
        for (int byte = (file != NULL) ? fgetc(file) : EOF; byte != EOF; byte = fgetc(file)) {
            sound += (byte != 0 && byte != 0xFF) ? 1u : 0u;
        }
        if (file != NULL) {
            fclose(file);
        }
    }
    if (dir != NULL) {
        closedir(dir);
    }
    return sound;
}

static size_t build_screen_frame(uint8_t *plain, size_t cap) {
    static uint8_t i420[SCREEN_W * SCREEN_H * 3u / 2u];
    static uint8_t vp8[CALL_VIDEO_MAX_FRAME_BYTES];
    CallVideoEnc *enc = NULL;
    size_t y_bytes = (size_t)SCREEN_W * SCREEN_H;
    size_t len = 0;
    bool is_key = false;
    memset(i420, 90, sizeof(i420));
    CHECK(call_video_enc_create(SCREEN_W, SCREEN_H, &enc) == ERR_OK);
    CHECK(call_video_enc_encode_i420(enc, i420, i420 + y_bytes, i420 + y_bytes + y_bytes / 4u, (int)SCREEN_W,
                                     (int)(SCREEN_W / 2u), true, vp8, sizeof(vp8), &len, &is_key) == ERR_OK);
    call_video_enc_destroy(&enc);
    CHECK(len > 0 && CALL_MEDIA_VIDEO_HDR_BYTES + len <= cap);
    memset(plain, 0, CALL_MEDIA_VIDEO_HDR_BYTES);
    plain[0] = (uint8_t)CALL_MEDIA_VIDEO_FRAG;
    plain[8] = 1u;
    plain[12] = 1u;
    plain[13] = (uint8_t)(SCREEN_W >> 8u);
    plain[14] = (uint8_t)(SCREEN_W & 0xFFu);
    plain[16] = (uint8_t)SCREEN_H;
    plain[17] = 1u;
    memcpy(&plain[CALL_MEDIA_VIDEO_HDR_BYTES], vp8, len);
    return CALL_MEDIA_VIDEO_HDR_BYTES + len;
}

static void send_screen_as(Client *client, uint16_t relay_port) {
    AppHuddle *h = &client->state->huddle;
    uint8_t plain[MEDIA_CRYPTO_MAX_PAYLOAD];
    uint8_t wire[CALL_UDP_MAX_DATAGRAM] = {CALL_UDP_RELAY_MAGIC};
    size_t sealed = 0;
    size_t len = build_screen_frame(plain, sizeof(plain));
    memcpy(&wire[1], h->relay_token, PROTO_RELAY_TOKEN_BYTES);
    CHECK(huddle_media_seal(h->media, MEDIA_FLAG_VIDEO | MEDIA_FLAG_SCREEN, bytes_make(plain, len),
                            &wire[CALL_UDP_RELAY_HDR_BYTES], sizeof(wire) - CALL_UDP_RELAY_HDR_BYTES,
                            &sealed) == ERR_OK);
    int fd = plat_socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(relay_port)};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(plat_sendto(fd, wire, CALL_UDP_RELAY_HDR_BYTES, (const struct sockaddr *)&to, (socklen_t)sizeof(to)) > 0);
    CHECK(plat_sendto(fd, wire, CALL_UDP_RELAY_HDR_BYTES + sealed, (const struct sockaddr *)&to,
                      (socklen_t)sizeof(to)) > 0);
    plat_socket_close(fd);
}

static void run_both(Client *alice, Client *bob, uint32_t ms) {
    for (Uint64 end = SDL_GetTicks() + ms; SDL_GetTicks() < end; SDL_Delay(5)) {
        client_drain(alice);
        client_drain(bob);
    }
}

static void check_sound_and_recording(Client *alice, Client *bob) {
    app_huddle_toggle_current(alice->state);
    CHECK(wait_until(alice, bob, alice_is_alone));
    app_huddle_toggle_current(bob->state);
    app_huddle_toggle_mute(bob->state);
    CHECK(wait_until(alice, bob, both_running));
    CHECK(wait_until(alice, bob, bob_hears_alice));
    CHECK(alice->state->huddle.active_speaker_id == 0u);

    app_huddle_toggle_recording(bob->state);
    CHECK(wait_until(alice, bob, alice_sees_recording));
    run_both(alice, bob, 1200u);
    app_huddle_toggle_recording(bob->state);
    CHECK(!bob->state->huddle.any_recording);
    CHECK(recorded_sound_bytes(bob) > 20000u);
}

static void write_whisper(const char *dir, const char *body) {
    char path[160];
    snprintf(path, sizeof(path), "%s/whisper-cli", dir);
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        fprintf(file, "#!/bin/sh\n%s\n", body);
        fclose(file);
    }
    CHECK(chmod(path, 0700) == 0);
}

static void speak_as_alice(Client *alice, Client *bob) {
    run_both(alice, bob, 1200u);
    app_huddle_toggle_mute(alice->state);
}

static void check_captions(Client *alice, Client *bob, const char *dir) {
    AppHuddle *h = &bob->state->huddle;
    char model[160];
    snprintf(model, sizeof(model), "%s/model.bin", dir);
    write_whisper(dir, "cat >/dev/null; echo ' Ship it.'");
    CHECK(dir_upsert_user(&bob->state->dir, alice->state->self_user_id, str_from_cstr("alice"),
                          PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(h->caption_engine == NULL && h->caption_status == APP_CAPTIONS_IDLE);
    app_huddle_toggle_captions(bob->state);
    CHECK(h->caption_status == APP_CAPTIONS_NO_MODEL);
    app_captions_set_model(bob->state, model);
    CHECK(h->caption_status == APP_CAPTIONS_NO_MODEL && h->caption_engine == NULL);
    FILE *file = fopen(model, "wb");
    CHECK(file != NULL && fclose(file) == 0);
    app_captions_set_model(bob->state, model);
    CHECK(h->caption_status == APP_CAPTIONS_LISTENING);
    speak_as_alice(alice, bob);
    CHECK(wait_until(alice, bob, bob_reads_alice));

    write_whisper(dir, "exit 3");
    app_huddle_toggle_mute(alice->state);
    speak_as_alice(alice, bob);
    CHECK(wait_until(alice, bob, bob_captions_failed));
    app_huddle_toggle_mute(alice->state);
    app_huddle_toggle_captions(bob->state);
    CHECK(h->caption_engine == NULL && h->captions.count == 0 && h->caption_status == APP_CAPTIONS_IDLE);
    app_huddle_toggle_captions(bob->state);
    CHECK(h->caption_status == APP_CAPTIONS_LISTENING);
}

static void check_shared_screen(Client *alice, Client *bob, uint16_t relay_port) {
    app_huddle_sync_flags(alice->state, (uint8_t)PROTO_HUDDLE_SCREEN);
    call_engine_stop(alice->state->huddle.engine);
    alice->state->huddle.is_media_running = false;
    send_screen_as(alice, relay_port);
    CHECK(wait_until(alice, bob, bob_sees_screen));
    CHECK(bob->state->huddle.sharing_user_id == alice->state->self_user_id);
}

static void check_leaving_and_refusal(Client *alice, Client *bob) {
    app_huddle_leave(bob->state);
    CHECK(bob->state->huddle.caption_engine == NULL);
    CHECK(bob->state->huddle.engine == NULL && bob->state->huddle.media == NULL);
    CHECK(app_huddle_video(bob->state, alice->state->self_user_id) == NULL);
    CHECK(wait_until(alice, bob, bob_left));

    app_huddle_toggle_current(bob->state);
    CHECK(bob->state->huddle.is_joined);
    (void)app_huddle_on_server_error(bob->state, ERR_LIMIT_REACHED);
    CHECK(!bob->state->huddle.is_joined);
}

int main(void) {
    LiveHub lh = {.dir = "/tmp/clack-huddle-XXXXXX"};
    char mic_path[160];
    char search_path[192];
    Client alice = {0};
    Client bob = {0};
    CHECK(crypto_init() == ERR_OK);
    CHECK(mkdtemp(lh.dir) != NULL);
    snprintf(mic_path, sizeof(mic_path), "%s/mic.raw", lh.dir);
    write_pulsing_tone(mic_path);
    snprintf(search_path, sizeof(search_path), "%s:/usr/bin:/bin", lh.dir);
    CHECK(setenv("PATH", search_path, 1) == 0);
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "disk");
    SDL_SetHint(SDL_HINT_AUDIO_DISK_INPUT_FILE, mic_path);
    SDL_SetHint(SDL_HINT_AUDIO_DISK_OUTPUT_FILE, "/dev/null");
    CHECK(SDL_Init(SDL_INIT_AUDIO));
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);

    hub_open(&lh);
    client_open(&alice, &lh, "alice", renderer);
    client_open(&bob, &lh, "bob", renderer);
    CHECK(wait_until(&alice, &bob, both_online));
    check_sound_and_recording(&alice, &bob);
    check_captions(&alice, &bob, lh.dir);
    check_shared_screen(&alice, &bob, hub_udp_port(lh.hub));
    check_leaving_and_refusal(&alice, &bob);
    client_close(&alice);
    client_close(&bob);
    hub_close(&lh);
    remove_tree(lh.dir);
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("huddle_calls");
}

#include "ui/os_notify.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__) || defined(__linux__)
#include <spawn.h>
#include <sys/wait.h>
#define OS_NOTIFY_HAS_SPAWN 1
extern char **environ;
#endif

#if defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#include <objc/message.h>
#include <objc/runtime.h>
#endif

#include "core/log.h"

#define OS_NOTIFY_MAX_CHILDREN   4
#define OS_NOTIFY_TITLE_BYTES    96u
#define OS_NOTIFY_BODY_BYTES     240u
#define OS_NOTIFY_MIN_GAP_MS     1000u
#define OS_NOTIFY_SOUND_RATE     48000
#define OS_NOTIFY_SOUND_SAMPLES  (OS_NOTIFY_SOUND_RATE / 4)  // 250 ms.

struct OsNotify {
    SDL_Window *window;
    SDL_Tray *tray;
    SDL_TrayEntry *dnd_entry;
    SDL_AudioStream *sound;
    bool has_audio;
    OsNotifyAction pending_action;
    OsNotifyWakeFn wake_fn;
    void *wake_userdata;
    uint64_t last_banner_ms;
    uint32_t badge;
#ifdef OS_NOTIFY_HAS_SPAWN
    pid_t children[OS_NOTIFY_MAX_CHILDREN];
#endif
};

// ===========================================================================
// Text cleanup
// ===========================================================================

// Copies printable UTF-8, at most cap-1 bytes on a character boundary. A
// leading '-' becomes U+2010 so the helper never reads it as an option.
static void os_notify_clean(StrSlice in, char *out, size_t cap) {
    size_t n = 0;
    if (in.len > 0 && in.ptr[0] == '-' && cap > 4) {
        memcpy(out, "\xE2\x80\x90", 3);
        n = 3;
        in = str_make(in.ptr + 1, in.len - 1);
    }
    size_t limit = utf8_is_valid(in.ptr, in.len) ? utf8_floor_boundary(in.ptr, in.len, cap - 1u - n) : 0;
    for (size_t i = 0; i < limit && n + 1 < cap; i++) {
        unsigned char c = (unsigned char)in.ptr[i];
        if (c == '\n' || c == '\t') {
            out[n++] = ' ';
        } else if (c >= 0x20u && c != 0x7Fu) {
            out[n++] = (char)c;
        }
    }
    out[n] = '\0';
}

// ===========================================================================
// Helper processes
// ===========================================================================

#ifdef OS_NOTIFY_HAS_SPAWN
static void os_notify_reap(OsNotify *n) {
    for (int i = 0; i < OS_NOTIFY_MAX_CHILDREN; i++) {
        if (n->children[i] > 0 && waitpid(n->children[i], NULL, WNOHANG) != 0) {
            n->children[i] = 0;  // Exited (or already reaped).
        }
    }
}

static void os_notify_spawn(OsNotify *n, char *const argv[]) {
    os_notify_reap(n);
    int slot = -1;
    for (int i = 0; i < OS_NOTIFY_MAX_CHILDREN && slot < 0; i++) {
        if (n->children[i] == 0) {
            slot = i;
        }
    }
    if (slot < 0) {
        return;  // Helpers still running: drop this banner rather than pile up.
    }
    pid_t pid = 0;
    if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) == 0) {
        n->children[slot] = pid;
    }
}
#endif

static void os_notify_show_banner(OsNotify *n, const char *title, const char *body) {
#if defined(__APPLE__)
    // The script reads its text from argv: nothing typed by anyone is ever
    // parsed as AppleScript.
    char *argv[] = {"osascript", "-e", "on run argv", "-e",
                    "display notification (item 2 of argv) with title (item 1 of argv)", "-e", "end run",
                    (char *)title, (char *)body, NULL};
    os_notify_spawn(n, argv);
#elif defined(__linux__)
    char *argv[] = {"notify-send", "--app-name=Clack", "--", (char *)title, (char *)body, NULL};
    os_notify_spawn(n, argv);
#else
    (void)n;
    (void)title;
    (void)body;
#endif
}

void os_notify_banner(OsNotify *notify, StrSlice title, StrSlice body) {
    if (notify == NULL) {
        return;
    }
    uint64_t now = SDL_GetTicks();
    if (notify->last_banner_ms != 0 && now - notify->last_banner_ms < OS_NOTIFY_MIN_GAP_MS) {
        return;
    }
    notify->last_banner_ms = now;
    char clean_title[OS_NOTIFY_TITLE_BYTES];
    char clean_body[OS_NOTIFY_BODY_BYTES];
    os_notify_clean(title, clean_title, sizeof(clean_title));
    os_notify_clean(body, clean_body, sizeof(clean_body));
    if (clean_title[0] == '\0') {
        snprintf(clean_title, sizeof(clean_title), "Clack");
    }
    os_notify_show_banner(notify, clean_title, clean_body);
}

// ===========================================================================
// Sound
// ===========================================================================

// Two short sine tones with a soft attack and decay: a quiet "ding-dong".
static void os_notify_fill_chime(float *samples, int count) {
    const float two_pi = 6.28318530718f;
    int half = count / 2;
    for (int i = 0; i < count; i++) {
        bool is_second = i >= half;
        int local = is_second ? i - half : i;
        float t = (float)local / (float)OS_NOTIFY_SOUND_RATE;
        float freq = is_second ? 659.25f : 880.0f;
        float attack = fminf(1.0f, (float)local / 240.0f);
        float decay = expf(-t * 14.0f);
        samples[i] = 0.18f * attack * decay * sinf(two_pi * freq * t);
    }
}

void os_notify_sound(OsNotify *notify) {
    if (notify == NULL) {
        return;
    }
    if (notify->sound == NULL) {
        if (!notify->has_audio) {
            notify->has_audio = SDL_InitSubSystem(SDL_INIT_AUDIO);
        }
        SDL_AudioSpec spec = {.format = SDL_AUDIO_F32, .channels = 1, .freq = OS_NOTIFY_SOUND_RATE};
        notify->sound = notify->has_audio
                            ? SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL)
                            : NULL;
        if (notify->sound == NULL) {
            return;
        }
        SDL_ResumeAudioStreamDevice(notify->sound);
    }
    if (SDL_GetAudioStreamQueued(notify->sound) > 0) {
        return;  // Still chiming.
    }
    static float chime[OS_NOTIFY_SOUND_SAMPLES];
    static bool is_filled = false;
    if (!is_filled) {
        os_notify_fill_chime(chime, OS_NOTIFY_SOUND_SAMPLES);
        is_filled = true;
    }
    SDL_PutAudioStreamData(notify->sound, chime, (int)sizeof(chime));
}

// ===========================================================================
// Badge, attention, tray
// ===========================================================================

#if defined(__APPLE__)
typedef id (*OsMsgId)(id, SEL);
typedef id (*OsMsgClassId)(Class, SEL);
typedef id (*OsMsgIdStr)(id, SEL, const char *);
typedef void (*OsMsgVoidId)(id, SEL, id);

// [[NSApp dockTile] setBadgeLabel:label] through the Objective-C runtime.
static void os_notify_dock_badge(const char *label) {
    Class app_class = objc_getClass("NSApplication");
    Class str_class = objc_getClass("NSString");
    if (app_class == NULL || str_class == NULL) {
        return;
    }
    id app = ((OsMsgClassId)objc_msgSend)(app_class, sel_registerName("sharedApplication"));
    id tile = (app != NULL) ? ((OsMsgId)objc_msgSend)(app, sel_registerName("dockTile")) : NULL;
    if (tile == NULL) {
        return;
    }
    id text = NULL;
    if (label != NULL) {
        id raw = ((OsMsgClassId)objc_msgSend)(str_class, sel_registerName("alloc"));
        text = ((OsMsgIdStr)objc_msgSend)(raw, sel_registerName("initWithUTF8String:"), label);
    }
    ((OsMsgVoidId)objc_msgSend)(tile, sel_registerName("setBadgeLabel:"), text);
    if (text != NULL) {
        ((OsMsgId)objc_msgSend)(text, sel_registerName("release"));
    }
}
#endif

void os_notify_set_badge(OsNotify *notify, uint32_t count) {
    if (notify == NULL || notify->badge == count) {
        return;
    }
    notify->badge = count;
    char label[16];
    snprintf(label, sizeof(label), "%u", (unsigned)((count > 999u) ? 999u : count));
#if defined(__APPLE__)
    os_notify_dock_badge((count > 0) ? label : NULL);
#endif
    if (notify->tray != NULL) {
        char tip[48];
        snprintf(tip, sizeof(tip), (count > 0) ? "Clack: %s unread" : "Clack", label);
        SDL_SetTrayTooltip(notify->tray, tip);
    }
}

void os_notify_attention(OsNotify *notify) {
    if (notify != NULL && notify->window != NULL) {
        SDL_FlashWindow(notify->window, SDL_FLASH_UNTIL_FOCUSED);
    }
}

// Tray callbacks run on the main thread; they only record the action and
// wake the event loop, which applies it in workspaces_tick().
static void os_notify_post(OsNotify *notify, OsNotifyAction action) {
    notify->pending_action = action;
    if (notify->wake_fn != NULL) {
        notify->wake_fn(notify->wake_userdata);
    }
}

static void SDLCALL os_notify_tray_show(void *userdata, SDL_TrayEntry *entry) {
    (void)entry;
    os_notify_post(userdata, OS_NOTIFY_ACTION_SHOW);
}

static void SDLCALL os_notify_tray_dnd(void *userdata, SDL_TrayEntry *entry) {
    (void)entry;
    os_notify_post(userdata, OS_NOTIFY_ACTION_TOGGLE_DND);
}

static void SDLCALL os_notify_tray_quit(void *userdata, SDL_TrayEntry *entry) {
    (void)entry;
    os_notify_post(userdata, OS_NOTIFY_ACTION_QUIT);
}

// A 16x16 rounded "C" tile, drawn here so no image file is needed.
static SDL_Surface *os_notify_tray_icon(void) {
    SDL_Surface *icon = SDL_CreateSurface(16, 16, SDL_PIXELFORMAT_RGBA32);
    if (icon == NULL) {
        return NULL;
    }
    for (int y = 0; y < 16; y++) {
        uint8_t *row = (uint8_t *)icon->pixels + (size_t)y * (size_t)icon->pitch;
        for (int x = 0; x < 16; x++) {
            float dx = (float)x - 7.5f;
            float dy = (float)y - 7.5f;
            float r = sqrtf(dx * dx + dy * dy);
            bool is_ring = r > 3.5f && r < 6.5f && !(dx > 2.0f && fabsf(dy) < 2.5f);
            uint8_t *px = row + (size_t)x * 4u;
            px[0] = 0x5B;
            px[1] = 0x8D;
            px[2] = 0xEF;
            px[3] = is_ring ? 0xFF : 0x00;
        }
    }
    return icon;
}

static void os_notify_create_tray(OsNotify *n) {
    SDL_Surface *icon = os_notify_tray_icon();
    n->tray = SDL_CreateTray(icon, "Clack");
    SDL_DestroySurface(icon);
    if (n->tray == NULL) {
        return;  // No tray on this desktop.
    }
    SDL_TrayMenu *menu = SDL_CreateTrayMenu(n->tray);
    if (menu == NULL) {
        return;
    }
    SDL_TrayEntry *show = SDL_InsertTrayEntryAt(menu, -1, "Show Clack", SDL_TRAYENTRY_BUTTON);
    n->dnd_entry = SDL_InsertTrayEntryAt(menu, -1, "Do Not Disturb (1 hour)", SDL_TRAYENTRY_CHECKBOX);
    SDL_InsertTrayEntryAt(menu, -1, NULL, SDL_TRAYENTRY_BUTTON);  // Separator.
    SDL_TrayEntry *quit = SDL_InsertTrayEntryAt(menu, -1, "Quit Clack", SDL_TRAYENTRY_BUTTON);
    SDL_SetTrayEntryCallback(show, os_notify_tray_show, n);
    SDL_SetTrayEntryCallback(n->dnd_entry, os_notify_tray_dnd, n);
    SDL_SetTrayEntryCallback(quit, os_notify_tray_quit, n);
}

void os_notify_set_dnd(OsNotify *notify, bool is_dnd) {
    if (notify != NULL && notify->dnd_entry != NULL) {
        SDL_SetTrayEntryChecked(notify->dnd_entry, is_dnd);
    }
}

OsNotifyAction os_notify_poll(OsNotify *notify) {
    if (notify == NULL) {
        return OS_NOTIFY_ACTION_NONE;
    }
#ifdef OS_NOTIFY_HAS_SPAWN
    os_notify_reap(notify);
#endif
    OsNotifyAction action = notify->pending_action;
    notify->pending_action = OS_NOTIFY_ACTION_NONE;
    return action;
}

int64_t os_notify_system_idle_ms(void) {
#if defined(__APPLE__)
    double seconds = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGAnyInputEventType);
    if (!(seconds >= 0.0) || seconds > 1.0e9) {
        return -1;
    }
    return (int64_t)(seconds * 1000.0);
#else
    return -1;
#endif
}

ErrCode os_notify_create(SDL_Window *window, OsNotifyWakeFn wake_fn, void *wake_userdata, OsNotify **out) {
    if (out == NULL) {
        return ERR_INVALID_ARG;
    }
    OsNotify *n = calloc(1, sizeof(OsNotify));
    if (n == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    n->window = window;
    n->wake_fn = wake_fn;
    n->wake_userdata = wake_userdata;
    os_notify_create_tray(n);
    *out = n;
    return ERR_OK;
}

void os_notify_destroy(OsNotify **notify) {
    if (notify == NULL || *notify == NULL) {
        return;
    }
    OsNotify *n = *notify;
#if defined(__APPLE__)
    if (n->badge > 0) {
        os_notify_dock_badge(NULL);
    }
#endif
    if (n->tray != NULL) {
        SDL_DestroyTray(n->tray);
    }
    if (n->sound != NULL) {
        SDL_DestroyAudioStream(n->sound);
    }
    if (n->has_audio) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
#ifdef OS_NOTIFY_HAS_SPAWN
    os_notify_reap(n);
#endif
    free(n);
    *notify = NULL;
}

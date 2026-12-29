#include "ui/platform/os_notify.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#elif defined(_WIN32)
#include <windows.h>
#include <shobjidl.h>
#endif

#include "core/log.h"
#include "platform/plat_idle.h"
#include "platform/plat_proc.h"
#include "platform/plat_toast.h"
#include "ui/model/personal/notify_rules.h"

#define OS_NOTIFY_MAX_CHILDREN   4
#define OS_NOTIFY_MIN_GAP_MS     1000u
#define OS_NOTIFY_SOUND_RATE     48000
#define OS_NOTIFY_SOUND_SAMPLES  (OS_NOTIFY_SOUND_RATE / 4)

struct OsNotify {
    SDL_Window *window;
    SDL_Tray *tray;
    SDL_TrayEntry *dnd_entry;
    SDL_AudioStream *sound;
    bool has_audio;
    OsNotifyAction pending_action;
    OsNotifyTarget clicked_target;
    bool has_clicked_target;
    OsNotifyWakeFn wake_fn;
    void *wake_userdata;
    uint64_t last_banner_ms;
    uint32_t badge;
    PlatChild children[OS_NOTIFY_MAX_CHILDREN];
#if defined(_WIN32)
    PlatToast *toast;
    HICON badge_icon;
#endif
};

static void os_notify_reap(OsNotify *n) {
    for (int i = 0; i < OS_NOTIFY_MAX_CHILDREN; i++) {
        (void)plat_child_reap(&n->children[i]);
    }
}

#if !defined(_WIN32)
static void os_notify_spawn(OsNotify *n, const char *const argv[]) {
    os_notify_reap(n);
    for (int i = 0; i < OS_NOTIFY_MAX_CHILDREN; i++) {
        if (n->children[i].pid == 0) {
            (void)plat_spawn(argv, &n->children[i]);
            return;
        }
    }
}
#endif

#if defined(_WIN32)
static HICON os_notify_win_make_badge_icon(uint32_t count) {
    if (count == 0) {
        return NULL;
    }
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = 16;
    bi.bV5Height = -16;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;
    void *bits = NULL;
    HDC hdc = GetDC(NULL);
    HBITMAP color_bmp = CreateDIBSection(hdc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (color_bmp == NULL || bits == NULL) {
        return NULL;
    }
    uint32_t *px = (uint32_t *)bits;
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            float dx = (float)x - 7.5f;
            float dy = (float)y - 7.5f;
            float r = sqrtf(dx * dx + dy * dy);
            px[y * 16 + x] = (r <= 7.0f) ? 0xFFE03E3Eu : 0x00000000u;
        }
    }
    HBITMAP mask_bmp = CreateBitmap(16, 16, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = mask_bmp;
    ii.hbmColor = color_bmp;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color_bmp);
    DeleteObject(mask_bmp);
    return icon;
}

static void os_notify_win_taskbar_badge(OsNotify *n, uint32_t count) {
    SDL_PropertiesID props = (n->window != NULL) ? SDL_GetWindowProperties(n->window) : 0;
    HWND hwnd = (HWND)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    if (hwnd == NULL) {
        return;
    }
    ITaskbarList3 *tb = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&tb);
    if (FAILED(hr) || tb == NULL) {
        return;
    }
    if (n->badge_icon != NULL) {
        DestroyIcon(n->badge_icon);
        n->badge_icon = NULL;
    }
    n->badge_icon = os_notify_win_make_badge_icon(count);
    wchar_t desc[32];
    if (count > 0) {
        swprintf(desc, 32, L"%u unread", (unsigned)((count > 999u) ? 999u : count));
    } else {
        desc[0] = L'\0';
    }
    tb->lpVtbl->SetOverlayIcon(tb, hwnd, n->badge_icon, desc);
    tb->lpVtbl->Release(tb);
}

static void os_notify_win_toast_clicked(void *userdata, PlatToastTarget target) {
    OsNotifyTarget clicked = {.channel_id = target.channel_id, .message_id = target.message_id};
    os_notify_on_target_clicked(userdata, clicked);
}
#endif

static void os_notify_show_banner(OsNotify *n, const char *title, const char *body, OsNotifyTarget target) {
#if defined(__APPLE__)
    (void)target;
    const char *argv[] = {"osascript", "-e", "on run argv", "-e",
                          "display notification (item 2 of argv) with title (item 1 of argv)", "-e", "end run",
                          title, body, NULL};
    os_notify_spawn(n, argv);
#elif defined(_WIN32)
    if (n->toast != NULL) {
        PlatToastTarget toast_target = {.channel_id = target.channel_id, .message_id = target.message_id};
        (void)plat_toast_show(n->toast, title, body, toast_target);
    }
#else
    (void)target;
    const char *argv[] = {"notify-send", "--app-name=Clack", "--", title, body, NULL};
    os_notify_spawn(n, argv);
#endif
}

void os_notify_banner_for(OsNotify *notify, StrSlice title, StrSlice body, OsNotifyTarget target) {
    if (notify == NULL) {
        return;
    }
    uint64_t now = SDL_GetTicks();
    if (notify->last_banner_ms != 0 && now - notify->last_banner_ms < OS_NOTIFY_MIN_GAP_MS) {
        return;
    }
    notify->last_banner_ms = now;
    char clean_title[NOTIFY_BANNER_TITLE_BYTES];
    char clean_body[NOTIFY_BANNER_BODY_BYTES];
    notify_clean_banner_text(title, clean_title, sizeof(clean_title));
    notify_clean_banner_text(body, clean_body, sizeof(clean_body));
    if (clean_title[0] == '\0') {
        snprintf(clean_title, sizeof(clean_title), "Clack");
    }
    os_notify_show_banner(notify, clean_title, clean_body, target);
}

void os_notify_on_target_clicked(OsNotify *notify, OsNotifyTarget target) {
    if (notify == NULL || target.channel_id == 0) {
        return;
    }
    notify->clicked_target = target;
    notify->has_clicked_target = true;
    notify->pending_action = OS_NOTIFY_ACTION_OPEN_TARGET;
    if (notify->wake_fn != NULL) {
        notify->wake_fn(notify->wake_userdata);
    }
}

bool os_notify_take_target(OsNotify *notify, OsNotifyTarget *out_target) {
    if (notify == NULL || !notify->has_clicked_target) {
        return false;
    }
    if (out_target != NULL) {
        *out_target = notify->clicked_target;
    }
    notify->has_clicked_target = false;
    notify->clicked_target = (OsNotifyTarget){0};
    return true;
}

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
        return;
    }
    static float chime[OS_NOTIFY_SOUND_SAMPLES];
    static bool is_filled = false;
    if (!is_filled) {
        os_notify_fill_chime(chime, OS_NOTIFY_SOUND_SAMPLES);
        is_filled = true;
    }
    SDL_PutAudioStreamData(notify->sound, chime, (int)sizeof(chime));
}

#if defined(__APPLE__)
typedef id (*OsMsgId)(id, SEL);
typedef id (*OsMsgClassId)(Class, SEL);
typedef id (*OsMsgIdStr)(id, SEL, const char *);
typedef void (*OsMsgVoidId)(id, SEL, id);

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
#elif defined(_WIN32)
    os_notify_win_taskbar_badge(notify, count);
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
        return;
    }
    SDL_TrayMenu *menu = SDL_CreateTrayMenu(n->tray);
    if (menu == NULL) {
        return;
    }
    SDL_TrayEntry *show = SDL_InsertTrayEntryAt(menu, -1, "Show Clack", SDL_TRAYENTRY_BUTTON);
    n->dnd_entry = SDL_InsertTrayEntryAt(menu, -1, "Do Not Disturb (1 hour)", SDL_TRAYENTRY_CHECKBOX);
    SDL_InsertTrayEntryAt(menu, -1, NULL, SDL_TRAYENTRY_BUTTON);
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
    os_notify_reap(notify);
    OsNotifyAction action = notify->pending_action;
    notify->pending_action = OS_NOTIFY_ACTION_NONE;
    return action;
}

int64_t os_notify_system_idle_ms(void) {
    return plat_idle_ms();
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
#if defined(_WIN32)
    if (plat_toast_create(os_notify_win_toast_clicked, n, &n->toast) != ERR_OK) {
        LOG_WARN("message banners are off; the taskbar and the sound still work");
    }
#endif
    plat_idle_start();
    *out = n;
    return ERR_OK;
}

void os_notify_destroy(OsNotify **notify) {
    if (notify == NULL || *notify == NULL) {
        return;
    }
    OsNotify *n = *notify;
    plat_idle_stop();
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
#if defined(_WIN32)
    plat_toast_destroy(&n->toast);
    if (n->badge_icon != NULL) {
        DestroyIcon(n->badge_icon);
        n->badge_icon = NULL;
    }
#endif
    os_notify_reap(n);
    free(n);
    *notify = NULL;
}

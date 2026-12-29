#include "platform/plat_toast_win.c"

#include "test_util.h"

typedef struct {
    uint32_t count;
    PlatToastTarget last;
} ClickLog;

static void log_click(void *userdata, PlatToastTarget target) {
    ClickLog *log = userdata;
    log->count++;
    log->last = target;
}

static void pump_messages(void) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        DispatchMessageW(&msg);
    }
}

static DWORD WINAPI invoke_from_thread(LPVOID userdata) {
    ToastHandler *handler = userdata;
    handler->lpVtbl->Invoke(handler, NULL, NULL);
    handler->lpVtbl->Release(handler);
    return 0;
}

static void test_click_reaches_owner_thread(void) {
    ClickLog log = {0};
    PlatToast toast = {.click_fn = log_click, .userdata = &log};
    CHECK(toast_create_window(&toast) == ERR_OK);
    PlatToastTarget target = {.channel_id = UINT64_MAX, .message_id = 0x8000000000000001ull};
    ToastHandler *handler = toast_handler_create(toast.window, target);
    CHECK(handler != NULL);
    if (handler == NULL) {
        return;
    }
    handler->lpVtbl->AddRef(handler);
    HANDLE thread = CreateThread(NULL, 0, invoke_from_thread, handler, 0, NULL);
    CHECK(thread != NULL);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    CHECK(log.count == 0);
    pump_messages();
    CHECK(log.count == 1);
    CHECK(log.last.channel_id == target.channel_id && log.last.message_id == target.message_id);

    DestroyWindow(toast.window);
    CHECK(handler->lpVtbl->Invoke(handler, NULL, NULL) == S_OK);
    pump_messages();
    CHECK(log.count == 1);
    CHECK(handler->lpVtbl->Release(handler) == 0);
}

static void test_handler_interfaces(void) {
    ToastHandler *handler = toast_handler_create(NULL, (PlatToastTarget){0});
    CHECK(handler != NULL);
    if (handler == NULL) {
        return;
    }
    void *out = NULL;
    CHECK(handler->lpVtbl->QueryInterface(handler, &IID_IAgileObject, &out) == S_OK && out == handler);
    CHECK(handler->lpVtbl->Release(handler) == 1);
    CHECK(handler->lpVtbl->QueryInterface(handler, &IID_IInspectable, &out) == E_NOINTERFACE && out == NULL);
    CHECK(handler->lpVtbl->Release(handler) == 0);
}

static void test_show(void) {
    ClickLog log = {0};
    PlatToast *toast = NULL;
    CHECK(plat_toast_create(NULL, NULL, &toast) == ERR_INVALID_ARG);
    ErrCode err = plat_toast_create(log_click, &log, &toast);
    wchar_t name[16];
    DWORD bytes = sizeof(name);
    CHECK(RegGetValueW(HKEY_CURRENT_USER, TOAST_APP_KEY, L"DisplayName", RRF_RT_REG_SZ, NULL, name, &bytes) ==
              ERROR_SUCCESS && wcscmp(name, L"Clack") == 0);
    if (err != ERR_OK) {
        CHECK(err == ERR_UNAVAILABLE && toast == NULL);
        fprintf(stderr, "  SKIP: this Windows session has no notification service\n");
        return;
    }
    ToastXmlDocument *document = NULL;
    CHECK(SUCCEEDED(toast_load_document(L"<toast><visual/></toast>", &document)) && document != NULL);
    if (document != NULL) {
        document->lpVtbl->Release(document);
    }
    for (uint32_t i = 0; i < TOAST_MAX_LIVE + 2u; i++) {
        PlatToastTarget target = {.channel_id = 1, .message_id = i};
        err = plat_toast_show(toast, "Clack <test>", "caf\xC3\xA9 & \xF0\x9F\x8E\x89", target);
        CHECK(err == ERR_OK || err == ERR_UNAVAILABLE);
    }
    fprintf(stderr, "  last toast: %s\n", err_str(err));
    plat_toast_destroy(&toast);
    CHECK(toast == NULL);
    plat_toast_destroy(&toast);
}

int main(void) {
    RUN_TEST(test_handler_interfaces);
    RUN_TEST(test_click_reaches_owner_thread);
    RUN_TEST(test_show);
    return test_finish("toast_win");
}

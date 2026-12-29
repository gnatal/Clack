#define INITGUID
#define COBJMACROS

#include "platform/plat_toast.h"

#include <windows.h>
#include <objidl.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.data.xml.dom.h>
#include <windows.ui.notifications.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "core/log.h"

#define TOAST_APP_ID       L"Clack.Client"
#define TOAST_APP_KEY      L"Software\\Classes\\AppUserModelId\\" TOAST_APP_ID
#define TOAST_ICON_FILE    L"clack.png"
#define TOAST_WINDOW_CLASS L"ClackToastClicks"
#define TOAST_CLICK_MSG    (WM_APP + 1u)
#define TOAST_MAX_LIVE     20u
#define TOAST_PATH_CHARS   1024u

typedef __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument ToastXmlDocument;
typedef __x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO ToastXmlDocumentIO;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotification ToastNotification;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory ToastFactory;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationHistory ToastHistory;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics ToastManager;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics2 ToastManager2;
typedef __x_ABI_CWindows_CUI_CNotifications_CIToastNotifier ToastNotifier;
typedef __FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectable ToastHandler;
typedef __FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectableVtbl ToastHandlerVtbl;

_Static_assert(sizeof(WPARAM) == sizeof(uint64_t) && sizeof(LPARAM) == sizeof(uint64_t),
               "a click carries two 64-bit ids in one window message");

struct PlatToast {
    PlatToastClickFn click_fn;
    void *userdata;
    HWND window;
    bool is_ro_initialized;
    ToastManager *manager;
    ToastNotifier *notifier;
    ToastFactory *factory;
    ToastNotification *live[TOAST_MAX_LIVE];
    uint32_t next_live;
};

typedef struct {
    ToastHandler base;
    LONG refs;
    HWND window;
    PlatToastTarget target;
} ToastClickHandler;

static HRESULT STDMETHODCALLTYPE toast_handler_query(ToastHandler *self, REFIID iid, void **out) {
    if (out == NULL) {
        return E_POINTER;
    }
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IAgileObject) &&
        !IsEqualIID(iid, &IID___FITypedEventHandler_2_Windows__CUI__CNotifications__CToastNotification_IInspectable)) {
        return E_NOINTERFACE;
    }
    self->lpVtbl->AddRef(self);
    *out = self;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE toast_handler_add_ref(ToastHandler *self) {
    ToastClickHandler *handler = (ToastClickHandler *)self;
    return (ULONG)InterlockedIncrement(&handler->refs);
}

static ULONG STDMETHODCALLTYPE toast_handler_release(ToastHandler *self) {
    ToastClickHandler *handler = (ToastClickHandler *)self;
    LONG refs = InterlockedDecrement(&handler->refs);
    if (refs == 0) {
        free(handler);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE toast_handler_invoke(ToastHandler *self, ToastNotification *sender,
                                                      IInspectable *args) {
    (void)sender;
    (void)args;
    const ToastClickHandler *handler = (const ToastClickHandler *)self;
    (void)PostMessageW(handler->window, TOAST_CLICK_MSG, (WPARAM)handler->target.channel_id,
                       (LPARAM)handler->target.message_id);
    return S_OK;
}

static ToastHandlerVtbl g_toast_handler_vtbl = {
    .QueryInterface = toast_handler_query,
    .AddRef = toast_handler_add_ref,
    .Release = toast_handler_release,
    .Invoke = toast_handler_invoke,
};

static ToastHandler *toast_handler_create(HWND window, PlatToastTarget target) {
    ToastClickHandler *handler = calloc(1, sizeof(*handler));
    if (handler == NULL) {
        return NULL;
    }
    handler->base.lpVtbl = &g_toast_handler_vtbl;
    handler->refs = 1;
    handler->window = window;
    handler->target = target;
    return &handler->base;
}

static LRESULT CALLBACK toast_window_proc(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg != TOAST_CLICK_MSG) {
        return DefWindowProcW(window, msg, wparam, lparam);
    }
    const PlatToast *toast = (const PlatToast *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (toast != NULL) {
        PlatToastTarget target = {.channel_id = (uint64_t)wparam, .message_id = (uint64_t)lparam};
        toast->click_fn(toast->userdata, target);
    }
    return 0;
}

static ErrCode toast_create_window(PlatToast *toast) {
    WNDCLASSEXW window_class = {0};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = toast_window_proc;
    window_class.hInstance = GetModuleHandleW(NULL);
    window_class.lpszClassName = TOAST_WINDOW_CLASS;
    if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return ERR_IO;
    }
    toast->window = CreateWindowExW(0, TOAST_WINDOW_CLASS, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                                    window_class.hInstance, NULL);
    if (toast->window == NULL) {
        return ERR_IO;
    }
    SetWindowLongPtrW(toast->window, GWLP_USERDATA, (LONG_PTR)toast);
    return ERR_OK;
}

static bool toast_reg_set(const wchar_t *name, const wchar_t *value) {
    DWORD bytes = (DWORD)((wcslen(value) + 1u) * sizeof(wchar_t));
    return RegSetKeyValueW(HKEY_CURRENT_USER, TOAST_APP_KEY, name, REG_SZ, value, bytes) == ERROR_SUCCESS;
}

static bool toast_icon_path(wchar_t *out, size_t cap) {
    DWORD len = GetModuleFileNameW(NULL, out, (DWORD)cap);
    if (len == 0 || len >= cap) {
        return false;
    }
    wchar_t *slash = wcsrchr(out, L'\\');
    if (slash == NULL) {
        return false;
    }
    size_t dir_len = (size_t)(slash - out) + 1u;
    size_t name_chars = sizeof(TOAST_ICON_FILE) / sizeof(wchar_t);
    if (name_chars > cap - dir_len) {
        return false;
    }
    memcpy(&out[dir_len], TOAST_ICON_FILE, sizeof(TOAST_ICON_FILE));
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

static ErrCode toast_register_app(void) {
    if (!toast_reg_set(L"DisplayName", L"Clack")) {
        return ERR_IO;
    }
    wchar_t icon[TOAST_PATH_CHARS];
    if (toast_icon_path(icon, TOAST_PATH_CHARS)) {
        (void)toast_reg_set(L"IconUri", icon);
    }
    return ERR_OK;
}

static HRESULT toast_string(const wchar_t *text, HSTRING *out) {
    return WindowsCreateString(text, (UINT32)wcslen(text), out);
}

static HRESULT toast_get_factory(const wchar_t *class_name, REFIID iid, void **out) {
    HSTRING name = NULL;
    HRESULT hr = toast_string(class_name, &name);
    if (SUCCEEDED(hr)) {
        hr = RoGetActivationFactory(name, iid, out);
    }
    WindowsDeleteString(name);
    return hr;
}

static HRESULT toast_connect(PlatToast *toast) {
    HSTRING app_id = NULL;
    HRESULT hr = toast_get_factory(L"Windows.UI.Notifications.ToastNotificationManager",
                                   &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics,
                                   (void **)&toast->manager);
    if (SUCCEEDED(hr)) {
        hr = toast_get_factory(L"Windows.UI.Notifications.ToastNotification",
                               &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationFactory,
                               (void **)&toast->factory);
    }
    if (SUCCEEDED(hr)) {
        hr = toast_string(TOAST_APP_ID, &app_id);
    }
    if (SUCCEEDED(hr)) {
        hr = toast->manager->lpVtbl->CreateToastNotifierWithId(toast->manager, app_id, &toast->notifier);
    }
    WindowsDeleteString(app_id);
    return hr;
}

ErrCode plat_toast_create(PlatToastClickFn click_fn, void *userdata, PlatToast **out_toast) {
    if (click_fn == NULL || out_toast == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_toast = NULL;
    PlatToast *toast = calloc(1, sizeof(*toast));
    if (toast == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    toast->click_fn = click_fn;
    toast->userdata = userdata;
    toast->is_ro_initialized = SUCCEEDED(RoInitialize(RO_INIT_SINGLETHREADED));
    ErrCode err = toast_register_app();
    if (err == ERR_OK) {
        err = toast_create_window(toast);
    }
    if (err == ERR_OK) {
        HRESULT hr = toast_connect(toast);
        if (FAILED(hr)) {
            LOG_WARN("Windows notifications are unavailable (0x%08lx)", (unsigned long)hr);
            err = ERR_UNAVAILABLE;
        }
    }
    if (err != ERR_OK) {
        plat_toast_destroy(&toast);
        return err;
    }
    *out_toast = toast;
    return ERR_OK;
}

static void toast_clear_history(PlatToast *toast) {
    ToastManager2 *manager = NULL;
    ToastHistory *history = NULL;
    HSTRING app_id = NULL;
    HRESULT hr = toast->manager->lpVtbl->QueryInterface(
        toast->manager, &IID___x_ABI_CWindows_CUI_CNotifications_CIToastNotificationManagerStatics2,
        (void **)&manager);
    if (SUCCEEDED(hr)) {
        hr = manager->lpVtbl->get_History(manager, &history);
    }
    if (SUCCEEDED(hr)) {
        hr = toast_string(TOAST_APP_ID, &app_id);
    }
    if (SUCCEEDED(hr)) {
        (void)history->lpVtbl->ClearWithId(history, app_id);
    }
    WindowsDeleteString(app_id);
    if (history != NULL) {
        history->lpVtbl->Release(history);
    }
    if (manager != NULL) {
        manager->lpVtbl->Release(manager);
    }
}

void plat_toast_destroy(PlatToast **toast) {
    if (toast == NULL || *toast == NULL) {
        return;
    }
    PlatToast *t = *toast;
    if (t->notifier != NULL) {
        toast_clear_history(t);
        t->notifier->lpVtbl->Release(t->notifier);
    }
    for (uint32_t i = 0; i < TOAST_MAX_LIVE; i++) {
        if (t->live[i] != NULL) {
            t->live[i]->lpVtbl->Release(t->live[i]);
        }
    }
    if (t->factory != NULL) {
        t->factory->lpVtbl->Release(t->factory);
    }
    if (t->manager != NULL) {
        t->manager->lpVtbl->Release(t->manager);
    }
    if (t->window != NULL) {
        DestroyWindow(t->window);
    }
    if (t->is_ro_initialized) {
        RoUninitialize();
    }
    free(t);
    *toast = NULL;
}

static HRESULT toast_load_document(const wchar_t *xml, ToastXmlDocument **out) {
    HSTRING class_name = NULL;
    HSTRING text = NULL;
    IInspectable *instance = NULL;
    ToastXmlDocumentIO *loader = NULL;
    HRESULT hr = toast_string(L"Windows.Data.Xml.Dom.XmlDocument", &class_name);
    if (SUCCEEDED(hr)) {
        hr = RoActivateInstance(class_name, &instance);
    }
    if (SUCCEEDED(hr)) {
        hr = instance->lpVtbl->QueryInterface(instance, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocumentIO,
                                              (void **)&loader);
    }
    if (SUCCEEDED(hr)) {
        hr = toast_string(xml, &text);
    }
    if (SUCCEEDED(hr)) {
        hr = loader->lpVtbl->LoadXml(loader, text);
    }
    if (SUCCEEDED(hr)) {
        hr = instance->lpVtbl->QueryInterface(instance, &IID___x_ABI_CWindows_CData_CXml_CDom_CIXmlDocument,
                                              (void **)out);
    }
    if (loader != NULL) {
        loader->lpVtbl->Release(loader);
    }
    if (instance != NULL) {
        instance->lpVtbl->Release(instance);
    }
    WindowsDeleteString(text);
    WindowsDeleteString(class_name);
    return hr;
}

static HRESULT toast_watch_clicks(const PlatToast *toast, ToastNotification *notification, PlatToastTarget target) {
    ToastHandler *handler = toast_handler_create(toast->window, target);
    if (handler == NULL) {
        return E_OUTOFMEMORY;
    }
    EventRegistrationToken token = {0};
    HRESULT hr = notification->lpVtbl->add_Activated(notification, handler, &token);
    handler->lpVtbl->Release(handler);
    return hr;
}

static void toast_keep(PlatToast *toast, ToastNotification *notification) {
    ToastNotification **slot = &toast->live[toast->next_live];
    if (*slot != NULL) {
        (*slot)->lpVtbl->Release(*slot);
    }
    *slot = notification;
    toast->next_live = (toast->next_live + 1u) % TOAST_MAX_LIVE;
}

ErrCode plat_toast_show(PlatToast *toast, const char *title, const char *body, PlatToastTarget target) {
    if (toast == NULL) {
        return ERR_INVALID_ARG;
    }
    char xml[PLAT_TOAST_XML_BYTES];
    wchar_t wide[PLAT_TOAST_XML_BYTES];
    ErrCode err = plat_toast_xml(title, body, xml, sizeof(xml));
    if (err != ERR_OK) {
        return err;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, xml, -1, wide, (int)PLAT_TOAST_XML_BYTES) <= 0) {
        return ERR_INVALID_UTF8;
    }
    ToastXmlDocument *document = NULL;
    ToastNotification *notification = NULL;
    HRESULT hr = toast_load_document(wide, &document);
    if (SUCCEEDED(hr)) {
        hr = toast->factory->lpVtbl->CreateToastNotification(toast->factory, document, &notification);
    }
    if (SUCCEEDED(hr)) {
        hr = toast_watch_clicks(toast, notification, target);
    }
    if (SUCCEEDED(hr)) {
        hr = toast->notifier->lpVtbl->Show(toast->notifier, notification);
    }
    if (document != NULL) {
        document->lpVtbl->Release(document);
    }
    if (FAILED(hr)) {
        if (notification != NULL) {
            notification->lpVtbl->Release(notification);
        }
        LOG_WARN("could not show a Windows notification (0x%08lx)", (unsigned long)hr);
        return ERR_UNAVAILABLE;
    }
    toast_keep(toast, notification);
    return ERR_OK;
}

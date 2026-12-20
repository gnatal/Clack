#include "platform/plat_a11y.h"

#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <oleacc.h>
#include <oleauto.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <uiautomation.h>
#include <windows.h>

typedef HRESULT(WINAPI *UiaHostProviderFromHwndFn)(HWND, IRawElementProviderSimple **);
typedef LRESULT(WINAPI *UiaReturnRawElementProviderFn)(HWND, WPARAM, LPARAM, IRawElementProviderSimple *);
typedef HRESULT(WINAPI *UiaRaiseAutomationEventFn)(IRawElementProviderSimple *, EVENTID);
typedef HRESULT(WINAPI *UiaRaiseStructureChangedEventFn)(IRawElementProviderSimple *, enum StructureChangeType,
                                                          int *, int);
typedef BOOL(WINAPI *UiaClientsAreListeningFn)(void);
typedef HRESULT(WINAPI *UiaRaiseNotificationEventFn)(IRawElementProviderSimple *, int, int, BSTR, BSTR);

typedef struct {
    bool tried;
    bool loaded;
    HMODULE dll;
    UiaHostProviderFromHwndFn host_from_hwnd;
    UiaReturnRawElementProviderFn return_provider;
    UiaRaiseAutomationEventFn raise_event;
    UiaRaiseStructureChangedEventFn raise_structure;
    UiaClientsAreListeningFn clients_listening;
    UiaRaiseNotificationEventFn raise_notification;
} UiaApi;

typedef struct ClackUiaRoot ClackUiaRoot;
typedef struct ClackUiaNode ClackUiaNode;

struct ClackUiaNode {
    IRawElementProviderSimple simple;
    IRawElementProviderFragment fragment;
    IInvokeProvider invoke;
    volatile LONG ref_count;
    ClackUiaRoot *root;
    size_t index;
    PlatA11yRole role;
    wchar_t *label;
    float x;
    float y;
    float w;
    float h;
    bool is_focused;
};

struct ClackUiaRoot {
    IRawElementProviderSimple simple;
    IRawElementProviderFragment fragment;
    IRawElementProviderFragmentRoot frag_root;
    volatile LONG ref_count;
    HWND hwnd;
    WNDPROC prev_proc;
    ClackUiaNode **nodes;
    size_t count;
};

static UiaApi g_uia = {0};
static ClackUiaRoot *g_root = NULL;
static atomic_long g_pending_press = -1;

static bool uia_load(void) {
    if (g_uia.tried) {
        return g_uia.loaded;
    }
    g_uia.tried = true;
    g_uia.dll = LoadLibraryExW(L"uiautomationcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (g_uia.dll == NULL) {
        return false;
    }
    FARPROC p_host = GetProcAddress(g_uia.dll, "UiaHostProviderFromHwnd");
    FARPROC p_ret = GetProcAddress(g_uia.dll, "UiaReturnRawElementProvider");
    FARPROC p_evt = GetProcAddress(g_uia.dll, "UiaRaiseAutomationEvent");
    FARPROC p_struct = GetProcAddress(g_uia.dll, "UiaRaiseStructureChangedEvent");
    FARPROC p_listen = GetProcAddress(g_uia.dll, "UiaClientsAreListening");
    FARPROC p_notif = GetProcAddress(g_uia.dll, "UiaRaiseNotificationEvent");
    if (p_host == NULL || p_ret == NULL || p_evt == NULL) {
        FreeLibrary(g_uia.dll);
        g_uia.dll = NULL;
        return false;
    }
    memcpy(&g_uia.host_from_hwnd, &p_host, sizeof(p_host));
    memcpy(&g_uia.return_provider, &p_ret, sizeof(p_ret));
    memcpy(&g_uia.raise_event, &p_evt, sizeof(p_evt));
    if (p_struct != NULL) {
        memcpy(&g_uia.raise_structure, &p_struct, sizeof(p_struct));
    }
    if (p_listen != NULL) {
        memcpy(&g_uia.clients_listening, &p_listen, sizeof(p_listen));
    }
    if (p_notif != NULL) {
        memcpy(&g_uia.raise_notification, &p_notif, sizeof(p_notif));
    }
    g_uia.loaded = true;
    return true;
}

static wchar_t *uia_utf8_to_wide(const char *utf8) {
    const char *src = (utf8 != NULL) ? utf8 : "";
    int needed = MultiByteToWideChar(CP_UTF8, 0, src, -1, NULL, 0);
    if (needed <= 0) {
        return NULL;
    }
    wchar_t *out = calloc((size_t)needed, sizeof(wchar_t));
    if (out == NULL) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, src, -1, out, needed) <= 0) {
        free(out);
        return NULL;
    }
    return out;
}

static long uia_control_type(PlatA11yRole role) {
    switch (role) {
    case PLAT_A11Y_BUTTON:      return UIA_ButtonControlTypeId;
    case PLAT_A11Y_TAB:         return UIA_TabItemControlTypeId;
    case PLAT_A11Y_TEXT_FIELD:  return UIA_EditControlTypeId;
    case PLAT_A11Y_STATIC_TEXT: return UIA_TextControlTypeId;
    }
    return UIA_CustomControlTypeId;
}

static ClackUiaNode *node_from_simple(IRawElementProviderSimple *p) {
    return (ClackUiaNode *)((char *)p - offsetof(ClackUiaNode, simple));
}

static ClackUiaNode *node_from_fragment(IRawElementProviderFragment *p) {
    return (ClackUiaNode *)((char *)p - offsetof(ClackUiaNode, fragment));
}

static ClackUiaNode *node_from_invoke(IInvokeProvider *p) {
    return (ClackUiaNode *)((char *)p - offsetof(ClackUiaNode, invoke));
}

static ClackUiaRoot *root_from_simple(IRawElementProviderSimple *p) {
    return (ClackUiaRoot *)((char *)p - offsetof(ClackUiaRoot, simple));
}

static ClackUiaRoot *root_from_fragment(IRawElementProviderFragment *p) {
    return (ClackUiaRoot *)((char *)p - offsetof(ClackUiaRoot, fragment));
}

static ClackUiaRoot *root_from_frag_root(IRawElementProviderFragmentRoot *p) {
    return (ClackUiaRoot *)((char *)p - offsetof(ClackUiaRoot, frag_root));
}

static ULONG STDMETHODCALLTYPE node_add_ref(ClackUiaNode *n) {
    return (ULONG)InterlockedIncrement(&n->ref_count);
}

static ULONG STDMETHODCALLTYPE node_release(ClackUiaNode *n) {
    ULONG ref = (ULONG)InterlockedDecrement(&n->ref_count);
    if (ref == 0) {
        free(n->label);
        free(n);
    }
    return ref;
}

static HRESULT node_qi(ClackUiaNode *n, REFIID riid, void **out) {
    if (out == NULL) {
        return E_POINTER;
    }
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRawElementProviderSimple)) {
        *out = &n->simple;
        node_add_ref(n);
        return S_OK;
    }
    if (IsEqualIID(riid, &IID_IRawElementProviderFragment)) {
        *out = &n->fragment;
        node_add_ref(n);
        return S_OK;
    }
    if (IsEqualIID(riid, &IID_IInvokeProvider) && n->role != PLAT_A11Y_STATIC_TEXT) {
        *out = &n->invoke;
        node_add_ref(n);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE ns_qi(IRawElementProviderSimple *p, REFIID r, void **o) {
    return node_qi(node_from_simple(p), r, o);
}
static ULONG STDMETHODCALLTYPE ns_add(IRawElementProviderSimple *p) { return node_add_ref(node_from_simple(p)); }
static ULONG STDMETHODCALLTYPE ns_rel(IRawElementProviderSimple *p) { return node_release(node_from_simple(p)); }

static HRESULT STDMETHODCALLTYPE ns_opts(IRawElementProviderSimple *p, enum ProviderOptions *opts) {
    (void)p;
    *opts = ProviderOptions_ServerSideProvider;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ns_pattern(IRawElementProviderSimple *p, PATTERNID id, IUnknown **out) {
    ClackUiaNode *n = node_from_simple(p);
    *out = NULL;
    if (id == UIA_InvokePatternId && n->role != PLAT_A11Y_STATIC_TEXT) {
        *out = (IUnknown *)&n->invoke;
        node_add_ref(n);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ns_prop(IRawElementProviderSimple *p, PROPERTYID id, VARIANT *out) {
    ClackUiaNode *n = node_from_simple(p);
    VariantInit(out);
    if (id == UIA_NamePropertyId) {
        out->vt = VT_BSTR;
        out->bstrVal = SysAllocString((n->label != NULL) ? n->label : L"");
    } else if (id == UIA_ControlTypePropertyId) {
        out->vt = VT_I4;
        out->lVal = uia_control_type(n->role);
    } else if (id == UIA_IsKeyboardFocusablePropertyId) {
        out->vt = VT_BOOL;
        out->boolVal = (n->role != PLAT_A11Y_STATIC_TEXT) ? VARIANT_TRUE : VARIANT_FALSE;
    } else if (id == UIA_HasKeyboardFocusPropertyId) {
        out->vt = VT_BOOL;
        out->boolVal = n->is_focused ? VARIANT_TRUE : VARIANT_FALSE;
    } else if (id == UIA_IsEnabledPropertyId) {
        out->vt = VT_BOOL;
        out->boolVal = VARIANT_TRUE;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ns_host(IRawElementProviderSimple *p, IRawElementProviderSimple **out) {
    (void)p;
    *out = NULL;
    return S_OK;
}

static IRawElementProviderSimpleVtbl g_node_simple_vtbl = {
    ns_qi, ns_add, ns_rel, ns_opts, ns_pattern, ns_prop, ns_host,
};

static HRESULT STDMETHODCALLTYPE nf_qi(IRawElementProviderFragment *p, REFIID r, void **o) {
    return node_qi(node_from_fragment(p), r, o);
}
static ULONG STDMETHODCALLTYPE nf_add(IRawElementProviderFragment *p) { return node_add_ref(node_from_fragment(p)); }
static ULONG STDMETHODCALLTYPE nf_rel(IRawElementProviderFragment *p) { return node_release(node_from_fragment(p)); }

static HRESULT STDMETHODCALLTYPE nf_nav(IRawElementProviderFragment *p, enum NavigateDirection dir,
                                        IRawElementProviderFragment **out) {
    ClackUiaNode *n = node_from_fragment(p);
    *out = NULL;
    if (n->root == NULL) {
        return S_OK;
    }
    if (dir == NavigateDirection_Parent) {
        *out = &n->root->fragment;
        IRawElementProviderFragment_AddRef(*out);
    } else if (dir == NavigateDirection_NextSibling && n->index + 1u < n->root->count) {
        *out = &n->root->nodes[n->index + 1u]->fragment;
        IRawElementProviderFragment_AddRef(*out);
    } else if (dir == NavigateDirection_PreviousSibling && n->index > 0) {
        *out = &n->root->nodes[n->index - 1u]->fragment;
        IRawElementProviderFragment_AddRef(*out);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE nf_rtid(IRawElementProviderFragment *p, SAFEARRAY **out) {
    ClackUiaNode *n = node_from_fragment(p);
    SAFEARRAY *sa = SafeArrayCreateVector(VT_I4, 0, 2);
    if (sa == NULL) {
        *out = NULL;
        return E_OUTOFMEMORY;
    }
    int ids[2] = {UiaAppendRuntimeId, (int)(n->index + 1u)};
    for (LONG i = 0; i < 2; i++) {
        SafeArrayPutElement(sa, &i, &ids[i]);
    }
    *out = sa;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE nf_rect(IRawElementProviderFragment *p, struct UiaRect *out) {
    ClackUiaNode *n = node_from_fragment(p);
    POINT pt = {(LONG)n->x, (LONG)n->y};
    if (n->root != NULL && n->root->hwnd != NULL) {
        ClientToScreen(n->root->hwnd, &pt);
    }
    out->left = (double)pt.x;
    out->top = (double)pt.y;
    out->width = (double)n->w;
    out->height = (double)n->h;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE nf_roots(IRawElementProviderFragment *p, SAFEARRAY **out) {
    (void)p;
    *out = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE nf_set_focus(IRawElementProviderFragment *p) {
    (void)p;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE nf_get_root(IRawElementProviderFragment *p, IRawElementProviderFragmentRoot **out) {
    ClackUiaNode *n = node_from_fragment(p);
    if (n->root == NULL) {
        *out = NULL;
        return S_OK;
    }
    *out = &n->root->frag_root;
    IRawElementProviderFragmentRoot_AddRef(*out);
    return S_OK;
}

static IRawElementProviderFragmentVtbl g_node_frag_vtbl = {
    nf_qi, nf_add, nf_rel, nf_nav, nf_rtid, nf_rect, nf_roots, nf_set_focus, nf_get_root,
};

static HRESULT STDMETHODCALLTYPE ni_qi(IInvokeProvider *p, REFIID r, void **o) {
    return node_qi(node_from_invoke(p), r, o);
}
static ULONG STDMETHODCALLTYPE ni_add(IInvokeProvider *p) { return node_add_ref(node_from_invoke(p)); }
static ULONG STDMETHODCALLTYPE ni_rel(IInvokeProvider *p) { return node_release(node_from_invoke(p)); }

static HRESULT STDMETHODCALLTYPE ni_invoke(IInvokeProvider *p) {
    ClackUiaNode *n = node_from_invoke(p);
    atomic_store(&g_pending_press, (long)n->index);
    if (n->root != NULL && n->root->hwnd != NULL) {
        PostMessageW(n->root->hwnd, WM_NULL, 0, 0);
    }
    return S_OK;
}

static IInvokeProviderVtbl g_node_invoke_vtbl = {
    ni_qi, ni_add, ni_rel, ni_invoke,
};

static ULONG root_add_ref(ClackUiaRoot *r) { return (ULONG)InterlockedIncrement(&r->ref_count); }

static void root_clear_nodes(ClackUiaRoot *r) {
    for (size_t i = 0; i < r->count; i++) {
        r->nodes[i]->root = NULL;
        node_release(r->nodes[i]);
    }
    free(r->nodes);
    r->nodes = NULL;
    r->count = 0;
}

static ULONG root_release(ClackUiaRoot *r) {
    ULONG ref = (ULONG)InterlockedDecrement(&r->ref_count);
    if (ref == 0) {
        root_clear_nodes(r);
        free(r);
    }
    return ref;
}

static HRESULT root_qi(ClackUiaRoot *r, REFIID riid, void **out) {
    if (out == NULL) {
        return E_POINTER;
    }
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRawElementProviderSimple)) {
        *out = &r->simple;
        root_add_ref(r);
        return S_OK;
    }
    if (IsEqualIID(riid, &IID_IRawElementProviderFragment)) {
        *out = &r->fragment;
        root_add_ref(r);
        return S_OK;
    }
    if (IsEqualIID(riid, &IID_IRawElementProviderFragmentRoot)) {
        *out = &r->frag_root;
        root_add_ref(r);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE rs_qi(IRawElementProviderSimple *p, REFIID r, void **o) {
    return root_qi(root_from_simple(p), r, o);
}
static ULONG STDMETHODCALLTYPE rs_add(IRawElementProviderSimple *p) { return root_add_ref(root_from_simple(p)); }
static ULONG STDMETHODCALLTYPE rs_rel(IRawElementProviderSimple *p) { return root_release(root_from_simple(p)); }

static HRESULT STDMETHODCALLTYPE rs_opts(IRawElementProviderSimple *p, enum ProviderOptions *opts) {
    (void)p;
    *opts = ProviderOptions_ServerSideProvider;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rs_pattern(IRawElementProviderSimple *p, PATTERNID id, IUnknown **out) {
    (void)p;
    (void)id;
    *out = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rs_prop(IRawElementProviderSimple *p, PROPERTYID id, VARIANT *out) {
    (void)p;
    VariantInit(out);
    if (id == UIA_ControlTypePropertyId) {
        out->vt = VT_I4;
        out->lVal = UIA_WindowControlTypeId;
    } else if (id == UIA_NamePropertyId) {
        out->vt = VT_BSTR;
        out->bstrVal = SysAllocString(L"Clack");
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rs_host(IRawElementProviderSimple *p, IRawElementProviderSimple **out) {
    ClackUiaRoot *r = root_from_simple(p);
    if (r->hwnd == NULL || g_uia.host_from_hwnd == NULL) {
        *out = NULL;
        return S_OK;
    }
    return g_uia.host_from_hwnd(r->hwnd, out);
}

static IRawElementProviderSimpleVtbl g_root_simple_vtbl = {
    rs_qi, rs_add, rs_rel, rs_opts, rs_pattern, rs_prop, rs_host,
};

static HRESULT STDMETHODCALLTYPE rf_qi(IRawElementProviderFragment *p, REFIID r, void **o) {
    return root_qi(root_from_fragment(p), r, o);
}
static ULONG STDMETHODCALLTYPE rf_add(IRawElementProviderFragment *p) { return root_add_ref(root_from_fragment(p)); }
static ULONG STDMETHODCALLTYPE rf_rel(IRawElementProviderFragment *p) { return root_release(root_from_fragment(p)); }

static HRESULT STDMETHODCALLTYPE rf_nav(IRawElementProviderFragment *p, enum NavigateDirection dir,
                                        IRawElementProviderFragment **out) {
    ClackUiaRoot *r = root_from_fragment(p);
    *out = NULL;
    if (r->count == 0) {
        return S_OK;
    }
    if (dir == NavigateDirection_FirstChild) {
        *out = &r->nodes[0]->fragment;
        IRawElementProviderFragment_AddRef(*out);
    } else if (dir == NavigateDirection_LastChild) {
        *out = &r->nodes[r->count - 1u]->fragment;
        IRawElementProviderFragment_AddRef(*out);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rf_rtid(IRawElementProviderFragment *p, SAFEARRAY **out) {
    (void)p;
    *out = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rf_rect(IRawElementProviderFragment *p, struct UiaRect *out) {
    ClackUiaRoot *r = root_from_fragment(p);
    RECT rc = {0};
    if (r->hwnd != NULL) {
        GetWindowRect(r->hwnd, &rc);
    }
    out->left = (double)rc.left;
    out->top = (double)rc.top;
    out->width = (double)(rc.right - rc.left);
    out->height = (double)(rc.bottom - rc.top);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rf_roots(IRawElementProviderFragment *p, SAFEARRAY **out) {
    (void)p;
    *out = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rf_set_focus(IRawElementProviderFragment *p) {
    (void)p;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rf_get_root(IRawElementProviderFragment *p, IRawElementProviderFragmentRoot **out) {
    ClackUiaRoot *r = root_from_fragment(p);
    *out = &r->frag_root;
    root_add_ref(r);
    return S_OK;
}

static IRawElementProviderFragmentVtbl g_root_frag_vtbl = {
    rf_qi, rf_add, rf_rel, rf_nav, rf_rtid, rf_rect, rf_roots, rf_set_focus, rf_get_root,
};

static HRESULT STDMETHODCALLTYPE rr_qi(IRawElementProviderFragmentRoot *p, REFIID r, void **o) {
    return root_qi(root_from_frag_root(p), r, o);
}
static ULONG STDMETHODCALLTYPE rr_add(IRawElementProviderFragmentRoot *p) {
    return root_add_ref(root_from_frag_root(p));
}
static ULONG STDMETHODCALLTYPE rr_rel(IRawElementProviderFragmentRoot *p) {
    return root_release(root_from_frag_root(p));
}

static HRESULT STDMETHODCALLTYPE rr_from_point(IRawElementProviderFragmentRoot *p, double x, double y,
                                               IRawElementProviderFragment **out) {
    ClackUiaRoot *r = root_from_frag_root(p);
    *out = NULL;
    POINT pt = {(LONG)x, (LONG)y};
    if (r->hwnd != NULL) {
        ScreenToClient(r->hwnd, &pt);
    }
    for (size_t i = 0; i < r->count; i++) {
        ClackUiaNode *n = r->nodes[i];
        if ((float)pt.x >= n->x && (float)pt.y >= n->y &&
            (float)pt.x < n->x + n->w && (float)pt.y < n->y + n->h) {
            *out = &n->fragment;
            IRawElementProviderFragment_AddRef(*out);
            break;
        }
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rr_get_focus(IRawElementProviderFragmentRoot *p,
                                              IRawElementProviderFragment **out) {
    ClackUiaRoot *r = root_from_frag_root(p);
    *out = NULL;
    for (size_t i = 0; i < r->count; i++) {
        if (r->nodes[i]->is_focused) {
            *out = &r->nodes[i]->fragment;
            IRawElementProviderFragment_AddRef(*out);
            break;
        }
    }
    return S_OK;
}

static IRawElementProviderFragmentRootVtbl g_root_frag_root_vtbl = {
    rr_qi, rr_add, rr_rel, rr_from_point, rr_get_focus,
};

static LRESULT CALLBACK uia_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_GETOBJECT && (LONG)lp == UiaRootObjectId && g_root != NULL && g_root->hwnd == hwnd) {
        return g_uia.return_provider(hwnd, wp, lp, &g_root->simple);
    }
    WNDPROC prev = (g_root != NULL && g_root->hwnd == hwnd) ? g_root->prev_proc : NULL;
    return (prev != NULL) ? CallWindowProcW(prev, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

static ClackUiaRoot *uia_ensure_root(HWND hwnd) {
    if (g_root != NULL && g_root->hwnd == hwnd) {
        return g_root;
    }
    if (g_root != NULL) {
        plat_a11y_detach(g_root->hwnd);
    }
    ClackUiaRoot *r = calloc(1, sizeof(*r));
    if (r == NULL) {
        return NULL;
    }
    r->simple.lpVtbl = &g_root_simple_vtbl;
    r->fragment.lpVtbl = &g_root_frag_vtbl;
    r->frag_root.lpVtbl = &g_root_frag_root_vtbl;
    r->ref_count = 1;
    r->hwnd = hwnd;
    r->prev_proc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)uia_wnd_proc);
    g_root = r;
    return r;
}

bool plat_a11y_is_supported(void) {
    return uia_load();
}

bool plat_a11y_screen_reader_active(void) {
    if (!uia_load()) {
        return false;
    }
    BOOL active = FALSE;
    if (SystemParametersInfoW(SPI_GETSCREENREADER, 0, &active, 0) && active) {
        return true;
    }
    return g_uia.clients_listening != NULL && g_uia.clients_listening() != FALSE;
}

ErrCode plat_a11y_publish(void *native_window, const PlatA11yNode *nodes, size_t count) {
    HWND hwnd = (HWND)native_window;
    if (hwnd == NULL || (nodes == NULL && count > 0)) {
        return ERR_INVALID_ARG;
    }
    if (!uia_load()) {
        return ERR_UNAVAILABLE;
    }
    ClackUiaRoot *r = uia_ensure_root(hwnd);
    if (r == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    bool resized = r->count != count;
    root_clear_nodes(r);
    if (count > 0) {
        r->nodes = calloc(count, sizeof(*r->nodes));
        if (r->nodes == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
    }
    ClackUiaNode *focused = NULL;
    for (size_t i = 0; i < count; i++) {
        ClackUiaNode *n = calloc(1, sizeof(*n));
        if (n == NULL) {
            root_clear_nodes(r);
            return ERR_OUT_OF_MEMORY;
        }
        n->simple.lpVtbl = &g_node_simple_vtbl;
        n->fragment.lpVtbl = &g_node_frag_vtbl;
        n->invoke.lpVtbl = &g_node_invoke_vtbl;
        n->ref_count = 1;
        n->root = r;
        n->index = i;
        n->role = nodes[i].role;
        n->label = uia_utf8_to_wide(nodes[i].label);
        n->x = nodes[i].x;
        n->y = nodes[i].y;
        n->w = nodes[i].w;
        n->h = nodes[i].h;
        n->is_focused = nodes[i].is_focused;
        r->nodes[r->count++] = n;
        if (n->is_focused) {
            focused = n;
        }
    }
    if (focused != NULL) {
        g_uia.raise_event(&focused->simple, UIA_AutomationFocusChangedEventId);
    } else if (resized && g_uia.raise_structure != NULL) {
        g_uia.raise_structure(&r->simple, StructureChangeType_ChildrenBulkAdded, NULL, 0);
    }
    return ERR_OK;
}

bool plat_a11y_take_press(size_t *out_index) {
    long index = atomic_exchange(&g_pending_press, -1);
    if (index < 0 || out_index == NULL) {
        return false;
    }
    *out_index = (size_t)index;
    return true;
}

void plat_a11y_announce(void *native_window, const char *text) {
    HWND hwnd = (HWND)native_window;
    if (hwnd == NULL || text == NULL || text[0] == '\0' || !uia_load() || g_uia.raise_notification == NULL) {
        return;
    }
    ClackUiaRoot *r = uia_ensure_root(hwnd);
    wchar_t *wide = uia_utf8_to_wide(text);
    if (r == NULL || wide == NULL) {
        free(wide);
        return;
    }
    BSTR msg = SysAllocString(wide);
    BSTR activity = SysAllocString(L"clack-announce");
    if (msg != NULL && activity != NULL) {
        g_uia.raise_notification(&r->simple, 4, 2, msg, activity);
    }
    SysFreeString(msg);
    SysFreeString(activity);
    free(wide);
}

void plat_a11y_detach(void *native_window) {
    HWND hwnd = (HWND)native_window;
    if (g_root == NULL || (hwnd != NULL && g_root->hwnd != hwnd)) {
        return;
    }
    if (g_root->hwnd != NULL && g_root->prev_proc != NULL) {
        SetWindowLongPtrW(g_root->hwnd, GWLP_WNDPROC, (LONG_PTR)g_root->prev_proc);
    }
    g_root->hwnd = NULL;
    g_root->prev_proc = NULL;
    root_release(g_root);
    g_root = NULL;
}

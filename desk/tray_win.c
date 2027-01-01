// The icon beside the clock, with its menu, and the notifications, on Windows.
#include "win.h"
#include "orders.h"
#include <shellapi.h>
#include <windowsx.h>

#define QUEUE 16
#define CALLED (WM_APP + 1)
#define WORDS 9

static const int order_of[] = TRAY_MENU;

typedef struct {
    HWND window;
    HICON icon;
    UINT born; // told to all when the taskbar starts again
    bool there, shown, on, marked;
    WCHAR title[128], words[WORDS][128];
    int queue[QUEUE];
    unsigned head, count;
} tray;

// The notifications come from another thread, and hang from the icon.
static SRWLOCK note_mu = SRWLOCK_INIT;
static HWND note_on;

static void push(tray *t, int order) {
    if (t->count < QUEUE) t->queue[(t->head + t->count++) % QUEUE] = order;
}

static NOTIFYICONDATAW about(HWND window) { return (NOTIFYICONDATAW){ .cbSize = sizeof(NOTIFYICONDATAW), .hWnd = window, .uID = 1 }; }

static void put(tray *t, DWORD how) {
    NOTIFYICONDATAW n = about(t->window);
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    n.uCallbackMessage = CALLED;
    n.hIcon = t->icon;
    wcsncpy_s(n.szTip, 128, t->title[0] ? t->title : L"Bleedzer", _TRUNCATE);
    t->there = Shell_NotifyIconW(how, &n) || (how == NIM_ADD && t->there);
    if (how == NIM_ADD && t->there) {
        n.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &n);
    }
}

static const WCHAR *label(const tray *t, int id) {
    switch (id) {
    case TRAY_WINDOW: return t->words[t->shown ? 0 : 1];
    case TRAY_TOGGLE: return t->words[t->on ? 2 : 3];
    case TRAY_NEXT: return t->words[4];
    case TRAY_PREVIOUS: return t->words[5];
    case TRAY_QUIT: return t->words[6];
    case TRAY_LOVE: case TRAY_MUTE: return t->words[7 + id - TRAY_LOVE];
    default: return NULL;
    }
}

static void menu(tray *t, int x, int y) {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    for (size_t i = 0; i < sizeof order_of / sizeof *order_of; i++) {
        const WCHAR *l = label(t, order_of[i]);
        if (l && !*l) continue;
        WCHAR text[256]; // an & would underline what follows it
        size_t n = 0;
        for (; l && *l && n < 254; l++) { if (*l == L'&') text[n++] = L'&'; text[n++] = *l; }
        text[n] = 0;
        AppendMenuW(m, n ? MF_STRING : MF_SEPARATOR, (UINT_PTR)order_of[i], n ? text : NULL);
    }
    // Without these two it would stay open when the person presses elsewhere.
    SetForegroundWindow(t->window);
    int chosen = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : 0), x, y, t->window, NULL);
    PostMessageW(t->window, WM_NULL, 0, 0);
    if (chosen) push(t, chosen);
    DestroyMenu(m);
}

static LRESULT CALLBACK hear(HWND window, UINT what, WPARAM w, LPARAM l) {
    tray *t = (tray *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (t && what == CALLED) {
        switch (LOWORD(l)) {
        case NIN_SELECT: case NIN_KEYSELECT: case NIN_BALLOONUSERCLICK: push(t, TRAY_WINDOW); break;
        case WM_MBUTTONUP: push(t, TRAY_TOGGLE); break;
        case WM_CONTEXTMENU: menu(t, GET_X_LPARAM(w), GET_Y_LPARAM(w)); break;
        }
        return 0;
    }
    if (t && what == t->born) { put(t, NIM_ADD); return 0; }
    return DefWindowProcW(window, what, w, l);
}

void bd_tray_close(uint64_t h) {
    tray *t = (tray *)(uintptr_t)h;
    AcquireSRWLockExclusive(&note_mu);
    note_on = NULL;
    ReleaseSRWLockExclusive(&note_mu);
    if (t->window) {
        NOTIFYICONDATAW n = about(t->window);
        Shell_NotifyIconW(NIM_DELETE, &n);
        DestroyWindow(t->window);
    }
    if (t->icon) DestroyIcon(t->icon);
    free(t);
}

uint64_t bd_tray_open(const uint8_t *address, size_t address_n) {
    (void)address, (void)address_n;
    tray *t = calloc(1, sizeof *t);
    if (!t) return 0;
    t->shown = true;
    HINSTANCE us = GetModuleHandleW(NULL);
    WNDCLASSEXW kind = { .cbSize = sizeof kind, .lpfnWndProc = hear, .hInstance = us, .lpszClassName = L"BleedzerTray" };
    RegisterClassExW(&kind);
    t->icon = bd_icon();
    // Never shown, but not one for messages only: those are not told that the taskbar has started again.
    t->window = CreateWindowExW(WS_EX_TOOLWINDOW, kind.lpszClassName, L"Bleedzer", WS_POPUP, 0, 0, 0, 0, NULL, NULL, us, NULL);
    if (!t->window || !t->icon) { bd_tray_close((uint64_t)(uintptr_t)t); return 0; }
    SetWindowLongPtrW(t->window, GWLP_USERDATA, (LONG_PTR)t);
    t->born = RegisterWindowMessageW(L"TaskbarCreated");
    put(t, NIM_ADD);
    AcquireSRWLockExclusive(&note_mu);
    note_on = t->window;
    ReleaseSRWLockExclusive(&note_mu);
    return (uint64_t)(uintptr_t)t;
}

// The loop of the window serves this one too.
int32_t bd_tray_fd(uint64_t h) { (void)h; return -1; }
int32_t bd_tray_there(uint64_t h) { return ((tray *)(uintptr_t)h)->there; }

// Blood gives its windows no icon.
static BOOL CALLBACK mark(HWND window, LPARAM user) {
    tray *t = (tray *)user;
    if (window == t->window || !IsWindowVisible(window)) return TRUE;
    SendMessageW(window, WM_SETICON, ICON_BIG, (LPARAM)t->icon);
    SendMessageW(window, WM_SETICON, ICON_SMALL, (LPARAM)t->icon);
    t->marked = true;
    return TRUE;
}

void bd_tray_show(uint64_t h, const uint8_t *title, size_t title_n, const uint8_t *words, size_t words_n, int32_t on, int32_t shown) {
    tray *t = (tray *)(uintptr_t)h;
    if (!t->marked) EnumThreadWindows(GetCurrentThreadId(), mark, (LPARAM)t);
    t->on = on != 0, t->shown = shown != 0;
    WCHAR *now = bd_wide(title, title_n), *all = bd_wide(words, words_n), tip[128] = L"";
    if (now) wcsncpy_s(tip, 128, now, _TRUNCATE);
    if (wcscmp(tip, t->title)) { wcscpy_s(t->title, 128, tip); put(t, NIM_MODIFY); }
    const WCHAR *from = all ? all : L"";
    for (int i = 0; i < WORDS; i++) {
        size_t n = wcscspn(from, L"\n");
        wcsncpy_s(t->words[i], 128, from, n < 127 ? n : 127);
        from += n + (from[n] == L'\n');
    }
    free(now), free(all);
}

void bd_tray_volume(uint64_t h, int32_t percent) { (void)h, (void)percent; }

int32_t bd_tray_next(uint64_t h) {
    tray *t = (tray *)(uintptr_t)h;
    if (!t->count) return 0;
    int order = t->queue[t->head];
    t->head = (t->head + 1) % QUEUE;
    t->count--;
    return order;
}

// shortcut: without the cover, which would take a picture turned into an icon; add it if it is missed.
void bd_notify(const uint8_t *address, size_t address_n, const uint8_t *title, size_t title_n, const uint8_t *body, size_t body_n,
               const uint8_t *art, size_t art_n) {
    (void)address, (void)address_n, (void)art, (void)art_n;
    WCHAR *t = bd_wide(title, title_n), *b = bd_wide(body, body_n);
    AcquireSRWLockExclusive(&note_mu);
    if (note_on && t && b) {
        NOTIFYICONDATAW n = about(note_on);
        n.uFlags = NIF_INFO;
        n.dwInfoFlags = NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME;
        wcsncpy_s(n.szInfoTitle, 64, t, _TRUNCATE);
        // Empty, it would show nothing.
        wcsncpy_s(n.szInfo, 256, *b ? b : L" ", _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &n);
    }
    ReleaseSRWLockExclusive(&note_mu);
    free(t), free(b);
}

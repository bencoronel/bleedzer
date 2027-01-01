// The desktop for the desk package on Windows: the bell, the browser, the single instance, the kept session and the
// deezer:// link.
#include "win.h"
#include "icon.h"
#include <objbase.h>
#include <process.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <wincred.h>

WCHAR *bd_wide(const uint8_t *s, size_t n) {
    if (n > 1 << 20 || (n && memchr(s, 0, n))) return NULL;
    int wide = n ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)s, (int)n, NULL, 0) : 0;
    WCHAR *out = n && !wide ? NULL : calloc((size_t)wide + 1, sizeof *out);
    if (out && n) MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, out, wide);
    return out;
}

HICON bd_icon(void) {
    uint8_t px[SIDE * SIDE * 4];
    icon_draw(px);
    HICON icon = NULL;
    BITMAPV5HEADER as = { .bV5Size = sizeof as, .bV5Width = SIDE, .bV5Height = -SIDE, .bV5Planes = 1, .bV5BitCount = 32, .bV5Compression = BI_BITFIELDS,
                          .bV5RedMask = 0xff0000, .bV5GreenMask = 0xff00, .bV5BlueMask = 0xff, .bV5AlphaMask = 0xff000000 };
    uint32_t *to = NULL;
    HBITMAP color = CreateDIBSection(NULL, (BITMAPINFO *)&as, DIB_RGB_COLORS, (void **)&to, NULL, 0), mask = CreateBitmap(SIDE, SIDE, 1, 1, NULL);
    if (color && mask) {
        for (int i = 0; i < SIDE * SIDE; i++) to[i] = (uint32_t)px[4 * i] << 24 | (uint32_t)px[4 * i + 1] << 16 | (uint32_t)px[4 * i + 2] << 8 | px[4 * i + 3];
        icon = CreateIconIndirect(&(ICONINFO){ .fIcon = TRUE, .hbmMask = mask, .hbmColor = color });
    }
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    return icon;
}

// --- The bell. A number, as on Linux: its place here.

#define BELLS 16
static HANDLE bell[BELLS];
static LONG bells;
static DWORD window_thread;

static HANDLE bell_of(int fd) { return fd >= 0 && fd < BELLS ? bell[fd] : NULL; }

int bd_wake_new(void) {
    // The thread of the window makes the first one.
    if (!window_thread) window_thread = GetCurrentThreadId();
    LONG i = InterlockedIncrement(&bells) - 1;
    if (i >= BELLS) return -1;
    bell[i] = CreateEventW(NULL, TRUE, FALSE, NULL);
    return bell[i] ? (int)i : -1;
}

void bd_wake_ring(int fd) {
    if (bell_of(fd)) SetEvent(bell_of(fd));
    // The window's loop only waits for messages: any will do.
    PostThreadMessageW(window_thread, WM_NULL, 0, 0);
}

void bd_wake_clear(int fd) { if (bell_of(fd)) ResetEvent(bell_of(fd)); }

void bd_wake_wait(int fd, int also, int ms) {
    HANDLE on[2];
    DWORD n = 0;
    if (bell_of(fd)) on[n++] = bell_of(fd);
    if (bell_of(also)) on[n++] = bell_of(also);
    if (n) WaitForMultipleObjects(n, on, FALSE, ms < 0 ? INFINITE : (DWORD)ms);
    else Sleep(20);
    bd_wake_clear(fd);
}

// The window hears by itself that the person logs out.
int bd_leave_new(void) { return -1; }
bool bd_leave_asked(int fd) { (void)fd; return false; }
void bd_framed(void) {}

// The language is told as on Linux, unless it is already.
void bd_lean(void) {
    WCHAR name[LOCALE_NAME_MAX_LENGTH];
    if (!GetEnvironmentVariableW(L"LANG", NULL, 0) && GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH)) {
        if (wcschr(name, L'-')) *wcschr(name, L'-') = L'_';
        SetEnvironmentVariableW(L"LANG", name);
    }
}

void bd_errors_to(const uint8_t *path, size_t n) {
    WCHAR *p = bd_wide(path, n);
    if (!p) return;
    HANDLE file = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) SetStdHandle(STD_ERROR_HANDLE, file);
    free(p);
}

static int32_t start(const uint8_t *program, size_t program_n, const uint8_t *arg, size_t arg_n) {
    WCHAR *p = bd_wide(program, program_n), *a = bd_wide(arg, arg_n), *line = NULL;
    int32_t done = -1;
    // A path has no quotes in it, and an argument of ours neither.
    size_t cap = p && a ? wcslen(p) + wcslen(a) + 6 : 0;
    if (cap && !wcschr(a, L'"') && (line = calloc(cap, sizeof *line))) {
        swprintf_s(line, cap, L"\"%ls\" \"%ls\"", p, a);
        STARTUPINFOW how = { .cb = sizeof how };
        PROCESS_INFORMATION it;
        if (CreateProcessW(p, line, NULL, NULL, FALSE, 0, NULL, NULL, &how, &it)) done = 0, CloseHandle(it.hThread), CloseHandle(it.hProcess);
    }
    free(p), free(a), free(line);
    return done;
}

// A program of ours, by its path, or the browser that the person has, whose name is for the others.
int32_t bd_spawn(const uint8_t *program, size_t program_n, const uint8_t *arg, size_t arg_n) {
    if (program_n > 4 && !memcmp(program + program_n - 4, ".exe", 4)) return start(program, program_n, arg, arg_n);
    // Any other thing would be run.
    if (arg_n < 9 || memcmp(arg, "https://", 8)) return -1;
    WCHAR *url = bd_wide(arg, arg_n);
    if (!url) return -1;
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INT_PTR done = (INT_PTR)ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
    if (SUCCEEDED(com)) CoUninitialize();
    free(url);
    return done > 32 ? 0 : -1;
}

// --- The single instance. The first one holds a mutex and listens on a pipe, which only the same person can write to.

#define MESSAGE 4096
#define WAITING 8

typedef struct { uint8_t text[MESSAGE]; int64_t n; } message;
static struct {
    HANDLE pipe, thread, stop;
    int ring; // the bell that tells of a message
    SRWLOCK mu;
    message waiting[WAITING];
    unsigned head, count;
} single;

static WCHAR *pipe_name(const uint8_t *path, size_t n) {
    WCHAR *given = bd_wide(path, n);
    if (!given) return NULL;
    size_t cap = wcslen(given) + 16;
    WCHAR *out = calloc(cap, sizeof *out);
    if (out) wcscpy_s(out, cap, L"\\\\.\\pipe\\"), wcscat_s(out, cap, given);
    free(given);
    return out;
}

// Whether it finished what `o` waits for, within ms and before the end.
static bool settled(HANDLE pipe, OVERLAPPED *o, DWORD ms, DWORD *n) {
    if (WaitForMultipleObjects(2, (HANDLE[]){ o->hEvent, single.stop }, FALSE, ms) != WAIT_OBJECT_0) {
        CancelIoEx(pipe, o);
        GetOverlappedResult(pipe, o, n, TRUE);
        return false;
    }
    return GetOverlappedResult(pipe, o, n, FALSE);
}

static unsigned __stdcall listening(void *none) {
    (void)none;
    OVERLAPPED o = { .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL) };
    while (o.hEvent && WaitForSingleObject(single.stop, 0) != WAIT_OBJECT_0) {
        uint8_t in[MESSAGE + 1];
        DWORD n = 0;
        ResetEvent(o.hEvent);
        bool here = ConnectNamedPipe(single.pipe, &o) || GetLastError() == ERROR_PIPE_CONNECTED
            || (GetLastError() == ERROR_IO_PENDING && settled(single.pipe, &o, INFINITE, &n));
        if (here) {
            ResetEvent(o.hEvent);
            // One message, half a second at most: whoever calls and says nothing must not keep the others out.
            bool got = ReadFile(single.pipe, in, sizeof in, NULL, &o) || GetLastError() == ERROR_IO_PENDING;
            got = got && settled(single.pipe, &o, 500, &n);
            // The first byte is only there because an empty message could not be told from none.
            if (got && n >= 1) {
                AcquireSRWLockExclusive(&single.mu);
                if (single.count < WAITING) {
                    message *m = &single.waiting[(single.head + single.count++) % WAITING];
                    m->n = n - 1;
                    memcpy(m->text, in + 1, n - 1);
                }
                SetEvent(bell_of(single.ring));
                ReleaseSRWLockExclusive(&single.mu);
            }
        } else Sleep(50);
        DisconnectNamedPipe(single.pipe);
    }
    if (o.hEvent) CloseHandle(o.hEvent);
    return 0;
}

// The person a process belongs to. To free.
static TOKEN_USER *owner(DWORD pid) {
    TOKEN_USER *who = NULL;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), token = NULL;
    DWORD n = 0;
    if (process && OpenProcessToken(process, TOKEN_QUERY, &token)) {
        GetTokenInformation(token, TokenUser, NULL, 0, &n);
        who = n ? malloc(n) : NULL;
        if (who && !GetTokenInformation(token, TokenUser, who, n, &n)) free(who), who = NULL;
    }
    if (token) CloseHandle(token);
    if (process) CloseHandle(process);
    return who;
}

static bool same_user(HANDLE pipe) {
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid)) return false;
    TOKEN_USER *them = owner(pid), *us = owner(GetCurrentProcessId());
    bool same = them && us && EqualSid(them->User.Sid, us->User.Sid);
    free(them), free(us);
    // So that its window may come to the front.
    if (same) AllowSetForegroundWindow(pid);
    return same;
}

int32_t bd_single_open(const uint8_t *path, size_t path_n, const uint8_t *text, size_t text_n, int32_t *lock_out) {
    WCHAR *name = text_n <= MESSAGE - 1 ? pipe_name(path, path_n) : NULL;
    if (!name) return -1;
    int32_t is = -1;
    HANDLE pipe = CreateNamedPipeW(name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, MESSAGE + 1, 0, NULL);
    if (pipe != INVALID_HANDLE_VALUE) {
        single.pipe = pipe;
        single.head = single.count = 0;
        single.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
        single.ring = bd_wake_new();
        if (single.stop && single.ring >= 0) single.thread = (HANDLE)_beginthreadex(NULL, 0, listening, NULL, 0, NULL);
        if (single.thread) { *lock_out = 0; is = single.ring; }
        else CloseHandle(pipe);
        free(name);
        return is;
    }
    uint8_t all[MESSAGE];
    all[0] = 1;
    if (text_n) memcpy(all + 1, text, text_n);
    for (int tries = 0; tries < 40; tries++) { // the first one takes them one at a time
        // It may learn who we are, and no more.
        HANDLE to = CreateFileW(name, GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (to != INVALID_HANDLE_VALUE) {
            DWORD n = 0;
            if (same_user(to) && WriteFile(to, all, (DWORD)text_n + 1, &n, NULL) && n == text_n + 1) is = -2;
            // Otherwise what it has not read yet would be lost.
            if (is == -2) FlushFileBuffers(to);
            CloseHandle(to);
            break;
        }
        if (GetLastError() != ERROR_PIPE_BUSY && GetLastError() != ERROR_FILE_NOT_FOUND) break;
        Sleep(50);
    }
    free(name);
    return is;
}

int64_t bd_single_next(int32_t listener, uint8_t *out, size_t cap) {
    int64_t n = -1;
    AcquireSRWLockExclusive(&single.mu);
    if (single.count) {
        message *m = &single.waiting[single.head];
        if ((size_t)m->n <= cap) memcpy(out, m->text, (size_t)m->n), n = m->n;
        SecureZeroMemory(m, sizeof *m); // it may be the session
        single.head = (single.head + 1) % WAITING;
        single.count--;
    }
    if (!single.count) bd_wake_clear(listener);
    ReleaseSRWLockExclusive(&single.mu);
    return n;
}

void bd_single_close(int32_t listener, int32_t lock, const uint8_t *path, size_t path_n) {
    (void)listener, (void)lock, (void)path, (void)path_n;
    SetEvent(single.stop);
    WaitForSingleObject(single.thread, INFINITE);
    CloseHandle(single.thread);
    CloseHandle(single.pipe);
    CloseHandle(single.stop);
    single.thread = NULL;
}

// --- The session, among the credentials of Windows, which keeps them ciphered for the person.

int64_t bd_key_load(const uint8_t *app, size_t app_n, uint8_t *out, size_t cap) {
    WCHAR *name = bd_wide(app, app_n);
    CREDENTIALW *had = NULL;
    int64_t n = -1;
    if (name && CredReadW(name, CRED_TYPE_GENERIC, 0, &had)) {
        if (had->CredentialBlobSize <= cap) memcpy(out, had->CredentialBlob, had->CredentialBlobSize), n = had->CredentialBlobSize;
        CredFree(had);
    }
    free(name);
    return n;
}

int32_t bd_key_save(const uint8_t *app, size_t app_n, const uint8_t *secret, size_t n) {
    WCHAR *name = bd_wide(app, app_n);
    CREDENTIALW it = { .Type = CRED_TYPE_GENERIC, .TargetName = name, .CredentialBlob = (BYTE *)secret, .CredentialBlobSize = (DWORD)n,
                       .Persist = CRED_PERSIST_LOCAL_MACHINE, .UserName = L"Bleedzer" };
    bool kept = name && n <= CRED_MAX_CREDENTIAL_BLOB_SIZE && CredWriteW(&it, 0);
    free(name);
    return kept ? 0 : -1;
}

int32_t bd_key_forget(const uint8_t *app, size_t app_n) {
    WCHAR *name = bd_wide(app, app_n);
    bool gone = name && (CredDeleteW(name, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND);
    free(name);
    return gone ? 0 : -1;
}

// --- deezer://, for the person only: nothing here takes an administrator.

#define LINK L"Software\\Classes\\deezer"
#define COMMAND LINK L"\\shell\\open\\command"
#define NOTES L"Software\\Bleedzer"
#define BEFORE L"deezer-before" // who had it, while it is ours; "" if nobody

// A text value of the registry, "" if there is none. False if it could not be read whole.
static bool reg_read(const WCHAR *key, const WCHAR *value, WCHAR *out, DWORD cap, bool *there) {
    DWORD n = cap * sizeof *out;
    LSTATUS e = RegGetValueW(HKEY_CURRENT_USER, key, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, out, &n);
    if (e) out[0] = 0;
    if (there) *there = !e;
    return !e || e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}

static bool reg_write(const WCHAR *key, const WCHAR *value, const WCHAR *text) {
    return !RegSetKeyValueW(HKEY_CURRENT_USER, key, value, REG_SZ, text, (DWORD)((wcslen(text) + 1) * sizeof *text));
}

static bool ours(WCHAR *out, DWORD cap) {
    WCHAR exe[2048];
    DWORD n = GetModuleFileNameW(NULL, exe, 2048);
    return n && n < 2048 && swprintf_s(out, cap, L"\"%ls\" \"%%1\"", exe) > 0;
}

#define COMMAND_CAP 4096

// Gives it back, unless the person has given it to another meanwhile. 0, or -1.
int32_t bd_link_back(void) {
    WCHAR before[COMMAND_CAP], now[COMMAND_CAP], noted[COMMAND_CAP];
    bool there = false;
    if (!reg_read(NOTES, BEFORE, before, COMMAND_CAP, &there)) return -1;
    if (!there) return 0;
    // What was written then, which is not where we are now if the program has moved.
    if (!reg_read(NOTES, L"deezer-ours", noted, COMMAND_CAP, NULL) || !reg_read(COMMAND, NULL, now, COMMAND_CAP, NULL)) return -1;
    if (now[0] && !wcscmp(now, noted)) {
        LSTATUS e = before[0] ? !reg_write(COMMAND, NULL, before) : RegDeleteTreeW(HKEY_CURRENT_USER, LINK);
        if (e && e != ERROR_FILE_NOT_FOUND) return -1;
    }
    RegDeleteKeyValueW(HKEY_CURRENT_USER, NOTES, L"deezer-ours");
    return RegDeleteKeyValueW(HKEY_CURRENT_USER, NOTES, BEFORE) ? -1 : 0;
}

// Makes us the one that opens it. 0, -1, or -2 if Windows still prefers another.
int32_t bd_link_take(void) {
    WCHAR mine[COMMAND_CAP], before[COMMAND_CAP], now[COMMAND_CAP];
    bool noted = false;
    if (!ours(mine, COMMAND_CAP) || !reg_read(NOTES, BEFORE, now, COMMAND_CAP, &noted) || !reg_read(COMMAND, NULL, before, COMMAND_CAP, NULL)) return -1;
    if (!noted && !reg_write(NOTES, BEFORE, wcscmp(before, mine) ? before : L"")) return -1;
    if (!reg_write(NOTES, L"deezer-ours", mine) || !reg_write(LINK, NULL, L"URL:deezer") || !reg_write(LINK, L"URL Protocol", L"")
        || !reg_write(COMMAND, NULL, mine)) { bd_link_back(); return -1; }
    DWORD n = COMMAND_CAP;
    // An app of the store, or one chosen in the settings, goes before the registry. Wine cannot tell.
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_COMMAND, L"deezer", L"open", now, &n)) && wcscmp(now, mine)) { bd_link_back(); return -2; }
    return 0;
}

// Tries the Windows parts of desk and sound on their own: tools/windows/test.sh. Blood's tests only run on the system they are built on.
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int bd_wake_new(void); void bd_wake_ring(int); void bd_wake_clear(int); void bd_wake_wait(int, int, int);
int32_t bd_spawn(const uint8_t *, size_t, const uint8_t *, size_t);
int32_t bd_single_open(const uint8_t *, size_t, const uint8_t *, size_t, int32_t *); int64_t bd_single_next(int32_t, uint8_t *, size_t);
void bd_single_close(int32_t, int32_t, const uint8_t *, size_t);
int64_t bd_key_load(const uint8_t *, size_t, uint8_t *, size_t); int32_t bd_key_save(const uint8_t *, size_t, const uint8_t *, size_t); int32_t bd_key_forget(const uint8_t *, size_t);
int32_t bd_link_take(void), bd_link_back(void);
uint64_t bd_tray_open(const uint8_t *, size_t); void bd_tray_close(uint64_t); int32_t bd_tray_next(uint64_t), bd_tray_there(uint64_t);
void bd_tray_show(uint64_t, const uint8_t *, size_t, const uint8_t *, size_t, int32_t, int32_t);
void bd_notify(const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t);
uint64_t bd_media_open(const uint8_t *, size_t); void bd_media_close(uint64_t); int32_t bd_media_next(uint64_t, uint64_t *, float *);
void bd_media_show(uint64_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t,
                   const uint8_t *, size_t, int32_t, int32_t, uint64_t, uint64_t, float, int32_t, int32_t);
uint64_t bs_new(const char *, size_t); void bs_begin(uint64_t, uint64_t), bs_append(uint64_t, const uint8_t *, size_t); uint64_t bs_track(uint64_t);
bool bs_push(uint64_t, uint64_t, const uint8_t *, size_t); void bs_finish(uint64_t, uint64_t), bs_pause(uint64_t, int32_t), bs_seek(uint64_t, uint64_t);
void bs_volume(uint64_t, float), bs_state(uint64_t, uint64_t *, uint64_t *, uint32_t *), bs_close(uint64_t);

#define S(s) (const uint8_t *)(s), strlen(s)
static int bad;
#define CHECK(x) do { if (!(x)) bad++, printf("FAILED line %d: %s\n", __LINE__, #x); } while (0)

// This program again, as the second instance.
static int again(const char *what) {
    char me[MAX_PATH], line[MAX_PATH + 64];
    GetModuleFileNameA(NULL, me, sizeof me);
    snprintf(line, sizeof line, "\"%s\" hand %s", me, what);
    STARTUPINFOA how = { .cb = sizeof how };
    PROCESS_INFORMATION p;
    if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &how, &p)) return -1;
    DWORD code = 1;
    WaitForSingleObject(p.hProcess, 10000);
    GetExitCodeProcess(p.hProcess, &code);
    CloseHandle(p.hProcess), CloseHandle(p.hThread);
    return (int)code;
}

static void singles(void) {
    int32_t lock;
    uint8_t in[4097];
    int bell = bd_wake_new();
    int fd = bd_single_open(S("bleedzer-test"), S(""), &lock);
    CHECK(fd >= 0 && bd_single_next(fd, in, sizeof in) == -1);
    CHECK(again("deezer://autolog/abc") == 0);
    ULONGLONG t = GetTickCount64();
    bd_wake_wait(bell, fd, 3000);
    CHECK(GetTickCount64() - t < 1000);
    CHECK(bd_single_next(fd, in, sizeof in) == 20 && !memcmp(in, "deezer://autolog/abc", 20));
    CHECK(again("") == 0);
    bd_wake_wait(bell, fd, 3000);
    CHECK(bd_single_next(fd, in, sizeof in) == 0 && bd_single_next(fd, in, sizeof in) == -1);
    // One that calls and says nothing does not keep the others out.
    HANDLE mute = CreateFileW(L"\\\\.\\pipe\\bleedzer-test", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(mute != INVALID_HANDLE_VALUE && again("late") == 0);
    CloseHandle(mute);
    bd_wake_wait(bell, fd, 3000);
    CHECK(bd_single_next(fd, in, sizeof in) == 4);
    bd_single_close(fd, lock, S("bleedzer-test"));
    fd = bd_single_open(S("bleedzer-test"), S(""), &lock);
    CHECK(fd >= 0);
    bd_single_close(fd, lock, S("bleedzer-test"));
}

static void keys(void) {
    uint8_t out[4096];
    bd_key_forget(S("bleedzer-test"));
    CHECK(bd_key_load(S("bleedzer-test"), out, sizeof out) == -1);
    CHECK(bd_key_save(S("bleedzer-test"), S("s3cret")) == 0 && bd_key_save(S("bleedzer-test"), S("s3cret2")) == 0);
    CHECK(bd_key_load(S("bleedzer-test"), out, sizeof out) == 7 && !memcmp(out, "s3cret2", 7));
    CHECK(bd_key_forget(S("bleedzer-test")) == 0 && bd_key_forget(S("bleedzer-test")) == 0);
    CHECK(bd_key_load(S("bleedzer-test"), out, sizeof out) == -1);
}

#define COMMAND L"Software\\Classes\\deezer\\shell\\open\\command"
static bool command(WCHAR *out) { DWORD n = 1024; return !RegGetValueW(HKEY_CURRENT_USER, COMMAND, NULL, RRF_RT_REG_SZ, NULL, out, &n); }

static void links(void) {
    WCHAR is[512], *had = L"\"C:\\Deezer.exe\" \"%1\"";
    if (command(is)) { printf("skipped: deezer:// belongs to someone here\n"); return; }
    CHECK(bd_link_back() == 0); // nothing to give back
    CHECK(bd_link_take() == 0 && command(is) && wcsstr(is, L"test.exe"));
    CHECK(bd_link_take() == 0 && bd_link_back() == 0 && !command(is));
    RegSetKeyValueW(HKEY_CURRENT_USER, COMMAND, NULL, REG_SZ, had, (DWORD)(wcslen(had) + 1) * 2);
    CHECK(bd_link_take() == 0 && command(is) && wcscmp(is, had));
    CHECK(bd_link_back() == 0 && command(is) && !wcscmp(is, had));
    // The person chose another meanwhile: it stays.
    CHECK(bd_link_take() == 0);
    RegSetKeyValueW(HKEY_CURRENT_USER, COMMAND, NULL, REG_SZ, L"other", 12);
    CHECK(bd_link_back() == 0 && command(is) && !wcscmp(is, L"other"));
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\deezer");
}

static void desktop(void) {
    for (int i = 0; i < 4; i++) CHECK(bd_spawn(S("x"), S(((const char *[]){ "http://a.b/", "file:///c:/windows/system32/calc.exe", "calc.exe", "https://" })[i])) == -1);
    // This same program, by its path and with one argument, as when an update opens the next version.
    char me[MAX_PATH], seen[MAX_PATH + 8];
    GetModuleFileNameA(NULL, me, sizeof me);
    snprintf(seen, sizeof seen, "%s.seen", me);
    DeleteFileA(seen);
    CHECK(bd_spawn(S(me), S("--after=7")) == 0);
    for (int i = 0; i < 100 && GetFileAttributesA(seen) == INVALID_FILE_ATTRIBUTES; i++) Sleep(50);
    CHECK(DeleteFileA(seen));
    CHECK(bd_spawn(S("C:\\not there.exe"), S("x")) == -1);
    uint64_t t = bd_tray_open(S(""));
    CHECK(t);
    if (t) {
        printf("tray icon: %s\n", bd_tray_there(t) ? "shown" : "no taskbar here");
        bd_tray_show(t, S("Canci\xc3\xb3n"), S("Hide\nShow\nPause\nPlay\nNext\nPrevious\nQuit\nLove & hate\nMute"), 1, 1);
        HWND w = FindWindowW(L"BleedzerTray", NULL);
        CHECK(w);
        SendMessageW(w, WM_APP + 1, 0, NIN_SELECT);
        CHECK(bd_tray_next(t) == 1 && bd_tray_next(t) == 0);
        bd_notify(S(""), S("T\xc3\xadtulo"), S("Artista"), S(""));
        bd_tray_close(t);
    }
    uint64_t m = bd_media_open(S("")), num;
    float level;
    printf("media controls: %s\n", m ? "there" : "not in this Windows");
    if (m) {
        for (int i = 0; i < 3; i++) bd_media_show(m, S("1"), S("Title"), S("Album"), S("A\nB"), S("https://e-cdns-images.dzcdn.net/x.jpg"), S(""), i != 1, 0, 1000, 200000, 1, 0, 0);
        bd_media_show(m, S(""), S(""), S(""), S(""), S(""), S(""), 0, 0, 0, 0, 1, 0, 0);
        CHECK(bd_media_next(m, &num, &level) == 0);
        bd_media_close(m);
    }
}

// Two seconds of a note, as a WAV file.
static uint8_t *note(int rate, size_t *n) {
    int frames = rate * 2;
    *n = 44 + (size_t)frames * 4;
    uint8_t *w = calloc(1, *n);
    uint32_t v[] = { 0x46464952, (uint32_t)*n - 8, 0x45564157, 0x20746d66, 16, 1 | 2 << 16, (uint32_t)rate, (uint32_t)rate * 4, 4 | 16 << 16, 0x61746164, (uint32_t)frames * 4 };
    memcpy(w, v, sizeof v);
    for (int i = 0; i < frames; i++) ((int16_t *)(w + 44))[2 * i] = ((int16_t *)(w + 44))[2 * i + 1] = (int16_t)(8000 * sin(i * 440 * 6.2831853 / rate));
    return w;
}

// Plays one at 44100 and goes on to one at 48000, and sees that they take their time.
static void plays(const char *where) {
    uint64_t s = bs_new((const void *)where, strlen(where)), at = 0, total = 0;
    uint32_t flags = 0;
    CHECK(s);
    size_t n, m;
    uint8_t *a = note(44100, &n), *b = note(48000, &m);
    bs_volume(s, 0);
    bs_begin(s, n);
    CHECK(bs_push(s, bs_track(s), a, n));
    bs_finish(s, bs_track(s));
    bs_append(s, b, m);
    ULONGLONG from = GetTickCount64(), first = 0;
    bool turned = false, ended = false;
    while (GetTickCount64() - from < 8000 && !ended) {
        Sleep(5);
        bs_state(s, &at, &total, &flags);
        if (at && !first) first = GetTickCount64() - from;
        if (flags & 2) { printf("%s: no output here\n", *where ? where : "system"); break; }
        turned |= flags & 4;
        ended = flags & 1;
    }
    if (!(flags & 2)) {
        ULONGLONG took = GetTickCount64() - from;
        printf("%s: sounds after %llu ms, two songs of 2 s in %llu ms\n", *where ? where : "system", first, took);
        CHECK(turned && ended && took > 3800 && took < 5500);
        bs_seek(s, 1500);
        Sleep(200);
        bs_state(s, &at, &total, &flags);
        CHECK(at >= 1500 && at < 1900 && total == 2000);
        bs_pause(s, 1);
        Sleep(100);
        bs_state(s, &at, &total, &flags);
        uint64_t still = at;
        Sleep(200);
        bs_state(s, &at, &total, &flags);
        CHECK(at == still);
    }
    bs_close(s);
    free(a), free(b);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--after=7")) {
        char seen[MAX_PATH + 8];
        snprintf(seen, sizeof seen, "%s.seen", argv[0]);
        HANDLE f = CreateFileA(seen, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        return f != INVALID_HANDLE_VALUE && CloseHandle(f) ? 0 : 1;
    }
    if (argc > 1 && !strcmp(argv[1], "hand")) {
        int32_t lock;
        const char *text = argc > 2 ? argv[2] : "";
        return bd_single_open(S("bleedzer-test"), S(text), &lock) == -2 ? 0 : 1;
    }
    bd_wake_new();
    singles();
    keys();
    links();
    desktop();
    plays("null");
    plays("");
    printf(bad ? "%d failed\n" : "all passed\n", bad);
    return bad != 0;
}

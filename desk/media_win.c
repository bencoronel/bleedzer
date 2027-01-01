// The player as Windows sees it: the keys of the keyboard, and the panel with what plays (SystemMediaTransportControls).
#include "win.h"
#include "orders.h"
#include <roapi.h>
#include <winstring.h>
#include <windows.foundation.h>
#include <windows.media.h>
#include <windows.storage.streams.h>
#include <systemmediatransportcontrolsinterop.h>

#define QUEUE 32

typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls Controls;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls2 Controls2;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsDisplayUpdater Updater;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsTimelineProperties Timeline;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties Music;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties2 Music2;
typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory UriFactory;
typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClass Uri;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReferenceStatics StreamFactory;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference Stream;
typedef __x_ABI_CWindows_CFoundation_CTimeSpan TimeSpan;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs OnButton;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgsVtbl OnButtonVtbl;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgs OnPlace;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgsVtbl OnPlaceVtbl;

// The headers only name them.
static const IID iid_interop = { 0xddb0472d, 0xc911, 0x4a1f, { 0x86, 0xd9, 0xdc, 0x3d, 0x71, 0xa9, 0x5f, 0x5a } };
static const IID iid_controls = { 0x99fa3ff4, 0x1742, 0x42a6, { 0x90, 0x2e, 0x08, 0x7d, 0x41, 0xf9, 0x65, 0xec } };
static const IID iid_controls2 = { 0xea98d2f6, 0x7f3c, 0x4af2, { 0xa5, 0x86, 0x72, 0x88, 0x98, 0x08, 0xef, 0xb1 } };
static const IID iid_timeline = { 0x5125316a, 0xc3a2, 0x475b, { 0x85, 0x07, 0x93, 0x53, 0x4d, 0xc8, 0x8f, 0x15 } };
static const IID iid_music2 = { 0x00368462, 0x97d3, 0x44b9, { 0xb0, 0x0f, 0x00, 0x8a, 0xfc, 0xef, 0xaf, 0x18 } };
static const IID iid_uri = { 0x44a9796f, 0x723e, 0x4fdf, { 0xa2, 0x18, 0x03, 0x3e, 0x75, 0xb0, 0xc0, 0x84 } };
static const IID iid_stream = { 0x857309dc, 0x3fbf, 0x4e7d, { 0x98, 0x6f, 0xef, 0x3b, 0x1a, 0x07, 0xa9, 0x64 } };
static const IID iid_on_button = { 0x0557e996, 0x7b23, 0x5bae, { 0xaa, 0x81, 0xea, 0x0d, 0x67, 0x11, 0x43, 0xa4 } };
static const IID iid_on_place = { 0x44e34f15, 0xbdc0, 0x50a7, { 0xac, 0xe4, 0x39, 0xe9, 0x1f, 0xb7, 0x53, 0xf1 } };
static const IID iid_unknown = { 0, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID iid_agile = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };

typedef struct { int kind; uint64_t num; } order;

// Windows calls from threads of its own, and may still hold a handler after it is removed: this outlives the player.
static SRWLOCK mu = SRWLOCK_INIT;
static order queue[QUEUE];
static unsigned head, count;

static void push(int kind, uint64_t num) {
    AcquireSRWLockExclusive(&mu);
    if (count < QUEUE) queue[(head + count++) % QUEUE] = (order){ kind, num };
    ReleaseSRWLockExclusive(&mu);
}

typedef struct {
    HWND window;
    bool com;
    Controls *controls;
    Controls2 *controls2;
    Updater *updater;
    EventRegistrationToken pressed, moved;
    uint8_t *said; // what was last shown of the song, to say it once
    size_t said_n;
    int status;
    uint64_t at_ms, total_ms, stamp;
} media;

static ULONG STDMETHODCALLTYPE stay(void *me) { (void)me; return 1; } // they are static
static HRESULT is_one(const IID *asked, const IID *one, void *me, void **out) {
    bool yes = !memcmp(asked, one, sizeof *one) || !memcmp(asked, &iid_unknown, sizeof *one) || !memcmp(asked, &iid_agile, sizeof *one);
    *out = yes ? me : NULL;
    return yes ? S_OK : E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE button_is(OnButton *me, REFIID asked, void **out) { return is_one(asked, &iid_on_button, me, out); }
static HRESULT STDMETHODCALLTYPE place_is(OnPlace *me, REFIID asked, void **out) { return is_one(asked, &iid_on_place, me, out); }

static HRESULT STDMETHODCALLTYPE button(OnButton *me, Controls *from, __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsButtonPressedEventArgs *args) {
    (void)me, (void)from;
    __x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton which;
    if (FAILED(args->lpVtbl->get_Button(args, &which))) return S_OK;
    switch (which) {
    case SystemMediaTransportControlsButton_Play: push(MEDIA_RESUME, 0); break;
    case SystemMediaTransportControlsButton_Pause: push(MEDIA_PAUSE, 0); break;
    case SystemMediaTransportControlsButton_Stop: push(MEDIA_PAUSE, 0), push(MEDIA_SEEK, 0); break;
    case SystemMediaTransportControlsButton_Next: push(MEDIA_NEXT, 0); break;
    case SystemMediaTransportControlsButton_Previous: push(MEDIA_PREVIOUS, 0); break;
    default: break;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE place(OnPlace *me, Controls *from, __x_ABI_CWindows_CMedia_CIPlaybackPositionChangeRequestedEventArgs *args) {
    (void)me, (void)from;
    TimeSpan to;
    if (SUCCEEDED(args->lpVtbl->get_RequestedPlaybackPosition(args, &to))) push(MEDIA_SEEK, to.Duration > 0 ? (uint64_t)to.Duration / 10000 : 0);
    return S_OK;
}

static OnButtonVtbl button_calls = { button_is, (void *)stay, (void *)stay, button };
static OnPlaceVtbl place_calls = { place_is, (void *)stay, (void *)stay, place };
static OnButton on_button = { &button_calls };
static OnPlace on_place = { &place_calls };

static void *factory(const WCHAR *name, const IID *as) {
    HSTRING text = NULL;
    void *out = NULL;
    if (SUCCEEDED(WindowsCreateString(name, (UINT32)wcslen(name), &text)) && FAILED(RoGetActivationFactory(text, as, &out))) out = NULL;
    WindowsDeleteString(text);
    return out;
}

static HSTRING hstring(const uint8_t *s, size_t n) {
    HSTRING out = NULL;
    WCHAR *w = bd_wide(s, n);
    if (w) WindowsCreateString(w, (UINT32)wcslen(w), &out);
    free(w);
    return out; // NULL is ""
}

void bd_media_close(uint64_t h) {
    media *m = (media *)(uintptr_t)h;
    if (m->controls2) {
        m->controls2->lpVtbl->remove_PlaybackPositionChangeRequested(m->controls2, m->moved);
        m->controls2->lpVtbl->Release(m->controls2);
    }
    if (m->updater) m->updater->lpVtbl->Release(m->updater);
    if (m->controls) {
        m->controls->lpVtbl->remove_ButtonPressed(m->controls, m->pressed);
        m->controls->lpVtbl->put_IsEnabled(m->controls, FALSE);
        m->controls->lpVtbl->Release(m->controls);
    }
    if (m->window) DestroyWindow(m->window);
    if (m->com) RoUninitialize();
    free(m->said);
    free(m);
}

uint64_t bd_media_open(const uint8_t *address, size_t n) {
    (void)address, (void)n;
    media *m = calloc(1, sizeof *m);
    if (!m) return 0;
    m->status = -1;
    m->com = SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED));
    // It wants a window of the thread that asks: this one never shows, and bd_media_next serves it.
    m->window = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Bleedzer", WS_POPUP, 0, 0, 0, 0, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ISystemMediaTransportControlsInterop *interop = factory(RuntimeClass_Windows_Media_SystemMediaTransportControls, &iid_interop);
    if (interop && m->window && FAILED(interop->lpVtbl->GetForWindow(interop, m->window, &iid_controls, (void **)&m->controls))) m->controls = NULL;
    if (interop) interop->lpVtbl->Release(interop);
    Controls *c = m->controls;
    if (!c || FAILED(c->lpVtbl->get_DisplayUpdater(c, &m->updater)) || FAILED(c->lpVtbl->add_ButtonPressed(c, &on_button, &m->pressed))) {
        bd_media_close((uint64_t)(uintptr_t)m);
        return 0;
    }
    // Not in the first ones of Windows 10.
    if (FAILED(c->lpVtbl->QueryInterface(c, &iid_controls2, (void **)&m->controls2))) m->controls2 = NULL;
    if (m->controls2) m->controls2->lpVtbl->add_PlaybackPositionChangeRequested(m->controls2, &on_place, &m->moved);
    return (uint64_t)(uintptr_t)m;
}

static void thumbnail(media *m, HSTRING address) {
    UriFactory *uris = factory(RuntimeClass_Windows_Foundation_Uri, &iid_uri);
    StreamFactory *streams = factory(RuntimeClass_Windows_Storage_Streams_RandomAccessStreamReference, &iid_stream);
    Uri *uri = NULL;
    Stream *stream = NULL;
    if (uris && streams && address && SUCCEEDED(uris->lpVtbl->CreateUri(uris, address, &uri)) && FAILED(streams->lpVtbl->CreateFromUri(streams, uri, &stream))) stream = NULL;
    m->updater->lpVtbl->put_Thumbnail(m->updater, stream);
    if (stream) stream->lpVtbl->Release(stream);
    if (uri) uri->lpVtbl->Release(uri);
    if (streams) streams->lpVtbl->Release(streams);
    if (uris) uris->lpVtbl->Release(uris);
}

static void song(media *m, const uint8_t *title, size_t title_n, const uint8_t *album, size_t album_n, const uint8_t *artists, size_t artists_n,
                 const uint8_t *art, size_t art_n) {
    Music *music = NULL;
    Music2 *music2 = NULL;
    // One per line there, and a line here.
    uint8_t *by = malloc(2 * artists_n + 1);
    size_t by_n = 0;
    for (size_t i = 0; by && i < artists_n; i++) {
        by[by_n++] = artists[i] == '\n' ? ',' : artists[i];
        if (artists[i] == '\n') by[by_n++] = ' ';
    }
    HSTRING t = hstring(title, title_n), a = hstring(album, album_n), b = hstring(by, by_n), c = hstring(art, art_n);
    m->updater->lpVtbl->put_Type(m->updater, MediaPlaybackType_Music);
    if (SUCCEEDED(m->updater->lpVtbl->get_MusicProperties(m->updater, &music)) && music) {
        music->lpVtbl->put_Title(music, t);
        music->lpVtbl->put_Artist(music, b);
        if (SUCCEEDED(music->lpVtbl->QueryInterface(music, &iid_music2, (void **)&music2)) && music2) {
            music2->lpVtbl->put_AlbumTitle(music2, a);
            music2->lpVtbl->Release(music2);
        }
        music->lpVtbl->Release(music);
    }
    thumbnail(m, c);
    m->updater->lpVtbl->Update(m->updater);
    WindowsDeleteString(t), WindowsDeleteString(a), WindowsDeleteString(b), WindowsDeleteString(c);
    free(by);
}

static void timeline(media *m, uint64_t at_ms, uint64_t total_ms) {
    HSTRING name = NULL;
    IInspectable *made = NULL;
    Timeline *line = NULL;
    const WCHAR *kind = RuntimeClass_Windows_Media_SystemMediaTransportControlsTimelineProperties;
    if (SUCCEEDED(WindowsCreateString(kind, (UINT32)wcslen(kind), &name)) && SUCCEEDED(RoActivateInstance(name, &made)) && made
        && SUCCEEDED(made->lpVtbl->QueryInterface(made, &iid_timeline, (void **)&line)) && line) {
        TimeSpan zero = { 0 }, at = { (INT64)at_ms * 10000 }, end = { (INT64)total_ms * 10000 };
        line->lpVtbl->put_StartTime(line, zero);
        line->lpVtbl->put_MinSeekTime(line, zero);
        line->lpVtbl->put_EndTime(line, end);
        line->lpVtbl->put_MaxSeekTime(line, end);
        line->lpVtbl->put_Position(line, at);
        m->controls2->lpVtbl->UpdateTimelineProperties(m->controls2, line);
        line->lpVtbl->Release(line);
    }
    if (made) made->lpVtbl->Release(made);
    WindowsDeleteString(name);
}

void bd_media_show(uint64_t h, const uint8_t *id, size_t id_n, const uint8_t *title, size_t title_n,
                   const uint8_t *album, size_t album_n, const uint8_t *artists, size_t artists_n,
                   const uint8_t *art, size_t art_n, const uint8_t *url, size_t url_n,
                   int32_t on, int32_t loading, uint64_t at_ms, uint64_t total_ms, float volume, int32_t shuffle, int32_t repeat) {
    (void)url, (void)url_n, (void)volume, (void)shuffle, (void)repeat;
    media *m = (media *)(uintptr_t)h;
    Controls *c = m->controls;
    bool has = id_n != 0;
    size_t all_n = id_n + title_n + album_n + artists_n + art_n + 1;
    uint8_t *all = malloc(all_n), *to = all;
    if (!all) return;
    const struct { const uint8_t *s; size_t n; } parts[] = { { id, id_n }, { title, title_n }, { album, album_n }, { artists, artists_n }, { art, art_n } };
    for (size_t i = 0; i < 5; i++) if (parts[i].n) memcpy(to, parts[i].s, parts[i].n), to += parts[i].n;
    *to = has;
    bool fresh = !m->said || m->said_n != all_n || memcmp(m->said, all, all_n);
    free(m->said);
    m->said = all, m->said_n = all_n;
    int status = !has ? MediaPlaybackStatus_Closed : loading ? MediaPlaybackStatus_Changing : on ? MediaPlaybackStatus_Playing : MediaPlaybackStatus_Paused;
    if (fresh) {
        c->lpVtbl->put_IsEnabled(c, has);
        c->lpVtbl->put_IsPlayEnabled(c, has), c->lpVtbl->put_IsPauseEnabled(c, has), c->lpVtbl->put_IsStopEnabled(c, has);
        c->lpVtbl->put_IsNextEnabled(c, has), c->lpVtbl->put_IsPreviousEnabled(c, has);
        song(m, title, title_n, album, album_n, artists, artists_n, art, art_n);
    }
    uint64_t now = GetTickCount64();
    uint64_t expected = m->at_ms + (m->status == MediaPlaybackStatus_Playing ? now - m->stamp : 0);
    bool jumped = at_ms > expected + 1500 || expected > at_ms + 1500;
    bool turned = status != m->status;
    if (turned) c->lpVtbl->put_PlaybackStatus(c, (__x_ABI_CWindows_CMedia_CMediaPlaybackStatus)status);
    // Windows does not carry it on by itself: once in five seconds is what it asks for.
    if (m->controls2 && has && (fresh || jumped || turned || total_ms != m->total_ms || now - m->stamp >= 5000)) {
        timeline(m, at_ms, total_ms);
        m->at_ms = at_ms, m->total_ms = total_ms, m->stamp = now;
    }
    m->status = status;
}

int32_t bd_media_next(uint64_t h, uint64_t *num, float *level) {
    media *m = (media *)(uintptr_t)h;
    for (MSG msg; PeekMessageW(&msg, m->window, 0, 0, PM_REMOVE);) DispatchMessageW(&msg);
    order o = { 0 };
    AcquireSRWLockExclusive(&mu);
    if (count) {
        o = queue[head];
        head = (head + 1) % QUEUE;
        count--;
    }
    ReleaseSRWLockExclusive(&mu);
    *num = o.num;
    *level = 0;
    return o.kind;
}

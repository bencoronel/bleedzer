// The system's output on Windows: WASAPI in shared mode, which turns our sound into what the speakers take.
#define COBJMACROS
#include "engine.h"
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <avrt.h>

// The headers only name them.
static const CLSID clsid_all = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const IID iid_all = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const IID iid_client = { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const IID iid_render = { 0xf294acfc, 0x3146, 0x4483, { 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2 } };

#define HELD_MS 100 // as out_linux.c
#define FRAME (2 * sizeof(float))
#define LOOK_MS 500 // how often it looks whether the person has chosen other speakers

typedef struct {
    out o;
    out_calls calls;
    pthread_t thread;
    pthread_mutex_t mu; // guards on, flush and quit
    HANDLE wake; // rung by the system when there is room, and by us
    HANDLE ready;
    int rate;
    bool on, wipe, quit, good;
} wasapi;

// All that COM gave, which stays in the thread that asked.
typedef struct {
    IMMDeviceEnumerator *all;
    IMMDevice *device;
    IAudioClient *client;
    IAudioRenderClient *render;
    WCHAR *id;
    UINT32 size;
} line;

static bool line_open(wasapi *o, line *l) {
    if (FAILED(CoCreateInstance(&clsid_all, NULL, CLSCTX_ALL, &iid_all, (void **)&l->all))) return false;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(l->all, eRender, eMultimedia, &l->device))) return false;
    IMMDevice_GetId(l->device, &l->id);
    if (FAILED(IMMDevice_Activate(l->device, &iid_client, CLSCTX_ALL, NULL, (void **)&l->client))) return false;
    WAVEFORMATEX as = { .wFormatTag = WAVE_FORMAT_IEEE_FLOAT, .nChannels = 2, .nSamplesPerSec = (DWORD)o->rate, .wBitsPerSample = 32,
                        .nBlockAlign = FRAME, .nAvgBytesPerSec = (DWORD)o->rate * FRAME };
    DWORD how = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    return SUCCEEDED(IAudioClient_Initialize(l->client, AUDCLNT_SHAREMODE_SHARED, how, HELD_MS * 10000LL, 0, &as, NULL))
        && SUCCEEDED(IAudioClient_SetEventHandle(l->client, o->wake))
        && SUCCEEDED(IAudioClient_GetBufferSize(l->client, &l->size))
        && SUCCEEDED(IAudioClient_GetService(l->client, &iid_render, (void **)&l->render));
}

static void line_close(line *l) {
    if (l->render) IAudioRenderClient_Release(l->render);
    if (l->client) IAudioClient_Release(l->client);
    if (l->device) IMMDevice_Release(l->device);
    if (l->all) IMMDeviceEnumerator_Release(l->all);
    CoTaskMemFree(l->id);
}

// The person has chosen other speakers, or has plugged some in: shared streams do not follow by themselves.
static bool line_moved(line *l) {
    IMMDevice *now = NULL;
    WCHAR *id = NULL;
    bool moved = false;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(l->all, eRender, eMultimedia, &now))) {
        moved = SUCCEEDED(IMMDevice_GetId(now, &id)) && l->id && wcscmp(id, l->id);
        IMMDevice_Release(now);
    }
    CoTaskMemFree(id);
    return moved;
}

// Fills what room there is. 1, 0 when it is to be left alone, or -1 if the output is gone.
static int feed(wasapi *o, line *l) {
    UINT32 held;
    BYTE *to;
    if (FAILED(IAudioClient_GetCurrentPadding(l->client, &held))) return -1;
    if (held >= l->size) return 1;
    UINT32 room = l->size - held;
    if (FAILED(IAudioRenderClient_GetBuffer(l->render, room, &to))) return -1;
    size_t got = o->calls.fill(o->calls.user, (float *)to, room, held);
    if (FAILED(IAudioRenderClient_ReleaseBuffer(l->render, got ? room : 0, 0))) return -1;
    return got ? 1 : 0;
}

static void *play(void *user) {
    wasapi *o = user;
    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    line l = { 0 };
    bool good = o->good = line_open(o, &l), running = false;
    SetEvent(o->ready);
    DWORD task = 0;
    HANDLE boost = good ? AvSetMmThreadCharacteristicsW(L"Pro Audio", &task) : NULL;
    ULONGLONG looked = GetTickCount64();
    while (good) {
        WaitForSingleObject(o->wake, LOOK_MS);
        // Held all along, so that being told to run while fill says that there is nothing is not lost.
        pthread_mutex_lock(&o->mu);
        if (o->quit) { pthread_mutex_unlock(&o->mu); break; }
        if (running && (!o->on || o->wipe)) { IAudioClient_Stop(l.client); running = false; }
        if (o->wipe) IAudioClient_Reset(l.client);
        o->wipe = false;
        if (GetTickCount64() - looked >= LOOK_MS) {
            looked = GetTickCount64();
            good = !line_moved(&l);
        }
        if (good && o->on) {
            int fed = feed(o, &l);
            good = fed >= 0;
            o->on = fed > 0;
            if (fed > 0 && !running) good = running = SUCCEEDED(IAudioClient_Start(l.client));
            else if (!fed && running) { IAudioClient_Stop(l.client); running = false; }
        }
        pthread_mutex_unlock(&o->mu);
    }
    if (running) IAudioClient_Stop(l.client);
    line_close(&l);
    if (boost) AvRevertMmThreadCharacteristics(boost);
    if (SUCCEEDED(com)) CoUninitialize();
    if (!good && o->good) o->calls.gone(o->calls.user);
    return NULL;
}

static void run(out *out, bool on) {
    wasapi *o = (wasapi *)out;
    pthread_mutex_lock(&o->mu);
    o->on = on;
    pthread_mutex_unlock(&o->mu);
    SetEvent(o->wake);
}

static void flush(out *out) {
    wasapi *o = (wasapi *)out;
    pthread_mutex_lock(&o->mu);
    o->wipe = true;
    pthread_mutex_unlock(&o->mu);
    SetEvent(o->wake);
}

static void drop(wasapi *o) {
    if (o->wake) CloseHandle(o->wake);
    if (o->ready) CloseHandle(o->ready);
    free(o);
}

static void shut(out *out) {
    wasapi *o = (wasapi *)out;
    pthread_mutex_lock(&o->mu);
    o->quit = true;
    pthread_mutex_unlock(&o->mu);
    SetEvent(o->wake);
    pthread_join(o->thread, NULL);
    drop(o);
}

out *out_system(int rate, out_calls calls) {
    wasapi *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    *o = (wasapi){ .o = { run, flush, shut }, .calls = calls, .rate = rate, .wake = CreateEventW(NULL, FALSE, FALSE, NULL),
                   .ready = CreateEventW(NULL, FALSE, FALSE, NULL) };
    pthread_mutex_init(&o->mu, NULL);
    if (!o->wake || !o->ready || pthread_create(&o->thread, NULL, play, o)) { drop(o); return NULL; }
    WaitForSingleObject(o->ready, INFINITE);
    if (o->good) return &o->o;
    pthread_join(o->thread, NULL);
    drop(o);
    return NULL;
}

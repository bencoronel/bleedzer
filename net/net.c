// HTTPS for the net package: one pull-style transfer on libcurl's multi interface.
#ifndef __APPLE__ // there it hides more than it shows
#define _POSIX_C_SOURCE 200809L
#endif
#include <curl/curl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
typedef SRWLOCK pthread_mutex_t;
#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#define pthread_mutex_lock AcquireSRWLockExclusive
#define pthread_mutex_unlock ReleaseSRWLockExclusive
#define strncasecmp _strnicmp
static char *strndup(const char *s, size_t n) {
    char *to = malloc(n + 1);
    if (to) memcpy(to, s, n), to[n] = 0;
    return to;
}
#else
#include <pthread.h>
#include <strings.h>
#include <time.h>
#endif

#define IDLE_MS 30000
#define WAIT_MS 200

typedef struct { uint8_t *at; size_t len, cap, taken; } Buf;

typedef struct {
    CURL *easy;
    CURLM *multi;
    struct curl_slist *headers;
    Buf body, cookies;
    long idle_ms;
    int answered, done, follow;
    const char *why;
} Transfer;

// Handles between requests: they keep their connections open, which saves a handshake each time.
#define SPARES 16
static struct { CURL *easy; CURLM *multi; } spare[SPARES];
static int spares;
static pthread_mutex_t spare_lock = PTHREAD_MUTEX_INITIALIZER;

// With spare_lock held.
static void start(void) {
    static int done;
    if (!done) done = 1, curl_global_init(CURL_GLOBAL_DEFAULT);
}

static int put(Buf *b, const void *data, size_t n) {
    if (b->len + n > b->cap) {
        size_t cap = (b->len + n) * 2;
        uint8_t *at = realloc(b->at, cap);
        if (!at) return 0;
        b->at = at;
        b->cap = cap;
    }
    if (n) memcpy(b->at + b->len, data, n);
    b->len += n;
    return 1;
}

static size_t on_body(char *data, size_t size, size_t n, void *to) {
    return put(&((Transfer *)to)->body, data, size * n) ? size * n : 0;
}

static size_t on_header(char *data, size_t size, size_t n, void *to) {
    Transfer *t = to;
    size_t len = size * n;
    if (len > 11 && !strncasecmp(data, "set-cookie:", 11) && !put(&t->cookies, data + 11, len - 11)) return 0;
    if (len <= 2) {
        long status = 0;
        curl_easy_getinfo(t->easy, CURLINFO_RESPONSE_CODE, &status);
        if (status >= 200 && !(t->follow && status >= 300 && status < 400)) t->answered = 1;
    }
    return len;
}

static long long now_ms(void) {
#ifdef _WIN32
    return (long long)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
#endif
}

// Moves the transfer on, waiting at most WAIT_MS when nothing is ready.
static void step(Transfer *t) {
    size_t had = t->body.len;
    int had_answer = t->answered, running = 0, left = 0;
    long long before = now_ms();
    CURLMcode code = curl_multi_perform(t->multi, &running);
    if (code == CURLM_OK && running && t->body.len == had && t->answered == had_answer) {
        code = curl_multi_poll(t->multi, NULL, 0, WAIT_MS, NULL);
        if (code == CURLM_OK) code = curl_multi_perform(t->multi, &running);
    }
    for (CURLMsg *m; (m = curl_multi_info_read(t->multi, &left));) {
        if (m->msg != CURLMSG_DONE) continue;
        t->done = 1;
        if (m->data.result != CURLE_OK) t->why = curl_easy_strerror(m->data.result);
    }
    if (code != CURLM_OK) t->done = 1, t->why = curl_multi_strerror(code);
    // Counts only time spent waiting here, so a paused player is not a stalled server.
    if (t->body.len != had || t->answered != had_answer) t->idle_ms = 0;
    else t->idle_ms += (long)(now_ms() - before);
    if (!t->done && t->idle_ms > IDLE_MS) t->done = 1, t->why = "the server stopped answering";
}

// The strings are not NUL-terminated; the Blood side has refused control bytes in them.
uint64_t bn_open(const char *method, size_t method_len, const char *url, size_t url_len,
                 const char *headers, size_t headers_len, const void *body, size_t body_len,
                 uint64_t total_ms) {
    Transfer *t = calloc(1, sizeof *t);
    if (!t) abort();
    pthread_mutex_lock(&spare_lock);
    start();
    if (spares) {
        spares--;
        t->easy = spare[spares].easy;
        t->multi = spare[spares].multi;
    }
    pthread_mutex_unlock(&spare_lock);
    if (!t->easy) {
        t->easy = curl_easy_init();
        t->multi = curl_multi_init();
    }
    char *m = strndup(method, method_len), *u = strndup(url, url_len);
    if (!t->easy || !t->multi || !m || !u) abort();

    for (size_t from = 0, i = 0; i < headers_len; i++) {
        if (headers[i] != '\n') continue;
        char *line = strndup(headers + from, i - from);
        struct curl_slist *next = line ? curl_slist_append(t->headers, line) : NULL;
        if (!next) abort();
        t->headers = next;
        free(line);
        from = i + 1;
    }

    CURL *e = t->easy;
    curl_easy_setopt(e, CURLOPT_URL, u);
    curl_easy_setopt(e, CURLOPT_PROTOCOLS_STR, "https");
    // Podcasts live behind redirects. Only a bare request follows them: the others carry the session.
    t->follow = !t->headers;
    curl_easy_setopt(e, CURLOPT_FOLLOWLOCATION, (long)t->follow);
    curl_easy_setopt(e, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(e, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(e, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(e, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(e, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(e, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    curl_easy_setopt(e, CURLOPT_TIMEOUT_MS, (long)total_ms);
    // Only whole answers are unpacked: a stream keeps the length the server announced.
    if (total_ms) curl_easy_setopt(e, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(e, CURLOPT_USERAGENT, "Mozilla/5.0 (X11; Linux x86_64) Bleedzer");
    curl_easy_setopt(e, CURLOPT_HTTPHEADER, t->headers);
    if (body_len || strcmp(m, "GET")) {
        curl_easy_setopt(e, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body_len);
        curl_easy_setopt(e, CURLOPT_COPYPOSTFIELDS, body_len ? body : "");
        curl_easy_setopt(e, CURLOPT_CUSTOMREQUEST, m);
    }
    curl_easy_setopt(e, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(e, CURLOPT_WRITEDATA, t);
    curl_easy_setopt(e, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(e, CURLOPT_HEADERDATA, t);
    curl_multi_add_handle(t->multi, e);
    free(m);
    free(u);

    while (!t->answered && !t->done) step(t);
    return (uint64_t)(uintptr_t)t;
}

static Transfer *of(uint64_t h) { return (Transfer *)(uintptr_t)h; }

// 0 when no answer came: bn_why says why.
uint32_t bn_status(uint64_t h) {
    long status = 0;
    if (of(h)->answered) curl_easy_getinfo(of(h)->easy, CURLINFO_RESPONSE_CODE, &status);
    return (uint32_t)status;
}

int64_t bn_length(uint64_t h) {
    curl_off_t n = -1;
    curl_easy_getinfo(of(h)->easy, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &n);
    return n;
}

// Bytes copied, 0 when none arrived yet, -1 at the end, -2 when it broke.
int64_t bn_read(uint64_t h, uint8_t *out, size_t cap) {
    Transfer *t = of(h);
    if (t->body.taken == t->body.len) {
        t->body.taken = t->body.len = 0;
        if (!t->done) step(t);
    }
    size_t n = t->body.len - t->body.taken;
    if (n > cap) n = cap;
    if (n) {
        memcpy(out, t->body.at + t->body.taken, n);
        t->body.taken += n;
        return (int64_t)n;
    }
    return !t->done ? 0 : t->why ? -2 : -1;
}

static size_t give(const void *from, size_t len, uint8_t *out, size_t cap) {
    if (len && cap) memcpy(out, from, len < cap ? len : cap);
    return len;
}

size_t bn_cookies(uint64_t h, uint8_t *out, size_t cap) {
    return give(of(h)->cookies.at, of(h)->cookies.len, out, cap);
}

// Set only when the redirect was not followed.
size_t bn_location(uint64_t h, uint8_t *out, size_t cap) {
    char *url = NULL;
    curl_easy_getinfo(of(h)->easy, CURLINFO_REDIRECT_URL, &url);
    return give(url, url ? strlen(url) : 0, out, cap);
}

size_t bn_why(uint64_t h, uint8_t *out, size_t cap) {
    const char *why = of(h)->why ? of(h)->why : "";
    return give(why, strlen(why), out, cap);
}

void bn_close(uint64_t h) {
    Transfer *t = of(h);
    curl_multi_remove_handle(t->multi, t->easy);
    // Forgets the request, its headers and its body, but not the connections.
    curl_easy_reset(t->easy);
    pthread_mutex_lock(&spare_lock);
    int kept = spares < SPARES;
    if (kept) {
        spare[spares].easy = t->easy;
        spare[spares].multi = t->multi;
        spares++;
    }
    pthread_mutex_unlock(&spare_lock);
    if (!kept) {
        curl_easy_cleanup(t->easy);
        curl_multi_cleanup(t->multi);
    }
    curl_slist_free_all(t->headers);
    free(t->body.at);
    free(t->cookies.at);
    free(t);
}

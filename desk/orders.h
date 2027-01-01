// What the desktop asks for, with the numbers that media.blood and tray.blood read, and what every system has to answer to.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { MEDIA_NEXT = 1, MEDIA_PREVIOUS, MEDIA_TOGGLE, MEDIA_RESUME, MEDIA_PAUSE, MEDIA_SEEK, MEDIA_VOLUME, MEDIA_SHUFFLE, MEDIA_REPEAT, MEDIA_RAISE };

// The menu's items carry the same numbers. The last two are the wheel, not in the menu.
enum { TRAY_WINDOW = 1, TRAY_TOGGLE, TRAY_NEXT, TRAY_PREVIOUS, TRAY_QUIT, TRAY_LINE_A, TRAY_LINE_B, TRAY_LOVE, TRAY_MUTE, TRAY_LOUDER, TRAY_QUIETER };
#define TRAY_MENU { TRAY_WINDOW, TRAY_LINE_A, TRAY_TOGGLE, TRAY_NEXT, TRAY_PREVIOUS, TRAY_LOVE, TRAY_MUTE, TRAY_LINE_B, TRAY_QUIT }

uint64_t bd_media_open(const uint8_t *address, size_t n);
void bd_media_close(uint64_t h);
void bd_media_show(uint64_t h, const uint8_t *id, size_t id_n, const uint8_t *title, size_t title_n,
                   const uint8_t *album, size_t album_n, const uint8_t *artists, size_t artists_n,
                   const uint8_t *art, size_t art_n, const uint8_t *url, size_t url_n,
                   int32_t on, int32_t loading, uint64_t at_ms, uint64_t total_ms, float volume, int32_t shuffle, int32_t repeat);
int32_t bd_media_next(uint64_t h, uint64_t *num, float *level);

uint64_t bd_tray_open(const uint8_t *address, size_t n);
void bd_tray_close(uint64_t h);
int32_t bd_tray_fd(uint64_t h);
int32_t bd_tray_there(uint64_t h);
void bd_tray_show(uint64_t h, const uint8_t *title, size_t title_n, const uint8_t *words, size_t words_n, int32_t on, int32_t shown);
void bd_tray_volume(uint64_t h, int32_t percent);
int32_t bd_tray_next(uint64_t h);

void bd_notify(const uint8_t *address, size_t address_n, const uint8_t *title, size_t title_n, const uint8_t *body, size_t body_n,
               const uint8_t *art, size_t art_n);

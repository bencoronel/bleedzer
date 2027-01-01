// What the parts of the desk package share on Windows.
#pragma once
#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// A copy for Windows of n bytes of UTF-8. To free; NULL if it is not text.
WCHAR *bd_wide(const uint8_t *s, size_t n);
// The program's own icon. To destroy.
HICON bd_icon(void);

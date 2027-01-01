// That without sd-bus nothing opens and nothing breaks. `blood test` cannot tell: where it runs there is one. From the root:
// clang -std=c17 -D_GNU_SOURCE -Ddlopen=no_lib -o /tmp/nobus desk/{nobus_test,media,tray}.c && /tmp/nobus
#include "orders.h"
#include <stdio.h>

static int asked;
void *no_lib(const char *name, int how);
void *no_lib(const char *name, int how) { (void)name, (void)how; asked++; return NULL; }

int main(void) {
    const uint8_t *s = (const uint8_t *)"x";
    if (bd_media_open(s, 0) || bd_tray_open(s, 0)) return puts("it opened without a bus"), 1;
    bd_notify(s, 0, s, 1, s, 1, s, 1);
    if (asked != 2) return puts("each library is to be looked for, once"), 1;
    return puts("all passed"), 0;
}

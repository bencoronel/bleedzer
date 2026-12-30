// The tray icon (StatusNotifierItem) and its menu (com.canonical.dbusmenu) for the desk package, on sd-bus.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <systemd/sd-bus.h>

#define ITEM "/StatusNotifierItem"
#define MENU "/MenuBar"
#define WATCHER "org.kde.StatusNotifierWatcher"
#define SIDE 32
#define QUEUE 16

// In media.c.
sd_bus *bd_connect(const uint8_t *address, size_t n);

// The orders; the menu's items carry the same numbers.
enum { WINDOW = 1, TOGGLE, NEXT, PREVIOUS, QUIT, LINE_A, LINE_B, LOVE, MUTE, LOUDER, QUIETER }; // the last two are the wheel, not in the menu
static const int order_of[] = { WINDOW, LINE_A, TOGGLE, NEXT, PREVIOUS, LOVE, MUTE, LINE_B, QUIT };

typedef struct {
    sd_bus *bus;
    bool there, shown, on;
    char *title, *words; // the menu, a line each
    uint32_t revision;
    int queue[QUEUE];
    unsigned head, count;
    int wheel; // what has turned short of a notch
    int notch; // 1 on GNOME AppIndicator, 120 on Plasma
} tray;

static void push(tray *t, int order) {
    if (t->count < QUEUE) t->queue[(t->head + t->count++) % QUEUE] = order;
}

// Whether (x, y) is within `near` of the line from (ax, ay) to (bx, by).
static bool by_line(float x, float y, float ax, float ay, float bx, float by, float near) {
    float dx = bx - ax, dy = by - ay, at = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
    at = at < 0 ? 0 : at > 1 ? 1 : at;
    x -= ax + at * dx, y -= ay + at * dy;
    return x * x + y * y < near * near;
}

// The arm of the record player, from the middle of the record, `more` thicker.
static bool on_arm(float x, float y, float more) {
    return by_line(x, y, 10.7f, -12.9f, 9.7f, -2, 1.3f + more) || by_line(x, y, 9.7f, -2, 4.7f, 3.2f, 1.3f + more)
        || by_line(x, y, 10.7f, -12.9f, 10.7f, -12.8f, 2.6f + more);
}

// The drop of assets/icons/bleedzer-small.svg without its background, as ARGB in network order. The record is see-through but for
// its label, and there is a gap around the arm.
static int pixmap(sd_bus_message *r) {
    uint8_t px[SIDE * SIDE * 4] = { 0 };
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            int red = 0, arm = 0;
            for (int s = 0; s < 16; s++) {
                float fx = (float)x + ((float)(s % 4) + .5f) / 4 - SIDE / 2.f, fy = (float)y + ((float)(s / 4) + .5f) / 4 - 20.4f;
                float r = fx * fx + fy * fy, up = 1 + fy / 19.4f; // from 0 at the tip to 1 at the middle of the disc
                float half = 10.6f * up * (3 - up * up) / 2;
                bool in = fy > 0 ? r < 10.6f * 10.6f : up > 0 && (fx < 0 ? -fx : fx) < half;
                bool drop = in && (r < 3 * 3 || r > 8 * 8);
                if (on_arm(fx, fy, 0)) arm++;
                else red += drop && !on_arm(fx, fy, 1);
            }
            uint8_t *p = px + (y * SIDE + x) * 4;
            int hit = red + arm;
            if (!hit) continue;
            p[0] = (uint8_t)(hit * 255 / 16), p[1] = 255;
            p[2] = (uint8_t)((red * 61 + arm * 244) / hit), p[3] = (uint8_t)((red * 61 + arm * 236) / hit);
        }
    int e = sd_bus_message_open_container(r, 'a', "(iiay)");
    if (e >= 0) e = sd_bus_message_open_container(r, 'r', "iiay");
    if (e >= 0) e = sd_bus_message_append(r, "ii", SIDE, SIDE);
    if (e >= 0) e = sd_bus_message_append_array(r, 'y', px, sizeof px);
    if (e >= 0) e = sd_bus_message_close_container(r);
    return e < 0 ? e : sd_bus_message_close_container(r);
}

static int get_item(sd_bus *b, const char *p, const char *i, const char *name, sd_bus_message *r, void *u, sd_bus_error *e) {
    (void)b, (void)p, (void)i, (void)e;
    tray *t = u;
    if (!strcmp(name, "Category")) return sd_bus_message_append(r, "s", "ApplicationStatus");
    if (!strcmp(name, "Id")) return sd_bus_message_append(r, "s", "bleedzer");
    if (!strcmp(name, "Title")) return sd_bus_message_append(r, "s", "Bleedzer");
    if (!strcmp(name, "Status")) return sd_bus_message_append(r, "s", "Active");
    if (!strcmp(name, "IconName")) return sd_bus_message_append(r, "s", "");
    if (!strcmp(name, "WindowId")) return sd_bus_message_append(r, "i", 0);
    if (!strcmp(name, "ItemIsMenu")) return sd_bus_message_append(r, "b", 0);
    if (!strcmp(name, "Menu")) return sd_bus_message_append(r, "o", MENU);
    if (!strcmp(name, "IconPixmap")) return pixmap(r);
    int x = sd_bus_message_open_container(r, 'r', "sa(iiay)ss"); // ToolTip
    if (x >= 0) x = sd_bus_message_append(r, "sa(iiay)ss", "", 0, "Bleedzer", t->title ? t->title : "");
    return x < 0 ? x : sd_bus_message_close_container(r);
}

// A notch as Plasma counts it (120); GNOME's AppIndicator sends 1 per notch instead.
#define NOTCH 120

static int notch_of(sd_bus *bus) {
    sd_bus_message *r = NULL;
    int has = 0;
    if (sd_bus_call_method(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner", NULL, &r, "s", "org.gnome.Shell") >= 0) {
        sd_bus_message_read(r, "b", &has);
        sd_bus_message_unref(r);
    }
    return has ? 1 : NOTCH;
}

static int item_call(sd_bus_message *msg, void *u, sd_bus_error *e) {
    (void)e;
    tray *t = u;
    const char *name = sd_bus_message_get_member(msg), *way;
    int32_t turn;
    if (!strcmp(name, "Scroll")) {
        int x = sd_bus_message_read(msg, "is", &turn, &way);
        if (x < 0) return x;
        // Up is louder. The other way it starts afresh.
        if (!strcasecmp(way, "vertical")) {
            int step = t->notch > 0 ? t->notch : NOTCH;
            if ((turn < 0) != (t->wheel < 0)) t->wheel = 0;
            t->wheel += turn > step * QUEUE ? step * QUEUE : turn < -step * QUEUE ? -step * QUEUE : turn;
            for (; t->wheel >= step; t->wheel -= step) push(t, LOUDER);
            for (; t->wheel <= -step; t->wheel += step) push(t, QUIETER);
        }
    }
    else if (!strcmp(name, "Activate")) push(t, WINDOW);
    else if (!strcmp(name, "SecondaryActivate")) push(t, TOGGLE);
    return sd_bus_reply_method_return(msg, "");
}

// Line `k` of the words, in `out`; "" when there are not so many.
static const char *line(const tray *t, int k, char out[static 128]) {
    const char *from = t->words ? t->words : "";
    while (k-- > 0) from += strcspn(from, "\n"), from += *from == '\n';
    snprintf(out, 128, "%.*s", (int)strcspn(from, "\n"), from);
    return out;
}

static const char *label(const tray *t, int id, char out[static 128]) {
    switch (id) {
    case WINDOW: return line(t, t->shown ? 0 : 1, out);
    case TOGGLE: return line(t, t->on ? 2 : 3, out);
    case NEXT: return line(t, 4, out);
    case PREVIOUS: return line(t, 5, out);
    case QUIT: return line(t, 6, out);
    case LOVE: case MUTE: return line(t, 7 + id - LOVE, out);
    default: return NULL;
    }
}

static int props(const tray *t, sd_bus_message *r, int id) {
    if (id == 0) return sd_bus_message_append(r, "a{sv}", 1, "children-display", "s", "submenu");
    char text[128];
    const char *l = label(t, id, text);
    if (l && !*l) return sd_bus_message_append(r, "a{sv}", 1, "visible", "b", 0);
    return l ? sd_bus_message_append(r, "a{sv}", 1, "label", "s", l) : sd_bus_message_append(r, "a{sv}", 1, "type", "s", "separator");
}

static int put_item(const tray *t, sd_bus_message *r, int id) {
    int e = sd_bus_message_open_container(r, 'r', "ia{sv}av");
    if (e >= 0) e = sd_bus_message_append(r, "i", id);
    if (e >= 0) e = props(t, r, id);
    if (e >= 0) e = sd_bus_message_open_container(r, 'a', "v");
    for (size_t i = 0; id == 0 && e >= 0 && i < sizeof order_of / sizeof *order_of; i++) {
        e = sd_bus_message_open_container(r, 'v', "(ia{sv}av)");
        if (e >= 0) e = put_item(t, r, order_of[i]);
        if (e >= 0) e = sd_bus_message_close_container(r);
    }
    if (e >= 0) e = sd_bus_message_close_container(r);
    return e < 0 ? e : sd_bus_message_close_container(r);
}

static int menu_call(sd_bus_message *msg, void *u, sd_bus_error *e) {
    tray *t = u;
    const char *name = sd_bus_message_get_member(msg), *what;
    int32_t id = 0;
    if (!strcmp(name, "Event")) {
        int x = sd_bus_message_read(msg, "is", &id, &what);
        if (x < 0) return x;
        char text[128];
        const char *l = label(t, id, text);
        if (!strcmp(what, "clicked") && l && *l) push(t, id);
        return sd_bus_reply_method_return(msg, "");
    }
    if (!strcmp(name, "AboutToShow")) return sd_bus_reply_method_return(msg, "b", 0);
    sd_bus_message *r = NULL;
    int x = sd_bus_message_new_method_return(msg, &r);
    if (!strcmp(name, "GetLayout")) {
        char text[128];
        if (x >= 0) x = sd_bus_message_read(msg, "i", &id);
        if (x >= 0 && id != 0 && !label(t, id, text) && (id < LINE_A || id > LINE_B)) {
            sd_bus_message_unref(r);
            return sd_bus_error_set(e, SD_BUS_ERROR_INVALID_ARGS, "no such item");
        }
        if (x >= 0) x = sd_bus_message_append(r, "u", t->revision);
        if (x >= 0) x = put_item(t, r, id);
    } else { // GetGroupProperties; no ids means all of them
        const int32_t *ids = NULL;
        size_t n = 0;
        if (x >= 0) x = sd_bus_message_read_array(msg, 'i', (const void **)&ids, &n);
        n /= sizeof *ids;
        bool all = n == 0;
        if (all) n = sizeof order_of / sizeof *order_of;
        if (x >= 0) x = sd_bus_message_open_container(r, 'a', "(ia{sv})");
        for (size_t i = 0; x >= 0 && i < n; i++) {
            int one = all ? order_of[i] : ids[i];
            if (one < 0 || one > MUTE) continue;
            x = sd_bus_message_open_container(r, 'r', "ia{sv}");
            if (x >= 0) x = sd_bus_message_append(r, "i", one);
            if (x >= 0) x = props(t, r, one);
            if (x >= 0) x = sd_bus_message_close_container(r);
        }
        if (x >= 0) x = sd_bus_message_close_container(r);
    }
    if (x >= 0) x = sd_bus_send(NULL, r, NULL);
    sd_bus_message_unref(r);
    return x < 0 ? x : 1;
}

static int get_menu(sd_bus *b, const char *p, const char *i, const char *name, sd_bus_message *r, void *u, sd_bus_error *e) {
    (void)b, (void)p, (void)i, (void)u, (void)e;
    if (!strcmp(name, "Version")) return sd_bus_message_append(r, "u", 3);
    if (!strcmp(name, "IconThemePath")) return sd_bus_message_append(r, "as", 0);
    return sd_bus_message_append(r, "s", !strcmp(name, "Status") ? "normal" : "ltr");
}

#define METHOD(n, in, out, f) SD_BUS_METHOD(n, in, out, f, SD_BUS_VTABLE_UNPRIVILEGED)
#define ITEM_IS(n, t) SD_BUS_PROPERTY(n, t, get_item, 0, 0)
#define MENU_IS(n, t) SD_BUS_PROPERTY(n, t, get_menu, 0, SD_BUS_VTABLE_PROPERTY_CONST)

static const sd_bus_vtable item_table[] = {
    SD_BUS_VTABLE_START(0),
    METHOD("Activate", "ii", "", item_call), METHOD("SecondaryActivate", "ii", "", item_call),
    METHOD("ContextMenu", "ii", "", item_call), METHOD("Scroll", "is", "", item_call),
    ITEM_IS("Category", "s"), ITEM_IS("Id", "s"), ITEM_IS("Title", "s"), ITEM_IS("Status", "s"), ITEM_IS("IconName", "s"),
    ITEM_IS("WindowId", "i"), ITEM_IS("ItemIsMenu", "b"), ITEM_IS("Menu", "o"), ITEM_IS("IconPixmap", "a(iiay)"),
    ITEM_IS("ToolTip", "(sa(iiay)ss)"),
    SD_BUS_SIGNAL("NewToolTip", "", 0),
    SD_BUS_VTABLE_END,
};

static const sd_bus_vtable menu_table[] = {
    SD_BUS_VTABLE_START(0),
    METHOD("GetLayout", "iias", "u(ia{sv}av)", menu_call), METHOD("GetGroupProperties", "aias", "a(ia{sv})", menu_call),
    METHOD("Event", "isvu", "", menu_call), METHOD("AboutToShow", "i", "b", menu_call),
    MENU_IS("Version", "u"), MENU_IS("Status", "s"), MENU_IS("TextDirection", "s"), MENU_IS("IconThemePath", "as"),
    SD_BUS_SIGNAL("LayoutUpdated", "ui", 0),
    SD_BUS_VTABLE_END,
};

static int registered(sd_bus_message *r, void *u, sd_bus_error *e) {
    (void)e;
    ((tray *)u)->there = !sd_bus_message_is_method_error(r, NULL);
    return 0;
}

// The desktop's panel came, went or started again.
static int watcher_moved(sd_bus_message *r, void *u, sd_bus_error *e) {
    (void)e;
    tray *t = u;
    const char *name, *was, *is;
    if (sd_bus_message_read(r, "sss", &name, &was, &is) < 0) return 0;
    t->there = false;
    const char *me = NULL;
    if (*is && sd_bus_get_unique_name(t->bus, &me) >= 0)
        sd_bus_call_method_async(t->bus, NULL, WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem", registered, t, "s", me);
    return 0;
}

void bd_tray_close(uint64_t h) {
    tray *t = (tray *)(uintptr_t)h;
    sd_bus_flush_close_unref(t->bus);
    free(t->title);
    free(t->words);
    free(t);
}

// Returns 0 if there is no bus. Without a panel that takes icons, it waits for one.
uint64_t bd_tray_open(const uint8_t *address, size_t n) {
    tray *t = calloc(1, sizeof *t);
    if (!t) return 0;
    t->revision = 1;
    t->shown = true;
    t->bus = bd_connect(address, n);
    if (!t->bus || sd_bus_add_object_vtable(t->bus, NULL, ITEM, "org.kde.StatusNotifierItem", item_table, t) < 0
        || sd_bus_add_object_vtable(t->bus, NULL, MENU, "com.canonical.dbusmenu", menu_table, t) < 0
        || sd_bus_add_match(t->bus, NULL, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='" WATCHER "'",
                            watcher_moved, t) < 0) {
        bd_tray_close((uint64_t)(uintptr_t)t);
        return 0;
    }
    // Asked once and waited for, briefly: a window may only start hidden if the icon is there.
    sd_bus_set_method_call_timeout(t->bus, 1000000);
    t->notch = notch_of(t->bus);
    const char *me = NULL;
    int host = 0;
    if (sd_bus_get_property_trivial(t->bus, WATCHER, "/StatusNotifierWatcher", WATCHER, "IsStatusNotifierHostRegistered", NULL, 'b', &host) >= 0
        && host && sd_bus_get_unique_name(t->bus, &me) >= 0)
        t->there = sd_bus_call_method(t->bus, WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem", NULL, NULL, "s", me) >= 0;
    return (uint64_t)(uintptr_t)t;
}

int32_t bd_tray_fd(uint64_t h) { return sd_bus_get_fd(((tray *)(uintptr_t)h)->bus); }
int32_t bd_tray_there(uint64_t h) { return ((tray *)(uintptr_t)h)->there; }

void bd_tray_show(uint64_t h, const uint8_t *title, size_t n, const uint8_t *words, size_t m, int32_t on, int32_t shown) {
    tray *t = (tray *)(uintptr_t)h;
    char *next = strndup(n ? (const char *)title : "", n);
    if (next && (!t->title || strcmp(t->title, next))) {
        free(t->title);
        t->title = next;
        sd_bus_emit_signal(t->bus, ITEM, "org.kde.StatusNotifierItem", "NewToolTip", "");
    } else free(next);
    char *menu = strndup(m ? (const char *)words : "", m);
    bool said = menu && (!t->words || strcmp(t->words, menu));
    if (said) {
        free(t->words);
        t->words = menu;
    } else free(menu);
    if (said || t->on != (on != 0) || t->shown != (shown != 0)) {
        t->on = on != 0, t->shown = shown != 0;
        sd_bus_emit_signal(t->bus, MENU, "com.canonical.dbusmenu", "LayoutUpdated", "ui", ++t->revision, 0);
    }
    sd_bus_flush(t->bus);
}

// Plasma's own bar for the volume of a player, over the screen for a moment. Other desktops have none: nobody answers.
void bd_tray_volume(uint64_t h, int32_t percent) {
    tray *t = (tray *)(uintptr_t)h;
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(t->bus, &m, "org.kde.plasmashell", "/org/kde/osdService", "org.kde.osdService", "mediaPlayerVolumeChanged");
    if (r >= 0) r = sd_bus_message_append(m, "iss", percent, "Bleedzer", "bleedzer");
    if (r >= 0) r = sd_bus_message_set_expect_reply(m, 0);
    if (r >= 0) r = sd_bus_message_set_auto_start(m, 0);
    if (r >= 0) r = sd_bus_send(t->bus, m, NULL);
    if (r >= 0) sd_bus_flush(t->bus);
    sd_bus_message_unref(m);
}

// Serves what has arrived, without waiting, and hands over the next order, or 0.
int32_t bd_tray_next(uint64_t h) {
    tray *t = (tray *)(uintptr_t)h;
    int r;
    while ((r = sd_bus_process(t->bus, NULL)) > 0) {}
    if (r < 0) t->there = false; // the bus is gone
    sd_bus_flush(t->bus);
    if (!t->count) return 0;
    int order = t->queue[t->head];
    t->head = (t->head + 1) % QUEUE;
    t->count--;
    return order;
}

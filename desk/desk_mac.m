// The desktop on a Mac: the browser, the keychain, deezer://, the icon in the menu bar, the media keys and the
// notifications. The bell and the single instance are in desk.c.
#import <AppKit/AppKit.h>
#import <MediaPlayer/MediaPlayer.h>
#import <Security/Security.h>
#import <UserNotifications/UserNotifications.h>
#include "icon.h"
#include "orders.h"
#include <pthread.h>
#include <stdlib.h>

#if !__has_feature(objc_arc)
#error "needs -fobjc-arc"
#endif

int bd_wake_new(void);
void bd_wake_ring(int fd);
void bd_wake_clear(int fd);
void bd_hand(const char *message, size_t n);

#define QUEUE 16

static NSString *string(const uint8_t *s, size_t n) {
    return (n ? [[NSString alloc] initWithBytes:s length:n encoding:NSUTF8StringEncoding] : nil) ?: @"";
}

// --- The start, and the addresses that the system hands over

@interface BleedzerDoor : NSObject
@end
@implementation BleedzerDoor
- (void)starts:(NSNotification *)note {
    (void)note;
    [[NSAppleEventManager sharedAppleEventManager] setEventHandler:self andSelector:@selector(open:reply:) forEventClass:kInternetEventClass andEventID:kAEGetURL];
}
// It may carry the arl: never log it.
- (void)open:(NSAppleEventDescriptor *)event reply:(NSAppleEventDescriptor *)reply {
    (void)reply;
    const char *url = [event paramDescriptorForKeyword:keyDirectObject].stringValue.UTF8String;
    if (url && !strncmp(url, "deezer://", 9)) bd_hand(url, strlen(url));
}
@end
static BleedzerDoor *door;

void bd_framed(void) {}

void bd_lean(void) {
    @autoreleasepool {
        // The language is told as on Linux, unless it is already.
        NSString *speaks = [NSLocale.preferredLanguages.firstObject stringByReplacingOccurrencesOfString:@"-" withString:@"_"];
        if (speaks) setenv("LANG", speaks.UTF8String, 0);
        door = [[BleedzerDoor alloc] init];
        // Before, for an address that opens the program, and after, should AppKit have put its own there.
        for (NSNotificationName when in @[ NSApplicationWillFinishLaunchingNotification, NSApplicationDidFinishLaunchingNotification ])
            [NSNotificationCenter.defaultCenter addObserver:door selector:@selector(starts:) name:when object:nil];
    }
}

// The browser that the person has: `program` is for the others.
int32_t bd_spawn(const uint8_t *program, size_t program_n, const uint8_t *arg, size_t arg_n) {
    (void)program, (void)program_n;
    // Any other thing would be run.
    if (arg_n < 9 || memcmp(arg, "https://", 8)) return -1;
    @autoreleasepool {
        NSURL *url = [NSURL URLWithString:string(arg, arg_n)];
        return url && [NSWorkspace.sharedWorkspace openURL:url] ? 0 : -1;
    }
}

// --- The keychain

static NSMutableDictionary *key_of(const uint8_t *app, size_t app_n) {
    return [@{ (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword, (__bridge id)kSecAttrService: string(app, app_n), (__bridge id)kSecAttrAccount: @"arl" } mutableCopy];
}

// Its length, or -1 if there is none or it may not be read.
int64_t bd_key_load(const uint8_t *app, size_t app_n, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSMutableDictionary *key = key_of(app, app_n);
        key[(__bridge id)kSecReturnData] = @YES;
        CFTypeRef found = NULL;
        if (SecItemCopyMatching((__bridge CFDictionaryRef)key, &found) != errSecSuccess || !found) return -1;
        NSData *secret = (__bridge_transfer NSData *)found;
        if (secret.length > cap) return -1;
        memcpy(out, secret.bytes, secret.length);
        return (int64_t)secret.length;
    }
}

int32_t bd_key_save(const uint8_t *app, size_t app_n, const uint8_t *secret, size_t n) {
    @autoreleasepool {
        NSMutableDictionary *key = key_of(app, app_n);
        NSDictionary *value = @{ (__bridge id)kSecValueData: [NSData dataWithBytes:secret length:n] };
        OSStatus e = SecItemUpdate((__bridge CFDictionaryRef)key, (__bridge CFDictionaryRef)value);
        if (e == errSecItemNotFound) {
            [key addEntriesFromDictionary:value];
            e = SecItemAdd((__bridge CFDictionaryRef)key, NULL);
        }
        return e == errSecSuccess ? 0 : -1;
    }
}

int32_t bd_key_forget(const uint8_t *app, size_t app_n) {
    @autoreleasepool {
        OSStatus e = SecItemDelete((__bridge CFDictionaryRef)key_of(app, app_n));
        return e == errSecSuccess || e == errSecItemNotFound ? 0 : -1;
    }
}

// --- deezer://

#define BEFORE @"deezer-before" // who had it, while it is ours; "" if nobody

static NSString *holder(void) {
    return [NSWorkspace.sharedWorkspace URLForApplicationToOpenURL:[NSURL URLWithString:@"deezer://autolog"]].URLByStandardizingPath.path;
}

// The system may ask the person first.
static bool give_to(NSString *app) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block bool good = false;
    [NSWorkspace.sharedWorkspace setDefaultApplicationAtURL:[NSURL fileURLWithPath:app] toOpenURLsWithScheme:@"deezer"
                                          completionHandler:^(NSError *e) { good = !e; dispatch_semaphore_signal(done); }];
    return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 12 * NSEC_PER_SEC)) == 0 && good;
}

// Gives it back, unless the person has given it to another meanwhile. 0, or -1.
int32_t bd_link_back(void) {
    @autoreleasepool {
        NSUserDefaults *notes = NSUserDefaults.standardUserDefaults;
        NSString *before = [notes stringForKey:BEFORE], *us = NSBundle.mainBundle.bundleURL.URLByStandardizingPath.path;
        if (!before) return 0;
        // If nobody had it, it stays: a Mac only takes it back when the program is deleted.
        if (before.length && [holder() isEqualToString:us] && [NSFileManager.defaultManager fileExistsAtPath:before] && !give_to(before)) return -1;
        [notes removeObjectForKey:BEFORE];
        return 0;
    }
}

// Makes us the one that opens it. 0, -1, or -2 if the system still prefers another.
int32_t bd_link_take(void) {
    @autoreleasepool {
        // Only a bundle can have it.
        if (!NSBundle.mainBundle.bundleIdentifier) return -1;
        NSUserDefaults *notes = NSUserDefaults.standardUserDefaults;
        NSString *now = holder(), *us = NSBundle.mainBundle.bundleURL.URLByStandardizingPath.path;
        bool ours = [now isEqualToString:us];
        if (![notes stringForKey:BEFORE]) [notes setObject:now && !ours ? now : @"" forKey:BEFORE];
        if (ours || (give_to(us) && [holder() isEqualToString:us])) return 0;
        bd_link_back();
        return -2;
    }
}

// --- The icon in the menu bar

static const int order_of[] = TRAY_MENU;

// All in the main thread.
@interface BleedzerTray : NSObject {
@public
    NSStatusItem *item;
    NSString *said;
    int bell, queue[QUEUE];
    unsigned head, count;
}
@end
@implementation BleedzerTray
- (void)chosen:(NSMenuItem *)entry {
    if (count < QUEUE) queue[(head + count++) % QUEUE] = (int)entry.tag;
    bd_wake_ring(bell);
}
@end
#define TRAY(h) ((__bridge BleedzerTray *)(void *)(uintptr_t)(h))

static NSImage *picture(void) {
    uint8_t px[SIDE * SIDE * 4];
    icon_draw(px);
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:SIDE pixelsHigh:SIDE bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:SIDE * 4 bitsPerPixel:32];
    if (!rep) return nil;
    for (int i = 0; i < SIDE * SIDE; i++) memcpy(rep.bitmapData + 4 * i, px + 4 * i + 1, 3), rep.bitmapData[4 * i + 3] = px[4 * i];
    NSImage *image = [[NSImage alloc] initWithSize:NSMakeSize(18, 18)];
    [image addRepresentation:rep];
    return image;
}

uint64_t bd_tray_open(const uint8_t *address, size_t address_n) {
    (void)address, (void)address_n;
    @autoreleasepool {
        [NSApplication sharedApplication];
        BleedzerTray *t = [[BleedzerTray alloc] init];
        t->bell = bd_wake_new();
        t->item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        t->item.button.image = picture();
        t->item.button.accessibilityLabel = @"Bleedzer";
        return (uint64_t)(uintptr_t)(__bridge_retained void *)t;
    }
}

void bd_tray_close(uint64_t h) {
    @autoreleasepool {
        BleedzerTray *t = (__bridge_transfer BleedzerTray *)(void *)(uintptr_t)h;
        [NSStatusBar.systemStatusBar removeStatusItem:t->item];
    }
}

int32_t bd_tray_fd(uint64_t h) { return TRAY(h)->bell; }
int32_t bd_tray_there(uint64_t h) { return TRAY(h)->item.button.image != nil; }

void bd_tray_show(uint64_t h, const uint8_t *title, size_t title_n, const uint8_t *words, size_t words_n, int32_t on, int32_t shown) {
    @autoreleasepool {
        BleedzerTray *t = TRAY(h);
        NSString *song = string(title, title_n), *all = string(words, words_n);
        NSString *said = [NSString stringWithFormat:@"%d%d%@\n%@", on != 0, shown != 0, song, all];
        if ([said isEqualToString:t->said]) return;
        t->said = said;
        t->item.button.toolTip = song.length ? song : @"Bleedzer";
        NSArray<NSString *> *lines = [all componentsSeparatedByString:@"\n"];
        NSMenu *menu = [[NSMenu alloc] init];
        for (size_t i = 0; i < sizeof order_of / sizeof *order_of; i++) {
            int id = order_of[i];
            if (id == TRAY_LINE_A || id == TRAY_LINE_B) { [menu addItem:NSMenuItem.separatorItem]; continue; }
            NSUInteger at = id == TRAY_WINDOW ? (shown ? 0 : 1) : id == TRAY_TOGGLE ? (on ? 2 : 3) : id >= TRAY_LOVE ? 7 + (NSUInteger)(id - TRAY_LOVE) : (NSUInteger)id + 1;
            if (at >= lines.count || !lines[at].length) continue;
            NSMenuItem *entry = [[NSMenuItem alloc] initWithTitle:lines[at] action:@selector(chosen:) keyEquivalent:@""];
            entry.target = t;
            entry.tag = id;
            [menu addItem:entry];
        }
        t->item.menu = menu;
    }
}

void bd_tray_volume(uint64_t h, int32_t percent) { (void)h, (void)percent; }

int32_t bd_tray_next(uint64_t h) {
    BleedzerTray *t = TRAY(h);
    if (!t->count) { bd_wake_clear(t->bell); return 0; }
    int order = t->queue[t->head];
    t->head = (t->head + 1) % QUEUE;
    t->count--;
    return order;
}

// shortcut: without the cover, which the system wants in a file that it takes away; add it if it is missed.
void bd_notify(const uint8_t *address, size_t address_n, const uint8_t *title, size_t title_n, const uint8_t *body, size_t body_n,
               const uint8_t *art, size_t art_n) {
    (void)address, (void)address_n, (void)art, (void)art_n;
    // Outside a bundle, asking for the center ends the program.
    if (!NSBundle.mainBundle.bundleIdentifier) return;
    @autoreleasepool {
        UNMutableNotificationContent *what = [[UNMutableNotificationContent alloc] init];
        what.title = string(title, title_n);
        what.body = string(body, body_n);
        UNUserNotificationCenter *center = [UNUserNotificationCenter currentNotificationCenter];
        // It asks the person the first time only.
        [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert completionHandler:^(BOOL granted, NSError *e) {
            (void)e;
            if (granted) [center addNotificationRequest:[UNNotificationRequest requestWithIdentifier:@"song" content:what trigger:nil] withCompletionHandler:nil];
        }];
    }
}

// --- The media keys, and the song in the Control Center

typedef struct { int kind; uint64_t num; } order;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; // of the queue: the system presses from the main thread
static pthread_mutex_t song_mu = PTHREAD_MUTEX_INITIALIZER; // of what is shown: the cover comes from another
static order asked[QUEUE];
static unsigned first, waiting;

@interface BleedzerMedia : NSObject {
@public
    NSString *said; // what was last shown of the song, to say it once
    NSMutableDictionary *info;
    NSMutableArray *targets;
    bool on;
    uint64_t at_ms, total_ms, stamp;
}
@end
@implementation BleedzerMedia
@end
#define MEDIA(h) ((__bridge BleedzerMedia *)(void *)(uintptr_t)(h))

static void ask(int kind, uint64_t num) {
    pthread_mutex_lock(&mu);
    if (waiting < QUEUE) asked[(first + waiting++) % QUEUE] = (order){ kind, num };
    pthread_mutex_unlock(&mu);
}

static NSArray<MPRemoteCommand *> *commands(void) {
    MPRemoteCommandCenter *c = MPRemoteCommandCenter.sharedCommandCenter;
    return @[ c.nextTrackCommand, c.previousTrackCommand, c.togglePlayPauseCommand, c.playCommand, c.pauseCommand, c.changePlaybackPositionCommand ];
}

uint64_t bd_media_open(const uint8_t *address, size_t n) {
    (void)address, (void)n;
    @autoreleasepool {
        BleedzerMedia *m = [[BleedzerMedia alloc] init];
        m->targets = [NSMutableArray array];
        int kind = MEDIA_NEXT;
        for (MPRemoteCommand *c in commands()) {
            int which = kind++;
            [m->targets addObject:[c addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *event) {
                double to = which == MEDIA_SEEK ? ((MPChangePlaybackPositionCommandEvent *)event).positionTime : 0;
                ask(which, to > 0 ? (uint64_t)(to * 1000) : 0);
                return MPRemoteCommandHandlerStatusSuccess;
            }]];
        }
        return (uint64_t)(uintptr_t)(__bridge_retained void *)m;
    }
}

void bd_media_close(uint64_t h) {
    @autoreleasepool {
        BleedzerMedia *m = (__bridge_transfer BleedzerMedia *)(void *)(uintptr_t)h;
        NSArray<MPRemoteCommand *> *all = commands();
        for (NSUInteger i = 0; i < all.count; i++) [all[i] removeTarget:m->targets[i]];
        pthread_mutex_lock(&song_mu);
        m->said = nil; // a cover that is on its way comes too late
        pthread_mutex_unlock(&song_mu);
        MPNowPlayingInfoCenter.defaultCenter.nowPlayingInfo = nil;
        MPNowPlayingInfoCenter.defaultCenter.playbackState = MPNowPlayingPlaybackStateStopped;
    }
}

static void cover(BleedzerMedia *m, NSString *said, NSString *address) {
    if (![address hasPrefix:@"https://"]) return;
    [[NSURLSession.sharedSession dataTaskWithURL:[NSURL URLWithString:address] completionHandler:^(NSData *data, NSURLResponse *r, NSError *e) {
        (void)r;
        NSImage *image = data && !e ? [[NSImage alloc] initWithData:data] : nil;
        if (!image) return;
        MPMediaItemArtwork *art = [[MPMediaItemArtwork alloc] initWithBoundsSize:image.size requestHandler:^NSImage *(CGSize size) { (void)size; return image; }];
        pthread_mutex_lock(&song_mu);
        if ([m->said isEqualToString:said]) {
            m->info[MPMediaItemPropertyArtwork] = art;
            MPNowPlayingInfoCenter.defaultCenter.nowPlayingInfo = m->info;
        }
        pthread_mutex_unlock(&song_mu);
    }] resume];
}

void bd_media_show(uint64_t h, const uint8_t *id, size_t id_n, const uint8_t *title, size_t title_n,
                   const uint8_t *album, size_t album_n, const uint8_t *artists, size_t artists_n,
                   const uint8_t *art, size_t art_n, const uint8_t *url, size_t url_n,
                   int32_t on, int32_t loading, uint64_t at_ms, uint64_t total_ms, float volume, int32_t shuffle, int32_t repeat) {
    (void)url, (void)url_n, (void)volume, (void)shuffle, (void)repeat;
    @autoreleasepool {
        BleedzerMedia *m = MEDIA(h);
        bool has = id_n != 0, plays = has && on && !loading;
        NSString *by = [string(artists, artists_n) stringByReplacingOccurrencesOfString:@"\n" withString:@", "], *picture = string(art, art_n);
        NSString *said = [@[ string(id, id_n), string(title, title_n), string(album, album_n), by, picture ] componentsJoinedByString:@"\n"];
        uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000;
        pthread_mutex_lock(&song_mu);
        bool fresh = ![said isEqualToString:m->said];
        // The system carries it on by itself.
        uint64_t expected = m->at_ms + (m->on ? now - m->stamp : 0);
        bool jumped = at_ms > expected + 1500 || expected > at_ms + 1500;
        if (fresh || jumped || plays != m->on || total_ms != m->total_ms) {
            if (fresh) m->info = [@{ MPMediaItemPropertyTitle: string(title, title_n), MPMediaItemPropertyAlbumTitle: string(album, album_n), MPMediaItemPropertyArtist: by } mutableCopy];
            m->info[MPMediaItemPropertyPlaybackDuration] = @((double)total_ms / 1000);
            m->info[MPNowPlayingInfoPropertyElapsedPlaybackTime] = @((double)at_ms / 1000);
            m->info[MPNowPlayingInfoPropertyPlaybackRate] = @(plays ? 1.0 : 0.0);
            MPNowPlayingInfoCenter *center = MPNowPlayingInfoCenter.defaultCenter;
            center.nowPlayingInfo = has ? m->info : nil;
            center.playbackState = !has ? MPNowPlayingPlaybackStateStopped : plays ? MPNowPlayingPlaybackStatePlaying : MPNowPlayingPlaybackStatePaused;
            m->said = said, m->on = plays, m->at_ms = at_ms, m->total_ms = total_ms, m->stamp = now;
        }
        pthread_mutex_unlock(&song_mu);
        if (fresh && has) cover(m, said, picture);
    }
}

int32_t bd_media_next(uint64_t h, uint64_t *num, float *level) {
    (void)h;
    order o = { 0 };
    pthread_mutex_lock(&mu);
    if (waiting) {
        o = asked[first];
        first = (first + 1) % QUEUE;
        waiting--;
    }
    pthread_mutex_unlock(&mu);
    *num = o.num;
    *level = 0;
    return o.kind;
}

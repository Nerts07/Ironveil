// Shows a Windows game under its own name in the Dock, the app switcher and the menu bar, instead of "Wine".
//
// macOS takes the name of a program from its file, and Wine's one file runs every game. So `AppName.swift` lets macOS load
// this small library into Wine's programs (DYLD_INSERT_LIBRARIES). It changes the name only in memory. Wine's files stay
// as they are.
//
// The name is in IRONVEIL_APP_NAME. A game that Steam starts has its own: the name of its folder below steamapps\common.
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

static CFStringRef name;

// The Dock and the app switcher ask Launch Services. macOS has no public call to change a name there. Chromium and Java use
// this one. If a later macOS lacks it, only the name stays "wine".
static void tell_launch_services(CFNotificationCenterRef center, void* observer, CFNotificationName event, const void* object,
                                 CFDictionaryRef details) {
    (void)center, (void)observer, (void)event, (void)object, (void)details;
    void* services = dlopen(
        "/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/LaunchServices", RTLD_LAZY);
    if (!services) return;
    CFTypeRef (*current)(void) = (CFTypeRef(*)(void))dlsym(services, "_LSGetCurrentApplicationASN");
    OSStatus (*set)(int, CFTypeRef, CFStringRef, CFTypeRef, CFDictionaryRef*) =
        (OSStatus(*)(int, CFTypeRef, CFStringRef, CFTypeRef, CFDictionaryRef*))dlsym(services, "_LSSetApplicationInformationItem");
    const CFStringRef* key = (const CFStringRef*)dlsym(services, "_kLSDisplayNameKey");
    const CFTypeRef self = current ? current() : NULL;
    const int this_session = -2;
    if (self && set && key && *key) set(this_session, self, *key, name, NULL);
}

// Wine's programs get their Windows path as the first word.
static CFStringRef name_from_steam(int count, char** words) {
    static const char common[] = "\\steamapps\\common\\";
    const char* folder = count > 1 ? strcasestr(words[1], common) : NULL;
    if (!folder) return NULL;
    folder += sizeof common - 1;
    const char* end = strchr(folder, '\\');
    if (!end || end == folder) return NULL;
    return CFStringCreateWithBytes(NULL, (const UInt8*)folder, end - folder, kCFStringEncodingUTF8, false);
}

__attribute__((constructor)) static void start(int count, char** words) {
    const char* given = getenv("IRONVEIL_APP_NAME");
    if (!given || !*given) return;
    const CFBundleRef program = CFBundleGetMainBundle();
    const CFStringRef identifier = program ? CFBundleGetIdentifier(program) : NULL;
    if (!identifier || !CFEqual(identifier, CFSTR("org.winehq.wine"))) return;
    name = name_from_steam(count, words);
    if (!name) name = CFStringCreateWithCString(NULL, given, kCFStringEncodingUTF8);
    if (!name) return;

    // The menu bar reads this, once Wine opens its first window.
    CFMutableDictionaryRef info = (CFMutableDictionaryRef)CFBundleGetInfoDictionary(program);
    if (info) CFDictionarySetValue(info, CFSTR("CFBundleName"), name);
    // Launch Services knows the program only after this. Programs without windows never get here.
    CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), &name, tell_launch_services,
                                    CFSTR("NSApplicationDidFinishLaunchingNotification"), NULL,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
}

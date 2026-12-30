// Shows a Windows game under its own name in the Dock and the menu bar, instead of "wine" or "Mach9". For Wine for ARM64.
//
// Wine for ARM64 is an app, wine.app, and every Windows program runs as this app. The Dock takes the name of the app's folder.
// So each game gets a copy of the app under its own name. No file in it changes, because each one is signed. On APFS a copy
// shares its data with the original, so it takes almost no space.
//
// Only the Mac parts are copied, and all of them, or a program would load some of them twice. The Windows parts stay one for all,
// through links: Steam puts its overlay into a game with addresses of its own process, and they are only the same in both when
// both use the same files.
//
// Ironveil starts the first program from such a copy, and what a program starts comes from the same copy by itself. Only Steam
// needs help here, because its games shall have their own names: the ones of their folders below steamapps\common.
//
// The name is in IRONVEIL_APP_NAME, and the folder for the copies in IRONVEIL_APP_NAME_FOLDER. tools/app_name.c does the same for
// Wine with Rosetta. When something here fails, the program starts as before. A name is not worth a game that does not start.
#include <CoreFoundation/CoreFoundation.h>
#include <alloca.h>
#include <crt_externs.h>
#include <dirent.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <removefile.h>
#include <spawn.h>
#include <sys/clonefile.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <cstring>

#include "../replace_import.h"
#include "../steam_dock.h"
#include "mac.h"

namespace {

using Spawn = int (*)(pid_t*, const char*, const posix_spawn_file_actions_t*, const posix_spawnattr_t*, char* const*, char* const*);
Spawn macos_spawn;
char folder[PATH_MAX], own_name[NAME_MAX];

bool NameFromSteam(const char* program, char* name, size_t size) {
    static const char common[] = "\\steamapps\\common\\";
    const char* begin = strcasestr(program, common);
    if (!begin) return false;
    begin += sizeof common - 1;
    const char* const end = strchr(begin, '\\');
    if (!end || end == begin || static_cast<size_t>(end - begin) >= size) return false;
    snprintf(name, size, "%.*s", static_cast<int>(end - begin), begin);
    return *name != '.' && !strchr(name, '/');
}

bool EndsWith(const char* text, const char* end) {
    const size_t all = strlen(text), part = strlen(end);
    return all >= part && !strcmp(text + all - part, end);
}

// Copies a folder, but only links the folders for Windows in it.
bool CopyMacParts(const char* from, const char* to) {
    if (mkdir(to, 0755)) return false;
    DIR* const list = opendir(from);
    if (!list) return false;
    bool good = true;
    while (const dirent* const entry = good ? readdir(list) : nullptr) {
        const char* const name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char source[PATH_MAX], target[PATH_MAX], original[PATH_MAX];
        struct stat about;
        if (snprintf(source, sizeof source, "%s/%s", from, name) >= static_cast<int>(sizeof source) ||
            snprintf(target, sizeof target, "%s/%s", to, name) >= static_cast<int>(sizeof target) || lstat(source, &about))
            good = false;
        else if (EndsWith(name, "-windows") || !strcmp(name, "share"))
            good = realpath(source, original) && !symlink(original, target);
        else
            good = S_ISDIR(about.st_mode) ? CopyMacParts(source, target) : !clonefile(source, target, CLONE_NOFOLLOW);
    }
    closedir(list);
    return good;
}

// Finds or makes the copy of `app` with this name. Several programs may do this at the same moment, so it gets its place in one
// step, by a new name.
bool Copy(const char* app, const char* name, char* copy, size_t size) {
    char partial[PATH_MAX], from[PATH_MAX], to[PATH_MAX];
    if (snprintf(copy, size, "%s/%s.app", folder, name) >= static_cast<int>(size) ||
        snprintf(partial, sizeof partial, "%s/.partial-%d.app", folder, getpid()) >= static_cast<int>(sizeof partial) ||
        snprintf(from, sizeof from, "%s/Contents", app) >= static_cast<int>(sizeof from) ||
        snprintf(to, sizeof to, "%s/Contents", partial) >= static_cast<int>(sizeof to))
        return false;
    if (!access(copy, F_OK)) return true;
    if (!mkdir(partial, 0755) && CopyMacParts(from, to) && !rename(partial, copy)) return true;
    removefile(partial, nullptr, REMOVEFILE_RECURSIVE);
    return !access(copy, F_OK);
}

// Wine calls this in the new process, so it must stay simple.
int StartProgram(pid_t* pid, const char* path, const posix_spawn_file_actions_t* files, const posix_spawnattr_t* how, char* const* words, char* const* variables) {
    static const char inside[] = "/Contents/MacOS/wine";
    char name[NAME_MAX], app[PATH_MAX], copy[PATH_MAX], program[PATH_MAX];
    if (path && EndsWith(path, inside) && strlen(path) < sizeof app && words && words[0] && words[1] && NameFromSteam(words[1], name, sizeof name)) {
        // Apple's display of the frame rate is for the games, not for Steam's own windows. See PerformanceDisplay.swift.
        size_t count = 0;
        while (variables && variables[count]) ++count;
        char display[] = "MTL_HUD_ENABLED=1";
        char** const with_display = static_cast<char**>(alloca((count + 2) * sizeof(char*)));
        if (count) memcpy(with_display, variables, count * sizeof *variables);
        with_display[count] = display;
        with_display[count + 1] = nullptr;
        char* const* const mine = getenv("IRONVEIL_PERFORMANCE") ? with_display : variables;
        snprintf(app, sizeof app, "%.*s", static_cast<int>(strlen(path) - (sizeof inside - 1)), path);
        if (Copy(app, name, copy, sizeof copy) && snprintf(program, sizeof program, "%s%s", copy, inside) < static_cast<int>(sizeof program))
            macos_spawn(pid, program, files, how, words, mine);  // comes back only when it did not work
        return macos_spawn(pid, path, files, how, words, mine);
    }
    return macos_spawn(pid, path, files, how, words, variables);
}

void ImageLoaded(const mach_header* header, intptr_t slide) {
    Dl_info info;
    if (macos_spawn || !dladdr(header, &info) || !info.dli_fname || !EndsWith(info.dli_fname, "/ntdll.so")) return;
    macos_spawn = posix_spawn;
    if (ReplaceImport(reinterpret_cast<const mach_header_64*>(header), slide, "_posix_spawn", reinterpret_cast<void*>(StartProgram))) Say("names: ready");
    else fprintf(stderr, "ironveil: warn: names: this Wine is not known\n");
}

}  // namespace

void NamesStart() {
    const char *const given = getenv("IRONVEIL_APP_NAME"), *const place = getenv("IRONVEIL_APP_NAME_FOLDER");
    if (!given || !place || !*given || *given == '.' || strchr(given, '/') || strlcpy(own_name, given, sizeof own_name) >= sizeof own_name ||
        strlcpy(folder, place, sizeof folder) >= sizeof folder)
        return;
    _dyld_register_func_for_add_image(ImageLoaded);  // also for those that are there already

    char** const words = *_NSGetArgv();
    const int count = *_NSGetArgc();
    if (count < 1) return;
    // Wine 12 takes the starter's own name out of the words, so the program is the first or the second one.
    if (!words[0]) return;
    const char* const program = strchr(words[0], '\\') || count < 2 || !words[1] ? words[0] : words[1];
    char name[NAME_MAX];
    if (!NameFromSteam(program, name, sizeof name)) strlcpy(name, own_name, sizeof name);

    // The menu bar takes the name from here, once Wine opens its first window.
    auto* const about = const_cast<CFMutableDictionaryRef>(CFBundleGetInfoDictionary(CFBundleGetMainBundle()));
    const CFStringRef text = CFStringCreateWithCString(nullptr, name, kCFStringEncodingUTF8);
    if (about && text)
        for (const CFStringRef key : {CFSTR("CFBundleName"), CFSTR("CFBundleDisplayName")}) CFDictionarySetValue(about, key, text);
    if (text) CFRelease(text);
    steam_dock_start(program);
}

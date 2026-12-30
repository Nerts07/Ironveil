// Shows a Windows game under its own name in the Dock, the app switcher and the menu bar, instead of "wine".
//
// The Dock shows the name of the file that runs, and Wine's one small starter file runs every game. So `AppName.swift` lets
// macOS load this library into Wine's programs (DYLD_INSERT_LIBRARIES). Before Wine begins, it starts the same program once
// more, from a copy of the starter that has the name of the game. The copy is a clone, which takes almost no space, and a
// link beside it leads back to Wine. Wine's own files stay as they are.
//
// The name is in IRONVEIL_APP_NAME, and the folder for the copies in IRONVEIL_APP_NAME_FOLDER. A game that Steam starts has
// its own name: the one of its folder below steamapps\common.
//
// When something here fails, the program goes on as "wine". A name is not worth a game that does not start.
#include "gl_display_load.h"
#include "steam_dock.h"
#include <CoreFoundation/CoreFoundation.h>
#include <copyfile.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Wine's programs get their Windows path as the first word.
static bool name_from_steam(int count, char** words, char* name, size_t size) {
    static const char common[] = "\\steamapps\\common\\";
    const char* folder = count > 1 ? strcasestr(words[1], common) : NULL;
    if (!folder) return false;
    folder += sizeof common - 1;
    const char* end = strchr(folder, '\\');
    if (!end || end == folder || (size_t)(end - folder) >= size) return false;
    snprintf(name, size, "%.*s", (int)(end - folder), folder);
    return true;
}

// Each game in Steam can have settings of its own. IRONVEIL_GAMES has a line for each: the name of its folder, and then variables
// as NAME=VALUE, with tabs between them. An empty value removes a variable. SteamGames.swift writes it.
static void take_settings(const char* game) {
    const char* const given = getenv("IRONVEIL_GAMES");
    char *const copy = given ? strdup(given) : NULL, *lines = copy, *line;
    while (copy && (line = strsep(&lines, "\n"))) {
        const char* const folder = strsep(&line, "\t");
        if (strcasecmp(folder, game)) continue;
        for (char* name; (name = strsep(&line, "\t"));) {
            char* const value = strchr(name, '=');
            if (!value) continue;
            *value = 0;
            if (value[1]) setenv(name, value + 1, 1);
            else unsetenv(name);
        }
    }
    free(copy);
}

static bool same_content(const char* first, const char* second) {
    struct stat a, b;
    if (stat(first, &a) || stat(second, &b) || a.st_size != b.st_size || a.st_size > 1 << 20) return false;
    char* bytes = malloc(2 * (size_t)a.st_size + 1);
    if (!bytes) return false;
    const int files[2] = {open(first, O_RDONLY | O_CLOEXEC), open(second, O_RDONLY | O_CLOEXEC)};
    const bool read_both = files[0] >= 0 && files[1] >= 0 && read(files[0], bytes, a.st_size) == a.st_size &&
                           read(files[1], bytes + a.st_size, a.st_size) == a.st_size;
    const bool same = read_both && !memcmp(bytes, bytes + a.st_size, a.st_size);
    for (int i = 0; i < 2; ++i)
        if (files[i] >= 0) close(files[i]);
    free(bytes);
    return same;
}

// Makes <folder>/<name>/<name> and the link beside it. Several programs may do this at the same moment, so each part gets
// its place in one step, by a new name.
static bool prepare(const char* starter, const char* library, const char* home, const char* file, const char* link) {
    char partial[PATH_MAX], target[PATH_MAX];
    if (mkdir(home, 0755) && errno != EEXIST) return false;
    const ssize_t length = readlink(link, target, sizeof target - 1);
    if (length > 0) target[length] = 0;
    if (length <= 0 || strcmp(target, library)) {
        snprintf(partial, sizeof partial, "%s/.link-%d", home, getpid());
        unlink(partial);
        if (symlink(library, partial) || rename(partial, link)) return false;
    }
    if (same_content(starter, file)) return true;
    snprintf(partial, sizeof partial, "%s/.file-%d", home, getpid());
    unlink(partial);
    if (!copyfile(starter, partial, NULL, COPYFILE_CLONE) && !rename(partial, file)) return true;
    unlink(partial);
    return false;
}

__attribute__((constructor)) static void start(int count, char** words) {
    static const char mark[] = "IRONVEIL_APP_NAMED";
    const char* given = getenv("IRONVEIL_APP_NAME");
    const char* folder = getenv("IRONVEIL_APP_NAME_FOLDER");
    char name[NAME_MAX];
    if (!given || !folder) return;
    if (name_from_steam(count, words, name, sizeof name)) {
        // Metal reads this when the game asks for the graphics chip. Steam's own programs do not get it.
        if (getenv("IRONVEIL_PERFORMANCE")) setenv("MTL_HUD_ENABLED", "1", 1);
        take_settings(name);
    } else if (strlcpy(name, given, sizeof name) >= sizeof name) return;
    if (!*name || *name == '.' || strchr(name, '/')) return;

    // A program keeps its number when it starts itself again, and the programs it starts get others. So this can never
    // happen twice.
    char number[16];
    snprintf(number, sizeof number, "%d", getpid());
    const char* marked = getenv(mark);
    if (marked && !strcmp(marked, number)) {
        unsetenv(mark);
        // The menu bar takes the name for "Hide" and "Quit" from here, once Wine opens its first window.
        CFMutableDictionaryRef info = (CFMutableDictionaryRef)CFBundleGetInfoDictionary(CFBundleGetMainBundle());
        const CFStringRef text = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
        if (info && text) CFDictionarySetValue(info, CFSTR("CFBundleName"), text);
        if (text) CFRelease(text);
        if (count > 1) steam_dock_start(words[1]);
        gl_display_start();
        return;
    }

    // Wine's starter is the file `wine` beside ntdll.so. Nothing else is started again, such as Wine's server.
    char path[PATH_MAX], starter[PATH_MAX], library[PATH_MAX], home[PATH_MAX], file[PATH_MAX], link[PATH_MAX];
    uint32_t size = sizeof path;
    if (_NSGetExecutablePath(path, &size) || !realpath(path, starter)) return;
    char* slash = strrchr(starter, '/');
    if (!slash || strcmp(slash, "/wine")) return;
    if (snprintf(library, sizeof library, "%.*s/ntdll.so", (int)(slash - starter), starter) >= (int)sizeof library) return;
    if (access(library, R_OK)) return;
    if (snprintf(home, sizeof home, "%s/%s", folder, name) >= (int)sizeof home ||
        snprintf(file, sizeof file, "%s/%s", home, name) >= (int)sizeof file ||
        snprintf(link, sizeof link, "%s/ntdll.so", home) >= (int)sizeof link)
        return;
    if (!prepare(starter, library, home, file, link)) return;
    setenv(mark, number, 1);
    execv(file, words);
    unsetenv(mark);  // only when it did not work
}

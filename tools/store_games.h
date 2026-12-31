// The name of a game that Steam or the Epic Games launcher has started: the one of its folder. Shared by tools/app_name.c and
// tools/driver/names.cpp.
#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static inline bool name_from_store(const char* program, char* name, size_t size) {
    // Each store has one folder for all of its games. Epic keeps itself in there, too, and parts of Windows.
    static const char* const folders[] = {"\\steamapps\\common\\", "\\Epic Games\\"};
    static const char* const others[] = {"Launcher", "DirectXRedist", "GameInputRedist", "Epic Online Services"};
    char path[2048];
    if (!program || strlen(program) >= sizeof path) return false;
    strcpy(path, program);
    for (char* c = path; *c; ++c)
        if (*c == '/') *c = '\\';  // Epic starts programs with both
    for (size_t i = 0; i < sizeof folders / sizeof *folders; ++i) {
        const char* begin = strcasestr(path, folders[i]);
        if (!begin) continue;
        begin += strlen(folders[i]);
        const char* const end = strchr(begin, '\\');
        if (!end || end == begin || (size_t)(end - begin) >= size || *begin == '.') return false;
        snprintf(name, size, "%.*s", (int)(end - begin), begin);
        for (size_t k = 0; i == 1 && k < sizeof others / sizeof *others; ++k)
            if (!strcasecmp(name, others[k])) return false;
        return true;
    }
    return false;
}

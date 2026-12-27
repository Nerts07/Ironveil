#include "log.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <string>

namespace ironveil {
namespace {

int ReadLevel() {
    const char* wish = getenv("IRONVEIL_LOG");
    if (!wish) return static_cast<int>(LogLevel::kWarn);
    static constexpr const char* kNames[] = {"none", "error", "warn", "info"};
    for (int i = 0; i < 4; ++i)
        if (!strcmp(wish, kNames[i])) return i;
    return static_cast<int>(LogLevel::kWarn);
}

}  // namespace

void Log(LogLevel level, const char* format, ...) {
    static const int wanted = ReadLevel();
    if (static_cast<int>(level) > wanted) return;
    static constexpr const char* kNames[] = {"", "error", "warn", "info"};
    char text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    fprintf(stderr, "ironveil: %s: %s\n", kNames[static_cast<int>(level)], text);
}

HRESULT NotImplemented(const char* what) {
    static std::mutex mutex;  // protects the set below
    static std::set<std::string> known;
    try {
        const std::lock_guard lock(mutex);
        if (!known.insert(what).second) return E_NOTIMPL;
    } catch (...) {
        // Out of memory. Logging twice is better than not at all.
    }
    Log(LogLevel::kWarn, "%s is not implemented", what);
    return E_NOTIMPL;
}

}  // namespace ironveil

// The engine's log. IRONVEIL_LOG chooses how much: none, error, warn (the default) or info.
#pragma once
#include "windows_api.h"

namespace ironveil {

enum class LogLevel { kError = 1, kWarn, kInfo };

[[gnu::format(printf, 2, 3)]] void Log(LogLevel level, const char* format, ...);

// Logs that something is missing, once for each `what`, and returns E_NOTIMPL. A program must never believe that
// something worked when nothing happened.
HRESULT NotImplemented(const char* what);

}  // namespace ironveil

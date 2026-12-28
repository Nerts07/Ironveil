#pragma once
#include "windows.h"
inline HRESULT StringCchCopyA(char* target, size_t size, const char* source) { return strlcpy(target, source, size) < size ? S_OK : E_FAIL; }

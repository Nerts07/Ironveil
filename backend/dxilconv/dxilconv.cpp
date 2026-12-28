#include "dxilconv.h"

#include <windows.h>

#include <mutex>
#include <string>

#include "dxc/Support/Global.h"
#include "dxc/Support/WinIncludes.h"
#include "dxc/dxcapi.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MSFileSystem.h"

#include "DxbcConverter.h"

HRESULT CreateDxbcConverter(REFIID riid, LPVOID* ppv);  // in DxbcConverter.cpp

namespace {
int Convert(const void* dxbc, size_t size, void** dxil, size_t* dxil_size, char* message, size_t message_size) {
    static std::once_flag once;
    static HRESULT ready = E_FAIL;
    std::call_once(once, [] {  // what the DLL does on Windows when it is loaded
        ready = DxcInitThreadMalloc();
        if (FAILED(ready)) return;
        DxcSetThreadMallocToDefault();
        if (llvm::sys::fs::SetupPerThreadFileSystem()) ready = E_FAIL;
        DxcClearThreadMalloc();
    });
    *dxil = nullptr;
    *dxil_size = 0;
    if (message_size) message[0] = 0;
    if (FAILED(ready) || size > UINT32_MAX) return 1;
    DxcThreadMalloc memory(nullptr);
    CComPtr<IDxbcConverter> converter;
    HRESULT hr = CreateDxbcConverter(__uuidof(IDxbcConverter), reinterpret_cast<void**>(&converter));
    UINT32 result = 0;
    LPWSTR why = nullptr;
    if (SUCCEEDED(hr)) hr = converter->Convert(dxbc, static_cast<UINT32>(size), nullptr, dxil, &result, &why);
    if (why) {
        for (size_t i = 0; i + 1 < message_size && why[i]; ++i) message[i] = why[i] < 128 ? static_cast<char>(why[i]) : '?', message[i + 1] = 0;
        CoTaskMemFree(why);
    }
    if (FAILED(hr) && message_size && !message[0]) snprintf(message, message_size, "HRESULT 0x%08x", static_cast<unsigned>(hr));
    *dxil_size = result;
    return FAILED(hr);
}
}  // namespace

int dxilconv_convert(const void* dxbc, size_t size, void** dxil, size_t* dxil_size, char* message, size_t message_size) {
    try {
        return Convert(dxbc, size, dxil, dxil_size, message, message_size);
    } catch (...) {  // the converter catches its own. This is for what goes wrong around it, such as no memory
        if (message_size) snprintf(message, message_size, "an exception");
        *dxil = nullptr;
        return 1;
    }
}
void dxilconv_free(void* dxil) { CoTaskMemFree(dxil); }

// The Windows side of the Wine bridge: loads ironveil.so and sends every iv_call through Wine's unix call.
//
// Wine can load a Mac library by the path of its file. The library has to lie beside this DLL. The numbers and names
// below are internal to Wine. They were read from the source of the pinned version, 11.23.
#include <windows.h>
#include <winternl.h>

#include <cstdio>
#include <mutex>
#include <string>

#include "bridge.h"
#include "wine_call.h"

namespace {

using Dispatcher = LONG(WINAPI*)(UINT64 library, unsigned int entry, void* arguments);
using QueryMemory = LONG(WINAPI*)(HANDLE process, const void* address, int what, void* buffer, SIZE_T size, SIZE_T* used);
constexpr int kLoadUnixLibraryByName = 1002;  // MemoryWineLoadUnixLibByName
constexpr char kKnownWine[] = "11.23";

Dispatcher dispatch = nullptr;
UINT64 library = 0;

void Complain(const char* what, LONG status = 0) {
    fprintf(stderr, "ironveil: error: %s (0x%08lx)\n", what, static_cast<unsigned long>(status));
    fflush(stderr);
}

template <typename T>
T Find(HMODULE module, const char* name) {
    return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

void Connect() {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto version = Find<const char*(CDECL*)()>(ntdll, "wine_get_version");
    if (!version) return Complain("this is not Wine, and the engine needs macOS behind it");
    if (strcmp(version(), kKnownWine)) fprintf(stderr, "ironveil: warn: made for Wine %s, but this is %s\n", kKnownWine, version());

    // The path of this DLL, with the name of the Mac library.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Connect), &self);
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size())));
    path = L"\\??\\" + path.substr(0, path.find_last_of(L'\\') + 1) + L"ironveil.so";  // the full form that ntdll wants
    UNICODE_STRING name;
    name.Buffer = path.data();
    name.Length = static_cast<USHORT>(path.size() * sizeof(wchar_t));
    name.MaximumLength = static_cast<USHORT>(name.Length + sizeof(wchar_t));

    const auto query = Find<QueryMemory>(ntdll, "NtQueryVirtualMemory");
    const auto dispatcher = Find<Dispatcher*>(ntdll, "__wine_unix_call_dispatcher");  // a variable, not a function
    if (!query || !dispatcher) return Complain("this Wine has no unix calls");
    UINT64 loaded[2] = {};  // the library, and its table of functions
    const LONG status = query(GetCurrentProcess(), &name, kLoadUnixLibraryByName, loaded, sizeof loaded, nullptr);
    if (status < 0 || !loaded[1]) return Complain("ironveil.so could not be loaded from the folder of ironveil.dll", status);
    library = loaded[1];
    dispatch = *dispatcher;
}

}  // namespace

iv_status iv_call(uint32_t function, void* params) {
    static std::once_flag once;  // any thread may be the first
    std::call_once(once, Connect);
    if (!dispatch) return IV_ERROR_FAILED;
    iv_wine_call call = {function, 0, reinterpret_cast<uint64_t>(params)};
    const LONG status = dispatch(library, IV_WINE_ENTRY_CALL, &call);
    if (status <= IV_OK && status >= IV_ERROR_NOT_VISIBLE) return status;
    // Not one of ours. Wine gives its own number when the Mac side crashes, and goes on.
    char what[80];
    snprintf(what, sizeof what, "the Mac side crashed in function %u of the bridge", static_cast<unsigned>(function));
    Complain(what, status);
    return IV_ERROR_FAILED;
}

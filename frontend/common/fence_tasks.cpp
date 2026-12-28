#include "fence_tasks.h"

#ifdef _WIN32
#include <memory>

#include "log.h"

namespace ironveil {
namespace {

DWORD WINAPI Work(void*) {
    while (true) {
        iv_fence_next_params next = {};
        if (iv_call(IV_FENCE_NEXT, &next) != IV_OK) {
            Log(LogLevel::kError, "nobody watches the fences any more, so programs may wait forever");
            return 1;
        }
        const std::unique_ptr<std::function<void()>> task(reinterpret_cast<std::function<void()>*>(next.ticket));
        (*task)();
    }
}

// The thread runs until the program ends. So our DLL must stay, too, even when the program lets go of it.
bool Start() {
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Work), &pinned);
    const HANDLE thread = CreateThread(nullptr, 0, Work, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    return thread != nullptr;
}

}  // namespace

HRESULT WhenFenceReaches(iv_object fence, uint64_t value, std::function<void()> task) {
    static const bool started = Start();  // C++ lets only one thread do this
    if (!started) return E_OUTOFMEMORY;
    auto ticket = std::make_unique<std::function<void()>>(std::move(task));
    iv_fence_watch_params params = {fence, value, reinterpret_cast<uint64_t>(ticket.get())};
    if (const iv_status status = iv_call(IV_FENCE_WATCH, &params); status != IV_OK) return ToHresult(status);
    ticket.release();  // now it belongs to the thread
    return S_OK;
}

}  // namespace ironveil
#endif

// The Mac side of the Wine bridge. Together with the backend this becomes ironveil.so, which ironveil.dll loads.
#include "backend.h"
#include "wine_call.h"

namespace {

// Runs on the thread of the Windows program that called. The result is an iv_status, which has the size of the NTSTATUS
// that Wine expects and passes back unchanged.
int32_t Call(void* arguments) {
    const auto* call = static_cast<const iv_wine_call*>(arguments);
    return ironveil::metal::Dispatch(call->function, reinterpret_cast<void*>(call->params));
}

}  // namespace

// Wine looks for this name.
extern "C" {
using UnixEntry = int32_t (*)(void* arguments);
extern const UnixEntry __wine_unix_call_funcs[];
__attribute__((visibility("default"))) const UnixEntry __wine_unix_call_funcs[] = {Call};
}

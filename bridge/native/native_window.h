// Windows in native mode. A Direct3D program names its window with a number, the HWND. Without Wine there is nobody to
// hand out those numbers, so a test registers the layer of its Mac window here.
#pragma once
#include <cstdint>

namespace CA { class MetalLayer; }

namespace ironveil {

int32_t RegisterNativeWindow(CA::MetalLayer* layer);
void UnregisterNativeWindow(int32_t window);

}  // namespace ironveil

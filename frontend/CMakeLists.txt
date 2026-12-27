# Microsoft's headers assume other warning settings, so treat them as system headers.
add_library(directx_headers INTERFACE)
target_include_directories(directx_headers SYSTEM INTERFACE
  ${PROJECT_SOURCE_DIR}/third_party/DirectX-Headers/include
  ${PROJECT_SOURCE_DIR}/third_party/DirectX-Headers/include/wsl/stubs)

# The D3D12 and DXGI objects. They reach the GPU only through the bridge, so this must not link to Metal.
add_library(ironveil_frontend STATIC
  common/log.cpp
  d3d12/command_list.cpp d3d12/device.cpp d3d12/objects.cpp d3d12/root_signature.cpp
  dxgi/factory.cpp dxgi/swapchain.cpp)
target_include_directories(ironveil_frontend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ironveil_frontend PUBLIC directx_headers ironveil_bridge PRIVATE ironveil_common)

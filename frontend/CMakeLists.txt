# Microsoft's headers assume other warning settings, so treat them as system headers.
add_library(directx_headers INTERFACE)
target_include_directories(directx_headers SYSTEM INTERFACE ${PROJECT_SOURCE_DIR}/third_party/DirectX-Headers/include)
if(NOT WIN32)
  target_include_directories(directx_headers SYSTEM INTERFACE ${PROJECT_SOURCE_DIR}/third_party/DirectX-Headers/include/wsl/stubs)
endif()

# The D3D12 and DXGI objects. They reach the GPU only through the bridge, so this must not link to Metal.
add_library(ironveil_frontend STATIC
  common/log.cpp common/fence_tasks.cpp
  d3d12/command_list.cpp d3d12/device.cpp d3d12/objects.cpp d3d12/pipeline_library.cpp d3d12/descriptors.cpp d3d12/resource.cpp d3d12/root_signature.cpp
  dxgi/factory.cpp dxgi/output.cpp dxgi/swapchain.cpp)
target_include_directories(ironveil_frontend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ironveil_frontend PUBLIC directx_headers ironveil_bridge PRIVATE ironveil_common)

if(WIN32)
  # -static puts the C++ library into the DLL, so that no other files are needed.
  add_library(ironveil SHARED windows/exports.cpp windows/ironveil.def)
  target_link_libraries(ironveil PRIVATE ironveil_frontend ironveil_bridge_windows -static)
  target_sources(ironveil_frontend PRIVATE d3d11/on12_device.cpp d3d11/mullion.cpp)  # only for Unity, see docs/DECISIONS.md, 44
  # These three contain no code of ours, only the list of names in their .def file.
  foreach(name d3d11 d3d12 dxgi)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/${name}.c "typedef int nothing;\n")
    add_library(${name} SHARED ${CMAKE_CURRENT_BINARY_DIR}/${name}.c windows/${name}.def)
    target_link_options(${name} PRIVATE -static)
  endforeach()
  set_target_properties(ironveil d3d11 d3d12 dxgi PROPERTIES PREFIX "")
endif()

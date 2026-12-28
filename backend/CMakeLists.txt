# SYSTEM, so that our warning flags do not apply to Apple's headers.
add_library(metal_cpp STATIC metal/metal_cpp.cpp)
target_include_directories(metal_cpp SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/metal-cpp)
target_link_libraries(metal_cpp PUBLIC "-framework Foundation" "-framework Metal" "-framework QuartzCore")

# Apple's Metal shader converter is not in this repository. docs/ENVIRONMENT.md says how to get it.
set(IRONVEIL_SHADER_CONVERTER_DIR "${PROJECT_SOURCE_DIR}/build/tools/metal-shaderconverter" CACHE PATH
    "Folder with the include and lib folders of Apple's Metal shader converter")
set(converter_library ${IRONVEIL_SHADER_CONVERTER_DIR}/lib/libmetalirconverter.dylib)
if(NOT EXISTS ${converter_library})
  message(FATAL_ERROR "Apple's Metal shader converter is not in ${IRONVEIL_SHADER_CONVERTER_DIR}. See docs/ENVIRONMENT.md.")
endif()
add_library(metal_shader_converter SHARED IMPORTED)
set_target_properties(metal_shader_converter PROPERTIES
  IMPORTED_LOCATION ${converter_library}
  INTERFACE_INCLUDE_DIRECTORIES ${IRONVEIL_SHADER_CONVERTER_DIR}/include)

add_library(ironveil_shaders STATIC metal/shader_converter.cpp metal/shader_cache.cpp metal/shader_runtime.cpp)
target_include_directories(ironveil_shaders PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/metal)
target_compile_definitions(ironveil_shaders PUBLIC IR_RUNTIME_METALCPP)  # must be the same in every file
target_link_libraries(ironveil_shaders PUBLIC metal_cpp metal_shader_converter PRIVATE ironveil_common)

# Microsoft's converter for the older DXBC shaders, from scripts/build-dxilconv.sh. The engine also works without it.
set(IRONVEIL_DXILCONV_LIBRARY "${PROJECT_SOURCE_DIR}/build/dxilconv/own/libdxilconv.dylib" CACHE FILEPATH "Microsoft's converter from DXBC to DXIL")
if(EXISTS ${IRONVEIL_DXILCONV_LIBRARY})
  add_library(dxilconv SHARED IMPORTED GLOBAL)
  set_target_properties(dxilconv PROPERTIES IMPORTED_LOCATION ${IRONVEIL_DXILCONV_LIBRARY} INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/dxilconv)
  target_link_libraries(ironveil_shaders PRIVATE dxilconv)
  target_compile_definitions(ironveil_shaders PUBLIC IRONVEIL_HAS_DXILCONV)
else()
  message(STATUS "Without DXBC shaders, because ${IRONVEIL_DXILCONV_LIBRARY} is missing. See scripts/build-dxilconv.sh.")
endif()

# The engine's own shaders are built into the library, so that it needs no files beside it.
add_library(ironveil_backend STATIC
  metal/backend.cpp metal/command_encoder.cpp metal/compute.cpp metal/formats.cpp metal/kernels.cpp metal/pipeline.cpp metal/queries.cpp
  metal/watches.cpp
  metal/swapchain.cpp metal/layer.mm)
foreach(name present kernels)
  ironveil_add_metal_library(ironveil_backend metal/${name}.metal)
  add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${name}_metallib.inc
    COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_CURRENT_BINARY_DIR}/${name}.metallib
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/${name}_metallib.inc -P ${PROJECT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${name}.metallib ${PROJECT_SOURCE_DIR}/cmake/embed.cmake VERBATIM)
  target_sources(ironveil_backend PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/${name}_metallib.inc)
endforeach()
target_include_directories(ironveil_backend PUBLIC metal PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
set_source_files_properties(metal/layer.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_link_libraries(ironveil_backend PUBLIC ironveil_bridge ironveil_shaders "-framework QuartzCore" "-framework CoreGraphics" "-framework AppKit")

set_target_properties(metal_cpp ironveil_shaders ironveil_backend PROPERTIES OSX_ARCHITECTURES "${IRONVEIL_WINE_ARCHITECTURES}")

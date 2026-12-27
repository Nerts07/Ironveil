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

add_library(ironveil_shaders STATIC metal/shader_checksum.cpp metal/shader_converter.cpp metal/shader_runtime.cpp)
target_include_directories(ironveil_shaders PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/metal)
target_compile_definitions(ironveil_shaders PUBLIC IR_RUNTIME_METALCPP)  # must be the same in every file
target_link_libraries(ironveil_shaders PUBLIC metal_cpp metal_shader_converter)

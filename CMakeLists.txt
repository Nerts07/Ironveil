# The engine: Direct3D 12 on Metal. The Mac app in app/ has its own build, scripts/build-app.sh.
#
#   cmake -B build            (add -G Ninja if Ninja is installed)
#   cmake --build build
#   ctest --test-dir build --output-on-failure
#
# The Windows DLLs for Wine are a second build from the same files. scripts/build-wine.sh makes both and joins them.
cmake_minimum_required(VERSION 3.28)

set(CMAKE_OSX_DEPLOYMENT_TARGET 15.0 CACHE STRING "Oldest macOS to run on")
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Debug, Release or RelWithDebInfo" FORCE)
endif()
project(Ironveil LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_compile_options(-Wall -Wextra -Wpedantic -Werror)

if(WIN32)
  add_subdirectory(common)
  add_subdirectory(bridge)
  add_subdirectory(frontend)
  return()
endif()

enable_language(OBJCXX)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

# What goes into ironveil.so is built twice: Wine is an Intel program under Rosetta now, and will be an ARM one later.
set(IRONVEIL_WINE_ARCHITECTURES "x86_64;arm64" CACHE STRING "Processors to build the backend for")

# The Metal shader compiler is part of Xcode, not of the Command Line Tools. Use Xcode without changing xcode-select.
set(IRONVEIL_DEVELOPER_DIR "/Applications/Xcode.app/Contents/Developer" CACHE PATH "Xcode's developer folder")
execute_process(
  COMMAND ${CMAKE_COMMAND} -E env "DEVELOPER_DIR=${IRONVEIL_DEVELOPER_DIR}" xcrun --sdk macosx --find metal
  OUTPUT_VARIABLE metal_compiler OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE metal_missing ERROR_QUIET)
if(metal_missing)
  message(FATAL_ERROR "No Metal compiler in ${IRONVEIL_DEVELOPER_DIR}. Set IRONVEIL_DEVELOPER_DIR to Xcode's.")
endif()

# Compiles a .metal file to <name>.metallib in the build folder, for <target>.
function(ironveil_add_metal_library target source)
  get_filename_component(name ${source} NAME_WE)
  set(output ${CMAKE_CURRENT_BINARY_DIR}/${name}.metallib)
  add_custom_command(
    OUTPUT ${output}
    COMMAND ${CMAKE_COMMAND} -E env "DEVELOPER_DIR=${IRONVEIL_DEVELOPER_DIR}" xcrun --sdk macosx metal
            -Wall -Wextra -Werror -mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}
            -o ${output} ${CMAKE_CURRENT_SOURCE_DIR}/${source}
    DEPENDS ${source} COMMENT "Compiling ${source}" VERBATIM)
  target_sources(${target} PRIVATE ${output})
endfunction()

enable_testing()
add_subdirectory(common)
add_subdirectory(backend)
add_subdirectory(bridge)
add_subdirectory(frontend)
add_subdirectory(tests/native)

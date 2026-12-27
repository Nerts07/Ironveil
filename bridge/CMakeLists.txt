add_library(ironveil_bridge INTERFACE)
target_include_directories(ironveil_bridge INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

if(WIN32)
  # For ironveil.dll.
  add_library(ironveil_bridge_windows STATIC wine/bridge_windows.cpp)
  target_link_libraries(ironveil_bridge_windows PUBLIC ironveil_bridge)
  return()
endif()

# For native programs.
add_library(ironveil_bridge_native STATIC native/bridge_native.cpp)
target_include_directories(ironveil_bridge_native PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/native)
target_link_libraries(ironveil_bridge_native PUBLIC ironveil_bridge ironveil_backend)

# ironveil.so, the Mac library that ironveil.dll loads. It looks for Apple's converter in its own folder.
add_library(ironveil_unix MODULE wine/unix_library.cpp wine/wine_window.mm)
set_source_files_properties(wine/wine_window.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
set_target_properties(ironveil_unix PROPERTIES
  OUTPUT_NAME ironveil PREFIX "" SUFFIX ".so" CXX_VISIBILITY_PRESET hidden OBJCXX_VISIBILITY_PRESET hidden
  BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@loader_path" OSX_ARCHITECTURES "${IRONVEIL_WINE_ARCHITECTURES}")
# Only the table that Wine looks for. A game's process has other Mac libraries, which must not mix with ours.
target_link_options(ironveil_unix PRIVATE "LINKER:-exported_symbol,___wine_unix_call_funcs")
target_link_libraries(ironveil_unix PRIVATE ironveil_backend "-framework AppKit" "-framework ImageIO")

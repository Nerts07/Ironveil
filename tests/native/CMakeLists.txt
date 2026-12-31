add_library(native_window STATIC window.mm)
target_compile_options(native_window PRIVATE -fobjc-arc)
target_include_directories(native_window PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(native_window PUBLIC metal_cpp "-framework AppKit")

add_executable(metal_triangle metal_triangle.cpp)
ironveil_add_metal_library(metal_triangle triangle.metal)
set(dxil_folder ${PROJECT_SOURCE_DIR}/tests/shaders/compiled)
target_compile_definitions(metal_triangle PRIVATE
  TRIANGLE_METALLIB="${CMAKE_CURRENT_BINARY_DIR}/triangle.metallib" TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(metal_triangle PRIVATE native_window ironveil_shaders "-framework CoreGraphics" "-framework ImageIO")

# Each test runs with Metal validation on. "draws" uses the Metal shaders and "converted" those of a Windows program.
# "notices_mistakes" makes a mistake on purpose, to prove that validation is really watching.
foreach(case draws converted notices_mistakes)
  add_test(NAME metal_triangle_${case}
           COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/check_triangle.sh ${case} $<TARGET_FILE:metal_triangle> ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(metal_triangle_${case} PROPERTIES TIMEOUT 60)
endforeach()

add_executable(shader_converter_test shader_converter_test.cpp)
target_link_libraries(shader_converter_test PRIVATE ironveil_shaders ironveil_common)
add_test(NAME shader_converter COMMAND shader_converter_test ${dxil_folder})
set_tests_properties(shader_converter PROPERTIES TIMEOUT 60)

# Plays games by calculation only, against the plan that keeps input lag short.
add_executable(pacer_test pacer_test.cpp)
target_link_libraries(pacer_test PRIVATE ironveil_common)
add_test(NAME pacer COMMAND pacer_test)
add_executable(refresh_plan_test refresh_plan_test.cpp)
target_link_libraries(refresh_plan_test PRIVATE ironveil_common)
add_test(NAME refresh_plan COMMAND refresh_plan_test)

add_executable(trackpad_steps_test trackpad_steps_test.cpp)
target_link_libraries(trackpad_steps_test PRIVATE ironveil_common)
add_test(NAME trackpad_steps COMMAND trackpad_steps_test)

add_executable(store_games_test store_games_test.c)
target_include_directories(store_games_test PRIVATE ${PROJECT_SOURCE_DIR}/tools)
add_test(NAME store_games COMMAND store_games_test)

# The compiled shaders in the repository, in both formats, must match their source. Skipped on a Mac without DXC or Wine.
add_test(NAME compiled_shaders_are_current COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/check_compiled_shaders.sh)
set_tests_properties(compiled_shaders_are_current PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 2)

# Milestone 3: a program with only Direct3D 12 and DXGI calls, answered by our frontend, bridge and backend.
add_executable(d3d12_triangle ../triangle/d3d12_triangle.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_triangle PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_triangle PRIVATE native_window ironveil_frontend ironveil_bridge_native)

# Milestone 5: the textured cube, the same way.
add_executable(d3d12_cube ../cube/d3d12_cube.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_cube PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_cube PRIVATE native_window ironveil_frontend ironveil_bridge_native)

add_executable(compare_images compare_images.cpp)
target_link_libraries(compare_images PRIVATE "-framework CoreGraphics" "-framework ImageIO" "-framework CoreFoundation")

add_executable(check_snapshot check_snapshot.cpp)
target_link_libraries(check_snapshot PRIVATE "-framework CoreGraphics" "-framework ImageIO" "-framework CoreFoundation")

add_executable(d3d12_test d3d12_test.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_test PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_test PRIVATE native_window ironveil_frontend ironveil_bridge_native)

add_executable(d3d12_scene_test d3d12_scene_test.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_scene_test PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_scene_test PRIVATE native_window ironveil_frontend ironveil_bridge_native)

# Milestone 6: calculations, indirect commands and queries.
add_executable(d3d12_compute_test d3d12_compute_test.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_compute_test PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_compute_test PRIVATE native_window ironveil_frontend ironveil_bridge_native)

# Milestone 7: what Microsoft's samples needed.
add_executable(d3d12_draw_test d3d12_draw_test.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_draw_test PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_draw_test PRIVATE native_window ironveil_frontend ironveil_bridge_native)
add_executable(d3d12_basics_test d3d12_basics_test.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_basics_test PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_basics_test PRIVATE native_window ironveil_frontend ironveil_bridge_native)

add_executable(d3d12_memory_test d3d12_memory_test.cpp ../triangle/platform_native.cpp)
target_compile_definitions(d3d12_memory_test PRIVATE TRIANGLE_DXIL_FOLDER="${dxil_folder}")
target_link_libraries(d3d12_memory_test PRIVATE native_window ironveil_frontend ironveil_bridge_native)

foreach(case triangle cube test scene_test compute_test draw_test basics_test memory_test)
  add_test(NAME d3d12_${case} COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/check_d3d12.sh ${case} ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(d3d12_${case} PROPERTIES TIMEOUT 60)
  if(TARGET dxilconv)  # the same with shaders in the older format DXBC
    add_test(NAME d3d12_dxbc_${case} COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/check_d3d12.sh dxbc-${case} ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(d3d12_dxbc_${case} PROPERTIES TIMEOUT 60)
  endif()
endforeach()

# Milestone 4: the same programs as .exe files, on our own DLLs in Wine. Skipped on a Mac without Wine.
# "build" runs first and makes the .exe and .dll files for the others.
set(wine_cases build triangle cube test scene_test compute_test draw_test basics_test memory_test d3d11on12_test d3d11 light close)
if(TARGET dxilconv)
  list(APPEND wine_cases dxbc-cube dxbc-compute_test dxbc-draw_test dxbc-basics_test)
endif()
foreach(case ${wine_cases})
  add_test(NAME wine_${case} COMMAND ${PROJECT_SOURCE_DIR}/tests/wine/check_wine.sh ${case} ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(wine_${case} PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 2)
  if(case STREQUAL build)
    set_tests_properties(wine_${case} PROPERTIES FIXTURES_SETUP wine_files)
  else()
    set_tests_properties(wine_${case} PROPERTIES FIXTURES_REQUIRED wine_files)
  endif()
endforeach()

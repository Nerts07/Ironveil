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
target_link_libraries(shader_converter_test PRIVATE ironveil_shaders)
add_test(NAME shader_converter COMMAND shader_converter_test ${dxil_folder})
set_tests_properties(shader_converter PROPERTIES TIMEOUT 60)

# The compiled shaders in the repository must match their source. Skipped on a Mac without DXC or Wine.
add_test(NAME compiled_shaders_are_current COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/check_compiled_shaders.sh)
set_tests_properties(compiled_shaders_are_current PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 2)

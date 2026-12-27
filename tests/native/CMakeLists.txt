add_library(native_window STATIC window.mm)
target_compile_options(native_window PRIVATE -fobjc-arc)
target_include_directories(native_window PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(native_window PUBLIC metal_cpp "-framework AppKit")

add_executable(metal_triangle metal_triangle.cpp)
ironveil_add_metal_library(metal_triangle triangle.metal)
target_compile_definitions(metal_triangle PRIVATE TRIANGLE_METALLIB="${CMAKE_CURRENT_BINARY_DIR}/triangle.metallib")
target_link_libraries(metal_triangle PRIVATE native_window "-framework CoreGraphics" "-framework ImageIO")

# Each test runs with Metal validation on. The second one makes a mistake, to prove that validation is really watching.
foreach(case draws notices_mistakes)
  add_test(NAME metal_triangle_${case}
           COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/check_triangle.sh ${case} $<TARGET_FILE:metal_triangle> ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(metal_triangle_${case} PROPERTIES TIMEOUT 60)
endforeach()

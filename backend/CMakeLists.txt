# SYSTEM, so that our warning flags do not apply to Apple's headers.
add_library(metal_cpp STATIC metal/metal_cpp.cpp)
target_include_directories(metal_cpp SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/metal-cpp)
target_link_libraries(metal_cpp PUBLIC "-framework Foundation" "-framework Metal" "-framework QuartzCore")

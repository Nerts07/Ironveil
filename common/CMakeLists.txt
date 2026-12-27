# Code that both the frontend and the backend use. It knows neither Direct3D nor Metal.
add_library(ironveil_common STATIC shader_checksum.cpp)
target_include_directories(ironveil_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

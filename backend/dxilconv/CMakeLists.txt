# Builds Microsoft's DXBC converter for macOS, as a library beside the engine. This is a project of its own, because it takes
# minutes and never changes. scripts/build-dxilconv.sh calls it.
cmake_minimum_required(VERSION 3.20)
project(dxilconv CXX)
set(CMAKE_CXX_STANDARD 17)
set(source "${DXC_SOURCE}/projects/dxilconv")
file(GLOB libraries "${DXC_BUILD}/lib/*.a")
add_library(dxilconv SHARED dxilconv.cpp
  ${source}/lib/DxbcConverter/DxbcConverter.cpp ${source}/lib/DxbcConverter/DxbcUtil.cpp ${source}/lib/ShaderBinary/ShaderBinary.cpp
  ${source}/lib/DxilConvPasses/NormalizeDxil.cpp ${source}/lib/DxilConvPasses/ScopeNestedCFG.cpp ${source}/lib/DxilConvPasses/InitializePasses.cpp
  ${source}/lib/DxilConvPasses/ScopeNestInfo.cpp ${source}/lib/DxilConvPasses/DxilCleanup.cpp)
target_include_directories(dxilconv PRIVATE windows ${source}/include ${DXC_SOURCE}/include ${DXC_BUILD}/include ${HEADERS}/directx)
target_compile_definitions(dxilconv PRIVATE __STDC_CONSTANT_MACROS __STDC_FORMAT_MACROS __STDC_LIMIT_MACROS NDEBUG)
target_compile_options(dxilconv PRIVATE -w -fms-extensions -fvisibility=hidden)
target_link_libraries(dxilconv PRIVATE ${libraries} z)
target_link_options(dxilconv PRIVATE -Wl,-dead_strip -Wl,-exported_symbol,_dxilconv_convert -Wl,-exported_symbol,_dxilconv_free)
# For scripts/test-dxilconv.sh: converts one file.
add_executable(dxbc2dxil ../../tests/dxilconv/dxbc2dxil.cpp ../../common/shader_checksum.cpp)
target_compile_features(dxbc2dxil PRIVATE cxx_std_20)
target_include_directories(dxbc2dxil PRIVATE . ../../common)
target_link_libraries(dxbc2dxil PRIVATE dxilconv)

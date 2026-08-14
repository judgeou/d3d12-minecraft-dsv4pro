cmake_minimum_required(VERSION 3.20)
project(d3d12_minecraft CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  add_compile_options(/utf-8 /W3 /EHsc /bigobj /MP)
  # Link against the Windows SDK (auto-detected). Use static CRT for portability.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_executable(minecraft
  src/main.cpp
  src/app.cpp
  src/renderer.cpp
  src/world.cpp
  src/chunk.cpp
  src/player.cpp
  src/block.cpp
  src/noise.cpp
  src/texture_atlas.cpp
  src/png.cpp
  src/d3d12_core.cpp
)

target_include_directories(minecraft PRIVATE src)

target_link_libraries(minecraft
  d3d12
  dxgi
  d3dcompiler
  dxguid
  dcomp
  winmm
  user32
  gdi32
  shell32
)

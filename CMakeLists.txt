cmake_minimum_required(VERSION 3.22)
project(d3d12_minecraft CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  add_compile_options(/utf-8 /W3 /EHsc /bigobj /MP)
  # Link against the Windows SDK (auto-detected). Use static CRT for portability.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)

# Box3D (3D physics engine, vendored as a subdirectory). Because it is added
# as a subdirectory, PROJECT_IS_TOP_LEVEL is false inside it, so its samples /
# tests / benchmarks are not built -- only the core C17 static library.
add_subdirectory(third_party/box3d)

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
  src/debug_ui.cpp
  src/physics.cpp
  src/portal.cpp
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/imgui_impl_win32.cpp
  ${IMGUI_DIR}/imgui_impl_dx12.cpp
)

target_include_directories(minecraft PRIVATE src ${IMGUI_DIR} third_party/tinygltf/attic)

target_link_libraries(minecraft
  box3d::box3d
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

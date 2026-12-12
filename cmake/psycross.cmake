# Builds PsyCross (third_party/PsyCross) as static lib `psycross` using our own target
# (the upstream CMakeLists needs CMake 4.2, find_package(SDL2/OPENAL) and is not Emscripten-aware).
# Include after project(). Provides: psycross (STATIC), PSYCROSS_DIR.
set(PSYCROSS_DIR ${CMAKE_SOURCE_DIR}/third_party/PsyCross)

# Source patches live in platform/psycross-patches (applied to the submodule working tree, idempotent).
execute_process(COMMAND ${CMAKE_SOURCE_DIR}/platform/psycross-patches/apply.sh
                RESULT_VARIABLE _pc_patch_rc OUTPUT_VARIABLE _pc_patch_out ERROR_VARIABLE _pc_patch_out)
if(NOT _pc_patch_rc EQUAL 0)
  message(FATAL_ERROR "PsyCross patches failed:\n${_pc_patch_out}")
endif()

# 0 on wasm32/32-bit: P_TAG then matches the PSX layout (24-bit addr + 8-bit len, 4 bytes). Disables PGXP.
if(NOT DEFINED DIABLO_EXTENDED_PRIM_POINTERS)
  if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(DIABLO_EXTENDED_PRIM_POINTERS 0)
  else()
    set(DIABLO_EXTENDED_PRIM_POINTERS 1)
  endif()
endif()

file(GLOB_RECURSE _pc_c   ${PSYCROSS_DIR}/src/*.c ${PSYCROSS_DIR}/src/*.C)
file(GLOB_RECURSE _pc_cpp ${PSYCROSS_DIR}/src/*.cpp)
if(EMSCRIPTEN)
  # Emscripten provides GL; the desktop glad loader must not be built.
  list(FILTER _pc_c EXCLUDE REGEX "glad\\.c$")
endif()
if(DIABLO_LINK_GAME)
  # The game build replaces PsyCross' libcd (disc image + SDL stream thread) with platform/vcd and its
  # libapi (events/cards/file stubs, root counters) with platform/sdk_shim.c.
  list(FILTER _pc_c EXCLUDE REGEX "psx/(LIBCD|LIBAPI)\\.C$")
  list(FILTER _pc_cpp EXCLUDE REGEX "cd/PsyX_CDStream\\.cpp$")
endif()
set_source_files_properties(${_pc_c} PROPERTIES LANGUAGE C)

add_library(psycross STATIC ${_pc_c} ${_pc_cpp})
target_include_directories(psycross PUBLIC ${PSYCROSS_DIR}/include ${PSYCROSS_DIR}/include/psx)
target_include_directories(psycross PRIVATE ${PSYCROSS_DIR}/src)
target_compile_definitions(psycross PUBLIC USE_EXTENDED_PRIM_POINTERS=${DIABLO_EXTENDED_PRIM_POINTERS})
# Upstream C sources use static_assert without <assert.h>, and C++ needs 14+.
# libgpu.h uses static_assert in C: every C consumer (the game too) needs <assert.h> force-included.
target_compile_options(psycross PUBLIC "$<$<COMPILE_LANGUAGE:C>:SHELL:-include assert.h>")
target_compile_options(psycross PRIVATE
  $<$<COMPILE_LANGUAGE:C>:-std=gnu11>
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-c++11-narrowing> -w)
set_target_properties(psycross PROPERTIES CXX_STANDARD 17)

# Web renderer: 2 = WebGL1 / GLES2 (PsyCross default, verified), 3 = WebGL2 / GLES3 (experimental, patch 0002).
set(DIABLO_WEBGL_VERSION 2 CACHE STRING "OGLES_VERSION for the Emscripten build (2 or 3)")
if(EMSCRIPTEN)
  target_compile_options(psycross PUBLIC --use-port=sdl2)
  target_compile_definitions(psycross PUBLIC OGLES_VERSION=${DIABLO_WEBGL_VERSION})
  if(DIABLO_WEBGL_VERSION EQUAL 3)
    target_link_options(psycross PUBLIC -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFULL_ES3=1)
  endif()
  target_link_options(psycross PUBLIC --use-port=sdl2 -lopenal -sASYNCIFY -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=128MB)
else()
  find_package(SDL2 REQUIRED)
  find_package(OpenAL REQUIRED)
  target_link_libraries(psycross PUBLIC SDL2::SDL2 OpenAL::OpenAL)
endif()

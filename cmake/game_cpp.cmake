# Game C++ lane: recon/source/*.cpp + recon/psxsrc/*.cpp for wasm32 (Emscripten).
# Defines static library target `diablo_game_cpp`. Included by the top-level CMakeLists.txt.
# Keep in sync with tools/build_cpp_objs.sh.
set(DIABLO_RECON_DIR "${CMAKE_CURRENT_LIST_DIR}/../recon")
set(DIABLO_PORT_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/../port/include")

file(GLOB DIABLO_GAME_CPP_SOURCES CONFIGURE_DEPENDS
  "${DIABLO_RECON_DIR}/source/*.cpp"
  "${DIABLO_RECON_DIR}/psxsrc/*.cpp")

add_library(diablo_game_cpp STATIC ${DIABLO_GAME_CPP_SOURCES})

target_include_directories(diablo_game_cpp PUBLIC
  "${DIABLO_PORT_INCLUDE_DIR}"
  "${DIABLO_RECON_DIR}"
  "${DIABLO_RECON_DIR}/psxsrc"
  "${DIABLO_RECON_DIR}/source"
  "${DIABLO_RECON_DIR}/glibdev")

option(DIABLO_PORT_TRACE "Print boot milestones (PORT_TRACE)" ON)
target_compile_definitions(diablo_game_cpp PUBLIC DIABLO_PORT=1)
if(DIABLO_PORT_TRACE)
  target_compile_definitions(diablo_game_cpp PUBLIC DIABLO_PORT_TRACE=1)
endif()

# gnu++98 (gcc 2.7 era sources); plain char is signed on the MIPS game lane (-fsigned-char).
# -w: the decompilation is warning-noisy; -Wno-error=return-mismatch keeps one legacy `return;` in an int function a warning.
target_compile_options(diablo_game_cpp PRIVATE
  -std=gnu++98 -fsigned-char -w -Wno-error=return-mismatch
  -include "${DIABLO_PORT_INCLUDE_DIR}/port_prelude.h")
set_target_properties(diablo_game_cpp PROPERTIES CXX_STANDARD 98 CXX_EXTENSIONS ON)

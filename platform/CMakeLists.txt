# Host platform layer + final link of the Diablo wasm game (build-web/game/index.html).
# Included from the top level with -DDIABLO_LINK_GAME=ON (after cmake/game_cpp.cmake and game_c.cmake).
set(DIABLO_STAGE_DIR "${CMAKE_BINARY_DIR}/game/stage" CACHE PATH "Directory preloaded into the virtual file system (/cd)")
option(DIABLO_DEBUG_WASM "Build the game with -g, ASSERTIONS=2 and SAFE_HEAP=1" ON)

add_executable(diablo_game
  main.c
  vcd/vcd.c
  vcd/alias.c
  sdk_shim.c
  hostfs.c
  memcard_host.c
  nds_font.c
  settings.c
  dbg.c)
target_include_directories(diablo_game PRIVATE ${CMAKE_SOURCE_DIR}/port/shim vcd)
target_link_libraries(diablo_game PRIVATE diablo_game_cpp diablo_game_c psycross)

# PsyCross' own libcd (disc image reader / CD stream thread) is replaced by platform/vcd.
set_target_properties(diablo_game PROPERTIES LINKER_LANGUAGE CXX
  OUTPUT_NAME index SUFFIX ".html" RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/game)

if(EMSCRIPTEN)
  target_compile_options(diablo_game PRIVATE -O1 -g)
  set(_dbg "")
  if(DIABLO_DEBUG_WASM)
    set(_dbg -g -sASSERTIONS=2 -sSAFE_HEAP=1 -sSTACK_OVERFLOW_CHECK=2 --profiling-funcs)
  endif()
  target_link_options(diablo_game PRIVATE
    --shell-file ${CMAKE_SOURCE_DIR}/web/shell.html
    -sASYNCIFY -sASYNCIFY_STACK_SIZE=65536 -lidbfs.js
    -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=256MB -sSTACK_SIZE=1MB
    -sEXPORTED_RUNTIME_METHODS=ccall,cwrap
    -sERROR_ON_UNDEFINED_SYMBOLS=0 -sWARN_ON_UNDEFINED_SYMBOLS=1
    -sFORCE_FILESYSTEM=1 -Wl,--wrap=VSync -Wl,--wrap=ResetCallback -Wl,--wrap=PutDispEnv -Wl,--wrap=DrawOTag
    ${_dbg})
  # Game data staging: platform/vcd/stage_data.sh fills DIABLO_STAGE_DIR (LUMP.BIN, STREAM1.BIN, ...).
  if(EXISTS ${DIABLO_STAGE_DIR}/vcd.idx)
    target_link_options(diablo_game PRIVATE "SHELL:--preload-file ${DIABLO_STAGE_DIR}@/cd")
  else()
    message(STATUS "diablo_game: ${DIABLO_STAGE_DIR}/vcd.idx missing, build has no game data. Run platform/vcd/stage_data.sh")
  endif()
endif()

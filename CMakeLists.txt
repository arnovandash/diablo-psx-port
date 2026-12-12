cmake_minimum_required(VERSION 3.20)
project(diablo_psx_port C CXX)

option(DIABLO_LINK_GAME "Link the Diablo game sources (needs cmake/game_c.cmake, game_cpp.cmake)" OFF)
option(DIABLO_BUILD_SMOKE "Build platform/smoke PsyCross smoke test" ON)

include(cmake/psycross.cmake)

if(DIABLO_BUILD_SMOKE)
  add_subdirectory(platform/smoke)
endif()

if(DIABLO_LINK_GAME)
  if(EXISTS ${CMAKE_SOURCE_DIR}/cmake/game_cpp.cmake)
    include(cmake/game_cpp.cmake)
  endif()
  if(EXISTS ${CMAKE_SOURCE_DIR}/cmake/game_c.cmake)
    include(cmake/game_c.cmake)
  endif()
  add_subdirectory(platform)
endif()

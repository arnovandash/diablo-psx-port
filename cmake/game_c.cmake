# cmake/game_c.cmake -- the C layers of the Diablo PSX port as one static library: diablo_game_c
#
#   recon/glibdev   GLIB: GAL allocator, TASKER (Emscripten fibers under DIABLO_PORT), GSYS, GDEBUG, TICK, ...
#   recon/eaclib    EA library: async/CD file IO emulation hooks, memory manager, timers, ...
#   port/shim       C replacements for every recon/**/*.s hand-assembly file (GTE, ablock, crunch, EA block
#                   routines, textab, link options), hardware stubs (hw.h), gccrt, ddx_posix, tasker_fiber
#
# Include from the top level:   include(cmake/game_c.cmake)   then   target_link_libraries(app diablo_game_c)
# Tunables (cache variables):
#   DIABLO_WORK_RAM_BYTES      GAL arena size, default 16 MiB   (-> PORT_WORK_RAM_BYTES)
#   DIABLO_TASK_STACK_SCALE    TASKER fiber stack multiplier, default 4 (-> TSK_PORT_STACK_SCALE)
#   DIABLO_PSYCROSS_INCLUDE    PsyCross headers, default third_party/PsyCross/include
# Consumers must link with -sASYNCIFY (propagated here as an INTERFACE link option when building with
# Emscripten).  recon C is compiled -std=gnu89 -w (decompiled K&R style); shim C is gnu99 -Wall.

get_filename_component(DIABLO_PORT_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# 14 MiB: the arena (and so every primitive/OT) must stay below 0x1000000 because PsyCross primitive tags hold
# 24-bit addresses when USE_EXTENDED_PRIM_POINTERS=0 (static data below it is about 1 MiB).
set(DIABLO_WORK_RAM_BYTES 14680064 CACHE STRING "Size of the GAL work RAM arena in bytes")
set(DIABLO_TASK_STACK_SCALE 4 CACHE STRING "Multiplier applied to TASKER task stack sizes (fiber C stacks)")
set(DIABLO_PSYCROSS_INCLUDE "${DIABLO_PORT_ROOT}/third_party/PsyCross/include" CACHE PATH "PsyCross include dir")

set(_R "${DIABLO_PORT_ROOT}/recon")
set(_S "${DIABLO_PORT_ROOT}/port/shim")

set(DIABLO_GAME_C_RECON_SOURCES
    # glibdev (vrip.c is an empty translation unit under DIABLO_PORT; libc supplies vsprintf)
    ${_R}/glibdev/source/gal.c
    ${_R}/glibdev/source/gmain.c
    ${_R}/glibdev/source/gutils.c
    ${_R}/glibdev/source/tasker.c
    ${_R}/glibdev/source/tick.c
    ${_R}/glibdev/source/psx/gdebug.c
    ${_R}/glibdev/source/psx/gsys.c
    ${_R}/glibdev/source/psx/gtimsys.c
    ${_R}/glibdev/source/psx/vrip.c
    # eaclib (ddx.c is empty under DIABLO_PORT; see port/shim/ddx_posix.c)
    ${_R}/eaclib/abortmsg.c    ${_R}/eaclib/addtimer.c   ${_R}/eaclib/blockio.c    ${_R}/eaclib/cache.c
    ${_R}/eaclib/callback.c    ${_R}/eaclib/cdrom.c      ${_R}/eaclib/cdstream.c   ${_R}/eaclib/compact.c
    ${_R}/eaclib/ddx.c         ${_R}/eaclib/eac_async.c  ${_R}/eaclib/eac_fileio.c ${_R}/eaclib/exit.c
    ${_R}/eaclib/filename.c    ${_R}/eaclib/filesize.c   ${_R}/eaclib/filexist.c   ${_R}/eaclib/getcycle.c
    ${_R}/eaclib/inittmr.c     ${_R}/eaclib/iocoord.c    ${_R}/eaclib/loadcall.c   ${_R}/eaclib/loadfat.c
    ${_R}/eaclib/lock.c        ${_R}/eaclib/memman.c     ${_R}/eaclib/resize.c     ${_R}/eaclib/savegp.c
    ${_R}/eaclib/seekmsec.c    ${_R}/eaclib/stricmp.c    ${_R}/eaclib/systask.c    ${_R}/eaclib/textcrnt.c
    ${_R}/eaclib/timer.c       ${_R}/eaclib/validmem.c   ${_R}/eaclib/vars.c)

set(DIABLO_GAME_C_SHIM_SOURCES
    ${_S}/sigfix.c ${_S}/hw_stub.c ${_S}/gccrt.c ${_S}/ddx_posix.c ${_S}/tasker_fiber.c
    ${_S}/asm/gte_emu.c ${_S}/asm/gte.c ${_S}/asm/ablock.c ${_S}/asm/crunch.c
    ${_S}/asm/eaclib_asm.c ${_S}/asm/misc.c ${_S}/asm/textab.c)

# Replaced hand assembly (not compiled; listed for reference):
#   psxsrc/gte.s ablock.s crunch.s textab.s lnkopt.s overinfo.s gp.s replace.s boot.s map.s
#   eaclib/blkfill.s blkmov.s crc.s getm.s print.s nullfunc.s      glibdev/source/psx/gsysasm.s

add_library(diablo_game_c STATIC ${DIABLO_GAME_C_RECON_SOURCES} ${DIABLO_GAME_C_SHIM_SOURCES})

set_source_files_properties(${DIABLO_GAME_C_RECON_SOURCES} PROPERTIES COMPILE_OPTIONS "-std=gnu89;-w")
set_source_files_properties(${DIABLO_GAME_C_SHIM_SOURCES} PROPERTIES COMPILE_OPTIONS "-std=gnu99;-Wall;-Wno-unused-function")

target_compile_definitions(diablo_game_c PUBLIC DIABLO_PORT=1
    PRIVATE PORT_WORK_RAM_BYTES=${DIABLO_WORK_RAM_BYTES} TSK_PORT_STACK_SCALE=${DIABLO_TASK_STACK_SCALE})
target_compile_options(diablo_game_c PRIVATE -O2 "SHELL:-include ${DIABLO_PORT_ROOT}/port/include/port_c.h")
target_include_directories(diablo_game_c
    PUBLIC  ${DIABLO_PORT_ROOT} ${DIABLO_PORT_ROOT}/port/shim ${_R}
    PRIVATE ${_R}/psxsrc ${_R}/glibdev ${_R}/glibdev/source ${_R}/eaclib
            ${DIABLO_PSYCROSS_INCLUDE} ${DIABLO_PSYCROSS_INCLUDE}/psx)

if(EMSCRIPTEN)
    target_link_options(diablo_game_c INTERFACE -sASYNCIFY)
endif()

unset(_R)
unset(_S)

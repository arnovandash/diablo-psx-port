/* libpsycross.a excludes PsyCross' CD stream (cmake/psycross.cmake: the game build uses platform/vcd), but
 * PsyX_main.cpp still calls PsyX_CDStream_Stop() on shutdown. The game gets it from platform/sdk_shim.c. */
void PsyX_CDStream_Stop(void) { }

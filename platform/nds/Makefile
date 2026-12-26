# platform/nds/Makefile -- Cross-compile diablo_game_cpp + diablo_game_c for Nintendo DS (ARM946E-S)
# Run via: tools/nds-docker.sh make -C platform/nds libs -j8

REPO_ROOT := ../..
# Developer build (make DEV=1 rom): invincibility, one hit kills, stair teleport and level jumps.
DEV        ?= 0
ifeq ($(DEV),1)
BUILD_DIR := $(REPO_ROOT)/build-nds-dev
ROM_NAME  := diablo_nds_dev
else
BUILD_DIR := $(REPO_ROOT)/build-nds
ROM_NAME  := diablo_nds
endif
# Hunting build (make DEV=1 BOUNDS=1 rom): every index into a declared array is checked and each bad
# site is named once in boot.log. Bigger and slower; its own build folder.
BOUNDS     ?= 0
ifeq ($(BOUNDS),1)
BUILD_DIR := $(BUILD_DIR)-bounds
endif
OBJ_DIR   := $(BUILD_DIR)/obj

CC  := arm-none-eabi-gcc
CXX := arm-none-eabi-g++
AR  := arm-none-eabi-ar
AS  := arm-none-eabi-gcc
SIZE := arm-none-eabi-size

# Named in the first line of boot.log; tools/nds-docker.sh passes git's description.
BUILD_ID       ?= unknown

WORK_RAM_BYTES ?= 1048576
STACK_SCALE    ?= 2
# Bench profiling build: PROF_SAMPLES=4096 keeps a ring of interrupted PCs (1 kHz) for tools/nds_profile.py.
# Touch platform/nds/source/nds_main.c when changing it.
PROF_SAMPLES   ?= 0

ARCH_FLAGS := -march=armv5te -mtune=arm946e-s -mthumb-interwork
# -g: line numbers for tools/nds_symbols.py; debug sections are not part of the ROM
THUMB_FLAGS := $(ARCH_FLAGS) -mthumb -ffunction-sections -fdata-sections -g

COMMON_DEFS := -D__NDS__ -D__BLOCKSDS__ -DARM9 -DDIABLO_PORT=1 -DDIABLO_PORT_TRACE=1 \
               -DUSE_EXTENDED_PRIM_POINTERS=0 \
               -DPORT_BUILD_ID=\"$(BUILD_ID)\" \
               -DPORT_WORK_RAM_BYTES=$(WORK_RAM_BYTES) -DTSK_PORT_STACK_SCALE=$(STACK_SCALE)
ifeq ($(DEV),1)
COMMON_DEFS += -DDIABLO_PORT_DEV=1
endif
ifeq ($(BOUNDS),1)
BOUNDS_FLAGS := -fsanitize=bounds-strict
endif

CPP_INCLUDES := -I$(REPO_ROOT)/port/include \
                -I$(REPO_ROOT)/recon \
                -I$(REPO_ROOT)/recon/psxsrc \
                -I$(REPO_ROOT)/recon/source \
                -I$(REPO_ROOT)/recon/glibdev \
                -I$(REPO_ROOT)/third_party/PsyCross/include \
                -I$(REPO_ROOT)/third_party/PsyCross/include/psx \
                -I$(BLOCKSDS)/libs/libnds/include

C_INCLUDES := -I$(REPO_ROOT) \
              -I$(REPO_ROOT)/port/shim \
              -I$(REPO_ROOT)/recon \
              -I$(REPO_ROOT)/recon/psxsrc \
              -I$(REPO_ROOT)/recon/glibdev \
              -I$(REPO_ROOT)/recon/glibdev/source \
              -I$(REPO_ROOT)/recon/eaclib \
              -I$(REPO_ROOT)/third_party/PsyCross/include \
              -I$(REPO_ROOT)/third_party/PsyCross/include/psx \
              -I$(BLOCKSDS)/libs/libnds/include

CXXFLAGS := $(THUMB_FLAGS) $(COMMON_DEFS) $(CPP_INCLUDES) \
            $(BOUNDS_FLAGS) -std=gnu++98 -fsigned-char -fno-short-enums -Os -w -fpermissive -fno-exceptions -fno-rtti \
            -Ddaylight=diablo_daylight \
            -Wno-error=return-mismatch -include $(REPO_ROOT)/port/include/port_prelude.h

RECON_CFLAGS := $(THUMB_FLAGS) $(COMMON_DEFS) $(C_INCLUDES) \
                $(BOUNDS_FLAGS) -std=gnu89 -fsigned-char -fno-short-enums -Os -w \
                -Wno-error=implicit-function-declaration \
                -Wno-error=incompatible-pointer-types \
                -Wno-error=int-conversion \
                -include $(REPO_ROOT)/port/include/port_c.h

SHIM_CFLAGS := $(THUMB_FLAGS) $(COMMON_DEFS) $(C_INCLUDES) \
               -std=gnu99 -fno-short-enums -O2 -Wall -Wno-unused-function \
               -include $(REPO_ROOT)/port/include/port_c.h

ASMFLAGS := $(ARCH_FLAGS) $(COMMON_DEFS) -x assembler-with-cpp

CPP_SRCS := $(wildcard $(REPO_ROOT)/recon/source/*.cpp $(REPO_ROOT)/recon/psxsrc/*.cpp)

C_RECON_SRCS := \
    $(REPO_ROOT)/recon/glibdev/source/gal.c \
    $(REPO_ROOT)/recon/glibdev/source/gmain.c \
    $(REPO_ROOT)/recon/glibdev/source/gutils.c \
    $(REPO_ROOT)/recon/glibdev/source/tasker.c \
    $(REPO_ROOT)/recon/glibdev/source/tick.c \
    $(REPO_ROOT)/recon/glibdev/source/psx/gdebug.c \
    $(REPO_ROOT)/recon/glibdev/source/psx/gsys.c \
    $(REPO_ROOT)/recon/glibdev/source/psx/gtimsys.c \
    $(REPO_ROOT)/recon/glibdev/source/psx/vrip.c \
    $(REPO_ROOT)/recon/eaclib/abortmsg.c \
    $(REPO_ROOT)/recon/eaclib/addtimer.c \
    $(REPO_ROOT)/recon/eaclib/blockio.c \
    $(REPO_ROOT)/recon/eaclib/cache.c \
    $(REPO_ROOT)/recon/eaclib/callback.c \
    $(REPO_ROOT)/recon/eaclib/cdrom.c \
    $(REPO_ROOT)/recon/eaclib/cdstream.c \
    $(REPO_ROOT)/recon/eaclib/compact.c \
    $(REPO_ROOT)/recon/eaclib/ddx.c \
    $(REPO_ROOT)/recon/eaclib/eac_async.c \
    $(REPO_ROOT)/recon/eaclib/eac_fileio.c \
    $(REPO_ROOT)/recon/eaclib/exit.c \
    $(REPO_ROOT)/recon/eaclib/filename.c \
    $(REPO_ROOT)/recon/eaclib/filesize.c \
    $(REPO_ROOT)/recon/eaclib/filexist.c \
    $(REPO_ROOT)/recon/eaclib/getcycle.c \
    $(REPO_ROOT)/recon/eaclib/inittmr.c \
    $(REPO_ROOT)/recon/eaclib/iocoord.c \
    $(REPO_ROOT)/recon/eaclib/loadcall.c \
    $(REPO_ROOT)/recon/eaclib/loadfat.c \
    $(REPO_ROOT)/recon/eaclib/lock.c \
    $(REPO_ROOT)/recon/eaclib/memman.c \
    $(REPO_ROOT)/recon/eaclib/resize.c \
    $(REPO_ROOT)/recon/eaclib/savegp.c \
    $(REPO_ROOT)/recon/eaclib/seekmsec.c \
    $(REPO_ROOT)/recon/eaclib/stricmp.c \
    $(REPO_ROOT)/recon/eaclib/systask.c \
    $(REPO_ROOT)/recon/eaclib/textcrnt.c \
    $(REPO_ROOT)/recon/eaclib/timer.c \
    $(REPO_ROOT)/recon/eaclib/validmem.c \
    $(REPO_ROOT)/recon/eaclib/vars.c

C_SHIM_SRCS := \
    $(REPO_ROOT)/port/shim/sigfix.c \
    $(REPO_ROOT)/port/shim/hw_stub.c \
    $(REPO_ROOT)/port/shim/gccrt.c \
    $(REPO_ROOT)/port/shim/ddx_posix.c \
    $(REPO_ROOT)/port/shim/tasker_fiber.c \
    $(REPO_ROOT)/port/shim/asm/gte_emu.c \
    $(REPO_ROOT)/port/shim/asm/gte.c \
    $(REPO_ROOT)/port/shim/asm/ablock.c \
    $(REPO_ROOT)/port/shim/asm/crunch.c \
    $(REPO_ROOT)/port/shim/asm/eaclib_asm.c \
    $(REPO_ROOT)/port/shim/asm/misc.c \
    $(REPO_ROOT)/port/shim/asm/textab.c

ASM_SHIM_SRCS := $(REPO_ROOT)/port/shim/tasker_arm9.S

PLAT_NDS_SRCS := \
    $(REPO_ROOT)/platform/nds/source/nds_main.c \
    $(REPO_ROOT)/platform/nds/source/nds_gpu.c \
    $(REPO_ROOT)/platform/nds/source/nds_spu.c \
    $(REPO_ROOT)/platform/nds/source/nds_fmv.c \
    $(REPO_ROOT)/platform/nds/source/nds_touch.c \
    $(REPO_ROOT)/platform/nds/source/nds_report.c

PLAT_C_SRCS := \
    $(REPO_ROOT)/platform/nds/source/nds_psyq.c \
    $(REPO_ROOT)/platform/vcd/vcd.c \
    $(REPO_ROOT)/platform/vcd/alias.c \
    $(REPO_ROOT)/platform/hostfs.c \
    $(REPO_ROOT)/platform/memcard_host.c \
    $(REPO_ROOT)/platform/nds_font.c \
    $(REPO_ROOT)/platform/settings.c \
    $(REPO_ROOT)/platform/dbg.c

PLAT_INCLUDES := -I$(REPO_ROOT)/platform \
                 -I$(REPO_ROOT)/platform/vcd \
                 -I$(REPO_ROOT)/port/shim \
                 -I$(REPO_ROOT)/third_party/PsyCross/include \
                 -I$(REPO_ROOT)/third_party/PsyCross/include/psx

NDS_CFLAGS := $(THUMB_FLAGS) $(COMMON_DEFS) -DNDS_PROF_SAMPLES=$(PROF_SAMPLES) -I$(BLOCKSDS)/libs/libnds/include \
              -std=gnu11 -O2 -Wall -specs=$(BLOCKSDS)/sys/crts/ds_arm9.specs

PLAT_CFLAGS := $(THUMB_FLAGS) $(COMMON_DEFS) $(PLAT_INCLUDES) \
               -std=gnu11 -fno-short-enums -Dstatic_assert=_Static_assert -O2 -Wall -Wno-unused-function

CPP_OBJS := $(patsubst $(REPO_ROOT)/%.cpp,$(OBJ_DIR)/%.cpp.o,$(CPP_SRCS))
C_RECON_OBJS := $(patsubst $(REPO_ROOT)/%.c,$(OBJ_DIR)/%.c.o,$(C_RECON_SRCS))
C_SHIM_OBJS := $(patsubst $(REPO_ROOT)/%.c,$(OBJ_DIR)/%.c.o,$(C_SHIM_SRCS))
ASM_SHIM_OBJS := $(patsubst $(REPO_ROOT)/%.S,$(OBJ_DIR)/%.S.o,$(ASM_SHIM_SRCS))
PLAT_NDS_OBJS := $(patsubst $(REPO_ROOT)/%.c,$(OBJ_DIR)/%.c.o,$(PLAT_NDS_SRCS))
PLAT_C_OBJS := $(patsubst $(REPO_ROOT)/%.c,$(OBJ_DIR)/%.c.o,$(PLAT_C_SRCS))
PLAT_OBJS := $(PLAT_NDS_OBJS) $(PLAT_C_OBJS)

LIB_CPP := $(BUILD_DIR)/libdiablo_game_cpp.a
LIB_C   := $(BUILD_DIR)/libdiablo_game_c.a
ELF     := $(BUILD_DIR)/diablo_nds.elf
MAP     := $(BUILD_DIR)/diablo_nds.map
ROM     := $(BUILD_DIR)/$(ROM_NAME).nds
ARM7ELF := $(BLOCKSDS)/sys/arm7/main_core/arm7_maxmod.elf
NDSTOOL := $(BLOCKSDS)/tools/ndstool/ndstool
ICON    := $(BLOCKSDS)/sys/icon.gif

LDFLAGS := $(THUMB_FLAGS) -L$(BLOCKSDS)/libs/libnds/lib -L$(BLOCKSDS)/libs/maxmod/lib \
           -specs=$(BLOCKSDS)/sys/crts/ds_arm9.specs \
           -Wl,-Map,$(MAP) -Wl,--gc-sections -Wl,--no-enum-size-warning -Wl,-u,_exit,-u,gettimeofday \
           -Wl,--start-group $(PLAT_OBJS) $(LIB_CPP) $(LIB_C) -lmm9 -lnds9 -lstdc++ -lc -Wl,--end-group

.PHONY: all libs rom clean

all: rom

libs: $(LIB_CPP) $(LIB_C)
	@echo "=== libdiablo_game_cpp.a ==="
	@$(SIZE) --totals $(LIB_CPP) | tail -n 5
	@echo "=== libdiablo_game_c.a ==="
	@$(SIZE) --totals $(LIB_C) | tail -n 5

rom: $(ROM)
	@$(SIZE) $(ELF)
	@grep -E '\b__end__\b' $(MAP) | head -n 3

$(ROM): $(ELF)
	$(NDSTOOL) -c $@ -7 $(ARM7ELF) -9 $(ELF) -b $(ICON) "DIABLO PSX;NDS Port (M1B);diablo-psx-port"

$(ELF): $(PLAT_OBJS) $(LIB_CPP) $(LIB_C)
	$(CXX) -o $@ $(LDFLAGS)

$(LIB_CPP): $(CPP_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(LIB_C): $(C_RECON_OBJS) $(C_SHIM_OBJS) $(ASM_SHIM_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

# Hot game drawing code as ARM: on a DS Lite warm Thumb code runs at about half the speed of ARM
# (Frietje3D bench_08: pose 24.9 against 11.2 us). Costs a few KB of RAM.
ARM_GAME_OBJS := $(OBJ_DIR)/recon/psxsrc/block.cpp.o $(OBJ_DIR)/recon/psxsrc/primpool.cpp.o \
                 $(OBJ_DIR)/recon/source/lighting.cpp.o $(OBJ_DIR)/port/shim/asm/ablock.c.o
$(ARM_GAME_OBJS): CXXFLAGS += -marm
$(ARM_GAME_OBJS): SHIM_CFLAGS += -marm
# The map drawing (PrintMap and the passes over the visible map): speed over size.
$(OBJ_DIR)/recon/psxsrc/block.cpp.o: CXXFLAGS += -O2
# its ITCM part would not fit with the checks in
$(OBJ_DIR)/recon/psxsrc/block.cpp.o: CXXFLAGS += $(if $(filter 1,$(BOUNDS)),-fno-sanitize=bounds-strict)

$(OBJ_DIR)/%.cpp.o: $(REPO_ROOT)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/recon/%.c.o: $(REPO_ROOT)/recon/%.c
	@mkdir -p $(dir $@)
	$(CC) $(RECON_CFLAGS) -c $< -o $@

$(OBJ_DIR)/port/%.c.o: $(REPO_ROOT)/port/%.c
	@mkdir -p $(dir $@)
	$(CC) $(SHIM_CFLAGS) -c $< -o $@

$(OBJ_DIR)/platform/nds/source/nds_main.c.o: $(REPO_ROOT)/platform/nds/source/nds_main.c
	@mkdir -p $(dir $@)
	$(CC) $(NDS_CFLAGS) -c $< -o $@

# The display list walk and the texture cache run from ITCM (ITCM_CODE in the source) as ARM code.
$(OBJ_DIR)/platform/nds/source/nds_gpu.c.o: $(REPO_ROOT)/platform/nds/source/nds_gpu.c
	@mkdir -p $(dir $@)
	$(CC) $(NDS_CFLAGS) -marm -c $< -o $@

# The GTE (3D maths) emulation: the game's per-vertex hot path, in ITCM as ARM code.
$(OBJ_DIR)/port/shim/asm/gte_emu.c.o: $(REPO_ROOT)/port/shim/asm/gte_emu.c
	@mkdir -p $(dir $@)
	$(CC) $(SHIM_CFLAGS) -marm -fno-function-sections -c $< -o $@
	arm-none-eabi-objcopy --rename-section .text=.itcm $@

$(OBJ_DIR)/platform/nds/source/nds_fmv.c.o: $(REPO_ROOT)/platform/nds/source/nds_fmv.c
	@mkdir -p $(dir $@)
	$(CC) $(NDS_CFLAGS) -c $< -o $@

$(OBJ_DIR)/platform/nds/source/nds_touch.c.o: $(REPO_ROOT)/platform/nds/source/nds_touch.c
	@mkdir -p $(dir $@)
	$(CC) $(NDS_CFLAGS) -c $< -o $@

$(OBJ_DIR)/platform/nds/source/nds_report.c.o: $(REPO_ROOT)/platform/nds/source/nds_report.c
	@mkdir -p $(dir $@)
	$(CC) $(NDS_CFLAGS) -c $< -o $@

# nds_main.c carries the build line of boot.log: compile it every time.
.PHONY: FORCE
$(OBJ_DIR)/platform/nds/source/nds_main.c.o: FORCE

# The SPU mixer runs per output sample: compile it as ARM code, not Thumb.
$(OBJ_DIR)/platform/nds/source/nds_spu.c.o: $(REPO_ROOT)/platform/nds/source/nds_spu.c
	@mkdir -p $(dir $@)
	$(CC) $(NDS_CFLAGS) -marm -I$(BLOCKSDS)/libs/maxmod/include -I$(REPO_ROOT)/third_party/PsyCross/include/psx -c $< -o $@

$(OBJ_DIR)/platform/%.c.o: $(REPO_ROOT)/platform/%.c
	@mkdir -p $(dir $@)
	$(CC) $(PLAT_CFLAGS) -c $< -o $@

$(OBJ_DIR)/%.S.o: $(REPO_ROOT)/%.S
	@mkdir -p $(dir $@)
	$(AS) $(ASMFLAGS) -c $< -o $@

clean:
	rm -rf $(OBJ_DIR) $(LIB_CPP) $(LIB_C) $(ELF) $(MAP) $(ROM)

# Wii build of cps2recomp's core (Super Puzzle Fighter II Turbo). Run from the repo root:  make -C wii
# needs devkitPPC (DEVKITPPC, DEVKITPRO) and "pacman -S ppc-zlib"
ifeq ($(strip $(DEVKITPPC)),)
$(error DEVKITPPC is not set)
endif
GAME    ?= puzzle_fighter
ROOT    := $(abspath ..)
OUT     := $(abspath build-$(GAME))
CXX     := $(DEVKITPPC)/bin/powerpc-eabi-g++
CC      := $(DEVKITPPC)/bin/powerpc-eabi-gcc
ELF2DOL := $(DEVKITPRO)/tools/bin/elf2dol
MACHDEP := -DGEKKO -mrvl -mcpu=750 -meabi -mhard-float
INC     := -I$(OUT) -I$(ROOT) -I$(ROOT)/runtime -I$(ROOT)/machine -I$(ROOT)/video -I$(ROOT)/sound -I$(ROOT)/third_party \
           -I$(ROOT)/recomp-common -I$(ROOT)/games/$(GAME) -I$(DEVKITPRO)/libogc/include -I$(DEVKITPRO)/portlibs/ppc/include
OPT     ?= -O2
# OPT is for the recompiled game code (huge: -Os keeps more of it in the 32 KB instruction cache); ENGINE_OPT for the rest, the emulated
# hardware's hot loops (tile decoding, QSound, the GX conversion), which are small and want speed. FILEOPT is set per file below.
ENGINE_OPT ?= -O2
FILEOPT  = $(ENGINE_OPT)
COMMON  := -g -fsigned-char -w $(MACHDEP) $(INC)
CXXFLAGS := -std=gnu++20 $(COMMON)
CFLAGS  := -std=gnu11 $(COMMON) -DZ7_PPMD_SUPPORT -DZ7_EXTRACT_ONLY
LDFLAGS := -g $(MACHDEP) -L$(DEVKITPRO)/libogc/lib/wii -L$(DEVKITPRO)/portlibs/ppc/lib
LIBS    := -lfat -lwiiuse -lbte -logc -lz -lm

GEN  := $(ROOT)/work/$(GAME)/gen
GENSRC := $(wildcard $(GEN)/native_*.cpp) $(wildcard $(GEN)/z80_*.cpp)
ifneq ($(strip $(GENSRC)),)
CXXFLAGS += -DCPS2_NATIVE=1 -I$(GEN)
else
NOGEN := $(addprefix $(ROOT)/runtime/,no_blocks.cpp no_z80_blocks.cpp)
endif
CORE := $(wildcard $(ROOT)/machine/*.cpp) $(wildcard $(ROOT)/video/*.cpp) $(wildcard $(ROOT)/sound/*.cpp) \
        $(addprefix $(ROOT)/runtime/,recomp.cpp recomp_z80.cpp game.cpp guest.cpp spare.cpp board.cpp) $(NOGEN) $(GENSRC) \
        $(ROOT)/third_party/ymfm_opm.cpp $(ROOT)/recomp-common/settings.cpp $(ROOT)/recomp-common/archive.cpp
LZMA := $(addprefix $(ROOT)/recomp-common/lzma/,$(addsuffix .c,7zAlloc 7zArcIn 7zBuf 7zCrc 7zCrcOpt 7zDec 7zStream Bcj2 Bra Bra86 BraIA64 CpuArch Delta Lzma2Dec LzmaDec Ppmd7 Ppmd7Dec))
WII  := main_wii.cpp mem2.cpp wii_audio.cpp gx_scene.cpp
OBJS := $(patsubst $(ROOT)/%.cpp,$(OUT)/%.o,$(CORE)) $(patsubst $(ROOT)/%.c,$(OUT)/%.o,$(LZMA)) $(patsubst %.cpp,$(OUT)/wii/%.o,$(WII))

GENOBJS := $(patsubst $(ROOT)/%.cpp,$(OUT)/%.o,$(GENSRC))
$(GENOBJS): FILEOPT = $(OPT)

all: $(OUT)/boot.dol
$(OUT)/game_info.h: $(ROOT)/games/$(GAME)/game.cfg
	@mkdir -p $(OUT) && cd $(ROOT) && python3 tools/gamecfg.py --header $@ $(GAME)
$(OUT)/%.o: $(ROOT)/%.cpp | $(OUT)/game_info.h
	@mkdir -p $(dir $@) && echo CXX $(notdir $<) && $(CXX) $(FILEOPT) $(CXXFLAGS) -MMD -c $< -o $@
$(OUT)/%.o: $(ROOT)/%.c | $(OUT)/game_info.h
	@mkdir -p $(dir $@) && echo CC $(notdir $<) && $(CC) $(FILEOPT) $(CFLAGS) -MMD -c $< -o $@
$(OUT)/wii/%.o: %.cpp | $(OUT)/game_info.h
	@mkdir -p $(dir $@) && echo CXX $(notdir $<) && $(CXX) $(FILEOPT) $(CXXFLAGS) -MMD -c $< -o $@
$(OUT)/cps2.elf: $(OBJS)
	@echo LINK && $(CXX) $(LDFLAGS) $(OBJS) $(LIBS) -o $@
$(OUT)/boot.dol: $(OUT)/cps2.elf
	@$(ELF2DOL) $< $@ && ls -l $@
clean:
	rm -rf $(OUT)
-include $(shell find $(OUT) -name '*.d' 2>/dev/null)

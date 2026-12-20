# The Wii launcher (4:3 front end): make -C wii/launcher   (needs devkitPPC)
ifeq ($(strip $(DEVKITPPC)),)
$(error DEVKITPPC is not set)
endif
OUT     := $(abspath ../build-launcher)
CXX     := $(DEVKITPPC)/bin/powerpc-eabi-g++
ELF2DOL := $(DEVKITPRO)/tools/bin/elf2dol
MACHDEP := -DGEKKO -mrvl -mcpu=750 -meabi -mhard-float
CXXFLAGS := -std=gnu++20 -O2 -g -fsigned-char -w $(MACHDEP) -I$(DEVKITPRO)/libogc/include -I$(DEVKITPRO)/portlibs/ppc/include
LDFLAGS := -g $(MACHDEP) -L$(DEVKITPRO)/libogc/lib/wii -L$(DEVKITPRO)/portlibs/ppc/lib
LIBS    := -lfat -lwiiuse -lbte -logc -lm

all: $(OUT)/boot.dol
$(OUT)/launcher.o: launcher.cpp catalog.h cheats.h font.h stb_image.h ../bootdol.h ../wii_audio.cpp
	@mkdir -p $(OUT) && echo CXX launcher.cpp && $(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/launcher.elf: $(OUT)/launcher.o
	@echo LINK && $(CXX) $(LDFLAGS) $< $(LIBS) -o $@
$(OUT)/boot.dol: $(OUT)/launcher.elf
	@$(ELF2DOL) $< $@ && ls -l $@
clean:
	rm -rf $(OUT)

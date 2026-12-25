# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 RJW34
#
# The Peak+ launcher (a Homebrew Channel app) with devkitPPC and libogc. Run through build.sh, which
# uses devkitPro's own Docker image when devkitPPC is not installed:
#   sh launcher/build.sh   ->   .build/launcher/boot.dol (+ the stub that Play starts Project+ with)
ifeq ($(strip $(DEVKITPPC)),)
$(error DEVKITPPC is not set: run launcher/build.sh)
endif
PREFIX  := $(DEVKITPPC)/bin/powerpc-eabi-
CC      := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy
ELF2DOL := $(DEVKITPRO)/tools/bin/elf2dol
OUT     ?= ../.build/launcher
VERSION ?= dev
MACHDEP := -DGEKKO -mrvl -mcpu=750 -meabi -mhard-float
INC     := $(if $(KEYINC),-I$(KEYINC)) -I$(DEVKITPRO)/libogc/include -I$(DEVKITPRO)/portlibs/ppc/include -I$(DEVKITPRO)/portlibs/wii/include \
           -I../online -Isource -I$(OUT)
CFLAGS  := -O2 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -ffunction-sections -fdata-sections \
           $(MACHDEP) $(INC) -DLAUNCHER_VERSION=\"$(VERSION)\"
LDFLAGS := $(MACHDEP) -Wl,--gc-sections -Wl,-Map,$(OUT)/boot.map
LIBS    := -L$(DEVKITPRO)/portlibs/ppc/lib -L$(DEVKITPRO)/libogc/lib/wii -lgd -lfat -lwiiuse -lbte -logc -lm

SRC     := source/main.c source/gfx.c source/sd.c source/net.c source/install.c source/chain.c source/logs.c \
           ../online/card.c ../online/json.c ../online/update.c ../online/update_slots.c \
           ../online/crypto/sha256.c ../online/crypto/monocypher.c
ifeq ($(TESTSCRIPT),1)
# a test build: sd:/peakplus_test.txt drives it (source/testscript.c); never released
SRC     += source/testscript.c
CFLAGS  += -DLAUNCHER_TESTSCRIPT
endif
OBJ     := $(patsubst %.c,$(OUT)/obj/%.o,$(subst ../online/,online/,$(SRC))) $(OUT)/obj/logo_plg.o $(OUT)/obj/stub_bin.o

all: $(OUT)/boot.dol

$(OUT)/obj/source/%.o: source/%.c $(OUT)/stub.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/obj/online/%.o: ../online/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# The logo, as bytes in the program (data/logo.plg, made by data/make_logo.py)
$(OUT)/obj/logo_plg.o: data/logo.plg
	@mkdir -p $(dir $@)
	cd data && $(OBJCOPY) -I binary -O elf32-powerpc -B powerpc --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_logo_plg_start=logo_plg --redefine-sym _binary_logo_plg_end=logo_plg_end \
	  logo.plg $(abspath $@)

# Play's stub: linked to run at STUB_ADDR, out of the way of the program it loads (chain.c)
STUB_ADDR := 0x81600000
$(OUT)/stub.elf: stub/stub.c stub/stub.ld Makefile
	@mkdir -p $(OUT)
	$(CC) -Os -mcpu=750 -meabi -mhard-float -ffreestanding -nostdlib -nostartfiles -fno-builtin -G0 -fno-tree-loop-distribute-patterns -Wl,-T,stub/stub.ld \
	  -Wl,--defsym,STUB_ADDR=$(STUB_ADDR) stub/stub.c -o $@
$(OUT)/stub.bin: $(OUT)/stub.elf
	$(OBJCOPY) -O binary $< $@
$(OUT)/obj/stub_bin.o: $(OUT)/stub.bin
	@mkdir -p $(dir $@)
	cd $(OUT) && $(OBJCOPY) -I binary -O elf32-powerpc -B powerpc --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  --redefine-sym _binary_stub_bin_start=stub_bin --redefine-sym _binary_stub_bin_end=stub_bin_end \
	  stub.bin obj/stub_bin.o
$(OUT)/stub.h:
	@mkdir -p $(OUT)
	echo '#define STUB_ADDR $(STUB_ADDR)' > $@

$(OUT)/boot.elf: $(OBJ)
	$(CC) $(LDFLAGS) $(OBJ) $(LIBS) -o $@
$(OUT)/boot.dol: $(OUT)/boot.elf
	$(ELF2DOL) $< $@

clean:
	rm -rf $(OUT)
.PHONY: all clean

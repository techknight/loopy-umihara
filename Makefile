# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Umihara Kawase for the Casio Loopy
#
# A port of Umihara Kawase (SNES) to the Casio Loopy. Game data and art are
# extracted at build time from the user's own SNES ROM image; no bytes of the
# original live in this repository.
#
# Produces:
#   LoopyUmihara.bin             - native big-endian (LoopyMSE, Floopy Drive)
#   LoopyUmihara-byteswapped.bin - byteswapped (mask-ROM / some flashers)
#
# Layout follows Kasami's loopy-homebrew-template: boot/ is the SH-1 startup
# and vector table, platform/ is the Casio Loopy backend (platform/lps/ the
# sound driver), and src/ is the game core, kept free of any hardware
# dependency so host/ can build the same sources natively. See Makefile.host.

SRAMSIZE  = 8K
STACKSIZE = 8K
ROMSIZE   = 4M

# SuperH cross-compiler from the Wonderful Toolchain; scripts/build.sh finds
# it in /opt/wonderful or ~/wonderful.
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
TOOLBIN ?= $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-sh-elf/bin/
PREFIX  ?= sh-elf-
CC  = $(TOOLBIN)$(PREFIX)gcc
OBJ = $(TOOLBIN)$(PREFIX)objcopy

FIXROM = /usr/bin/env python3 ./tools/fixrom.py

OBJDIR = ./obj
ROM    = ./LoopyUmihara.bin
ROMSWP = ./LoopyUmihara-byteswapped.bin
ELF    = ./LoopyUmihara.elf

LDSCRIPT = ./tools/loopy.ld

SRCS_S = $(wildcard boot/*.s) src/um_gen/romdata.s
SRCS_C = $(wildcard boot/*.c) $(wildcard platform/*.c) $(wildcard src/*.c) \
         $(wildcard platform/lps/*.c) $(wildcard src/snes/*.c) \
         $(wildcard src/um_gen/recomp_*.c)

OBJS = $(patsubst %.s,$(OBJDIR)/%.o,$(SRCS_S)) \
       $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS_C))

OPTIMIZE = -O2

INCLUDES = -Iinclude -Iplatform -Iplatform/lps -Isrc -Isrc/um_gen

CFLAGS  = $(OPTIMIZE) -g -gdwarf-4
# -m1 selects the SH-1 ISA. -mrenesas is not optional: without it
# __attribute__((interrupt_handler)) generates the wrong prologue and the
# calling convention stops matching the BIOS.
CFLAGS += -m1 -mrenesas
CFLAGS += -MMD -MP
CFLAGS += -ffreestanding
CFLAGS += -falign-functions=4 -ffunction-sections -fdata-sections
CFLAGS += -fomit-frame-pointer -fno-asynchronous-unwind-tables -fno-unwind-tables
CFLAGS += $(INCLUDES)
CFLAGS += -DCASIO_LOOPY
# The SNES frame is 256x224; so is the Loopy's 224-line mode.
CFLAGS += -DLP_VRES=224

# Boot checkpoint trace through BM_COL_LATCH[0] (lp_platform.h).
TRACE ?= 0
ifeq ($(TRACE),1)
CFLAGS += -DLP_TRACE_BOOT
endif

# On-screen/serial frame-time breakdown.
PROFILE ?= 0
ifeq ($(PROFILE),1)
CFLAGS += -DLP_PROFILE -DUM_PROFILE -DLP_TRACE_BOOT
endif

# Drive the game from a compiled-in input stream instead of the pad:
# AUTOPILOT=1 AUTOPILOT_INPUT=<schedule in the test/input format>; `make gen`
# compiles it into src/um_gen/autopilot.h (tools/gen_autopilot.py), and
# platform/lp_main.c feeds it to the game one pad word a game frame.
AUTOPILOT ?= 0
AUTOPILOT_INPUT ?=
ifeq ($(AUTOPILOT),1)
CFLAGS += -DLP_AUTOPILOT
endif

# NOCORE=1: the display loop without the game core, to measure the loop
# itself (platform/lp_main.c).
NOCORE ?= 0
ifeq ($(NOCORE),1)
CFLAGS += -DLP_NOCORE
endif

# BARS=1: the cost bars instead of the SNES picture (platform/lp_main.c).
BARS ?= 0
ifeq ($(BARS),1)
CFLAGS += -DLP_BARS
endif

# PIPELINE=1: a frame's picture is published in the next vertical blank by
# the clock interrupt while the next game frame already runs, instead of
# the main loop waiting for the blank (platform/lp_video.c). Frames then
# take as long as their work rather than a whole number of fields: faster,
# but shown for one or two fields unevenly. Not for BARS=1.
# The default since 2026-11-22 (decision V8, after the owner played both on
# the console); PIPELINE=0 builds the even-paced game, and BARS=1 implies it.
ifeq ($(BARS),1)
PIPELINE ?= 0
else
PIPELINE ?= 1
endif
ifeq ($(PIPELINE),1)
ifeq ($(BARS),1)
$(error PIPELINE=1 does not go with BARS=1)
endif
CFLAGS += -DLP_PIPELINE
endif

# OAMDUMP=F (a debug build, not with CONLOG=1): at game frames F..F+3 the
# SNES sprite table and the staged Loopy sprite state go into save RAM
# (platform/lp_oamdump.c), to compare with `umhost vidcmp`'s VID_OAMDUMP.
OAMDUMP ?= 0
ifneq ($(OAMDUMP),0)
ifeq ($(CONLOG),1)
$(error OAMDUMP does not go with CONLOG=1: both use save RAM)
endif
CFLAGS += -DLP_OAMDUMP=$(OAMDUMP)
endif

# CONLOG=1: the console speed log in save RAM (platform/lp_conlog.c,
# tools/conlog.py). The game is the normal build's; the log adds a clock
# read a phase.
CONLOG ?= 0
ifeq ($(CONLOG),1)
CFLAGS += -DLP_CONLOG
endif

# The cartridge runs at one long wait state (platform/lp_wcr3.c);
# CARTWAIT=2 keeps the BIOS's two. WCR3TEST=1: before the game, test the
# cartridge at one wait state and keep it only if it passes.
CARTWAIT ?= 1
ifeq ($(CARTWAIT),2)
CFLAGS += -DLP_CARTWAIT_BIOS
endif
WCR3TEST ?= 0
ifeq ($(WCR3TEST),1)
CFLAGS += -DLP_WCR3TEST
endif

# Boot straight into a scene (FIELD= picks the field for SCENE=field).
SCENE ?=
FIELD ?= 0
ifneq ($(SCENE),)
CFLAGS += -DLP_SCENE_$(SCENE) -DLP_FIELD=$(FIELD)
endif

# make can't see CFLAGS changes; stamp the flag set into a sentinel every
# object depends on (pattern from LoopyDOOM).
.DEFAULT_GOAL := all
FLAGSIG := TRACE=$(TRACE) PROFILE=$(PROFILE) AUTOPILOT=$(AUTOPILOT) SCENE=$(SCENE) FIELD=$(FIELD) OPTIMIZE=$(OPTIMIZE) NOCORE=$(NOCORE) BARS=$(BARS) CONLOG=$(CONLOG) WCR3TEST=$(WCR3TEST) CARTWAIT=$(CARTWAIT) CHUNK_CFLAGS=$(CHUNK_CFLAGS) PIPELINE=$(PIPELINE) OAMDUMP=$(OAMDUMP)
.PHONY: force
force:
$(OBJDIR)/.flags: force
	@mkdir -p $(OBJDIR)
	@printf '%s\n' '$(FLAGSIG)' | cmp -s - $@ 2>/dev/null || printf '%s\n' '$(FLAGSIG)' > $@

SIZEDEFS  = -Wl,--defsym=SRAMSIZE=$(SRAMSIZE)
SIZEDEFS += -Wl,--defsym=STACKSIZE=$(STACKSIZE)

LDFLAGS  = -nostartfiles -Wl,--gc-sections -Wl,--no-warn-rwx-segment
LDFLAGS += -Wl,--orphan-handling=error -Wl,--print-memory-usage
LDFLAGS += $(SIZEDEFS) -Wl,-T $(LDSCRIPT)

LIBS = -lc

# Generated from the user's ROM (src/um_gen, never committed): the translated
# game code (tools/recomp65816.py) and the ROM image include. `make gen`
# identifies the image first so a missing or wrong ROM is reported before
# anything else.
.PHONY: all clean rom dump gen

all: rom

gen:
	python3 tools/sfc.py
	python3 tools/recomp65816.py --out-dir src/um_gen
	python3 tools/gen_romdata.py
	python3 tools/um_audio.py
	@if [ -n "$(AUTOPILOT_INPUT)" ]; then python3 tools/gen_autopilot.py "$(AUTOPILOT_INPUT)"; fi

src/um_gen/romdata.s:
	python3 tools/gen_romdata.py

rom: $(ROM) $(ROMSWP)

$(ELF): $(OBJS)
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

$(ROM): $(ELF)
	$(OBJ) -O binary $< $@
	$(FIXROM) $@

$(ROMSWP): $(ROM)
	dd if=$< of=$@ conv=swab status=none

$(OBJDIR)/%.o: %.s $(OBJDIR)/.flags
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# The translated game code (src/um_gen/recomp_*.c): sh-elf-gcc 13
# (Wonderful and Ubuntu builds alike) crashes with a segmentation fault on a
# few chunks containing 16-bit AND/ORA/EOR results that are then tested
# (bisected to 80:C528 and 81:8F12; every code rewrite and other option
# tried still crashed). Those chunks, and only those, are compiled again
# without the RTL combine pass, which matters for SH code quality elsewhere.
GEN_CFLAGS = -fdisable-rtl-combine
# CHUNK_CFLAGS: options for the translated chunks alone (experiments; -Os
# makes them 2.2 times smaller and the game core 1% slower,
# docs/port-design.md).
CHUNK_CFLAGS ?=

$(OBJDIR)/src/um_gen/%.o: src/um_gen/%.c $(OBJDIR)/.flags
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CHUNK_CFLAGS) -c $< -o $@ 2>/dev/null || \
	  { echo "  (compiler crash on $<; retrying without combine)"; \
	    $(CC) $(CFLAGS) $(CHUNK_CFLAGS) $(GEN_CFLAGS) -c $< -o $@; }

$(OBJDIR)/%.o: %.c $(OBJDIR)/.flags
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

dump:
	@echo "size: $$(stat -c%s $(ROM)) bytes"
	@od -Ax -tx1 $(ROM) | head -2

clean:
	rm -rf $(OBJDIR) $(ELF) $(ROM) $(ROMSWP)

-include $(OBJS:.o=.d)

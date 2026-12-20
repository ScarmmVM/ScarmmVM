# ScarmmVM engine.  Build for RISC OS inside the toolchain container:  ./tc make
# Mac development build (needs SDL2):  make mac
CC      = arm-none-eabi-gcc
CFLAGS  = -O2 -march=armv2a -marm -mno-thumb-interwork -mfloat-abi=soft \
          -ffreestanding -fno-builtin -fomit-frame-pointer -Wall -Isrc/rt
LDFLAGS = -nostdlib -T src/rt/link.ld -Wl,--no-warn-mismatch
RT      = src/rt/crt0.s src/rt/divide.s src/rt/mem.s
OUT     = build
# Optional: set HOSTFS in local.mk (not committed) so 'make hostfs' copies the
# binaries into an Arculator HostFS folder, e.g.  HOSTFS = ../emu/arculator/hostfs/scarm
-include local.mk

all: $(OUT)/scarmmvm,ff8 $(OUT)/Installer,ff8 $(OUT)/hello,ff8 $(OUT)/memtest,ff8 $(OUT)/disptest,ff8

# Run on the host (not in the container) after ./tc make:  make hostfs
hostfs:
	@test -n "$(HOSTFS)" || { echo "set HOSTFS in local.mk"; exit 1; }
	mkdir -p $(HOSTFS) && cp $(OUT)/*,ff8 $(HOSTFS)/

$(OUT)/%.elf: test/%.c $(RT) src/rt/link.ld src/rt/swi.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(RT) $<

# The engine for RISC OS: core + RISC OS front end, freestanding.
ACORN_SRC = $(wildcard src/core/*.c) src/plat/riscos/main.c src/plat/riscos/sound.c src/plat/riscos/sndirq.s
$(OUT)/scarmmvm.elf: $(ACORN_SRC) $(RT) src/rt/link.ld $(wildcard src/core/*.h) src/rt/swi.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -DSCARM_FREESTANDING -Isrc/core $(LDFLAGS) -o $@ $(RT) $(ACORN_SRC)

$(OUT)/Installer.elf: src/install/install.c $(RT) src/rt/link.ld src/rt/swi.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(RT) src/install/install.c

# Absolute file; refuse anything an ARM250 (ARMv2a) cannot execute.
$(OUT)/%,ff8: $(OUT)/%.elf
	@if arm-none-eabi-objdump -d $< | grep -E '\s(bx|blx|ldrh|strh|ldrsb|ldrsh|ldrd|strd|mrs|msr|clz|umull|smull|umlal|smlal)(eq|ne|cs|cc|hs|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?\s' ; then \
	  echo "ERROR: non-ARMv2 instruction in $<"; exit 1; fi
	arm-none-eabi-objcopy -O binary $< $@

.PRECIOUS: $(OUT)/%.elf

clean:
	rm -rf $(OUT)

# ------------------------------------------------------------------ Mac development build
CORE_SRC = $(wildcard src/core/*.c)
MAC_SRC  = src/plat/mac/main.c
SDL_CFLAGS := $(shell sdl2-config --cflags 2>/dev/null)
SDL_LIBS   := $(shell sdl2-config --libs 2>/dev/null)

mac: $(OUT)/scarmmvm-mac

$(OUT)/scarmmvm-mac: $(CORE_SRC) $(MAC_SRC) $(wildcard src/core/*.h)
	@mkdir -p $(OUT)
	cc -std=c99 -D_DARWIN_C_SOURCE -D_DEFAULT_SOURCE -O1 -g -Wall -Wno-unused-function -Isrc/core $(SDL_CFLAGS) \
	   -o $@.tmp $(CORE_SRC) $(MAC_SRC) $(SDL_LIBS) -lz && mv $@.tmp $@

.PHONY: mac hostfs

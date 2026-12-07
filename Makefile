# DRUMSEQ para la Anbernic RG35XX original (GarlicOS, ARM uClibc).
# Dentro del contenedor del toolchain: make
# En un PC con SDL 1.2: make pc

DEVKIT ?= /opt/miyoo
CROSS  ?= $(DEVKIT)/bin/arm-miyoo-linux-uclibcgnueabi-

# si no existe el compilador esperado, busca otro cruzado a ARM
ifeq ($(shell test -x $(CROSS)gcc && echo ok),)
  FOUND := $(firstword $(wildcard /opt/*/bin/arm-*-gcc /opt/*/usr/bin/arm-*-gcc))
  ifneq ($(FOUND),)
    CROSS := $(patsubst %gcc,%,$(FOUND))
  endif
endif

CC         := $(CROSS)gcc
SYSROOT    := $(shell $(CC) --print-sysroot 2>/dev/null)
SDLCFG     := $(SYSROOT)/usr/bin/sdl-config
SDL_CFLAGS ?= $(shell $(SDLCFG) --cflags 2>/dev/null)
SDL_LIBS   ?= $(shell $(SDLCFG) --libs 2>/dev/null)

SRC = src/core.c src/main_sdl.c
OUT = build/drumseq.elf

all: $(OUT)

$(OUT): $(SRC) src/core.h src/font8x8.h
	@mkdir -p build
	$(CC) -std=gnu99 -O2 -Wall -Wextra $(SDL_CFLAGS) -o $@ $(SRC) $(SDL_LIBS) -lSDL -static-libgcc
	$(CROSS)strip $@

pc:
	@mkdir -p build
	gcc -std=gnu99 -O2 -Wall -Wextra $$(sdl-config --cflags) -o build/drumseq-pc $(SRC) $$(sdl-config --libs)

test:
	sh tests/run_tests.sh

clean:
	rm -rf build

.PHONY: all pc test clean

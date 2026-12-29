# DOS build (DJGPP cross-compiler). Run ./get-toolchain.sh first, or point
# DJGPP at an existing install: make DJGPP=/usr/local/djgpp
DJGPP ?= toolchain/djgpp
STUB  ?= toolchain/CWSDSTUB.EXE
CROSS  = $(DJGPP)/bin/i586-pc-msdosdjgpp-
CC     = $(CROSS)gcc
VERSION := $(shell git describe --always --dirty 2>/dev/null || echo unknown)
CFLAGS = -std=gnu11 -O2 -march=pentium -mtune=pentiumpro -fomit-frame-pointer \
         -fno-strict-aliasing -Wall -Iplatform -I../src/vendor/mspack \
         -DCT_BUILD_VERSION='"dos-$(VERSION)"'

SRC = $(wildcard platform/*.c ../src/*.c ../src/vendor/mspack/*.c)
OBJ = $(addprefix build/,$(notdir $(SRC:.c=.o)))
VPATH = platform:../src:../src/vendor/mspack

all: build/TOWER.EXE

# CWSDSTUB embeds the DPMI host, so TOWER.EXE needs no separate CWSDPMI.EXE.
build/TOWER.EXE: build/linked.exe $(STUB)
	$(CROSS)objcopy -O coff-go32 $< build/tower.cof
	cat $(STUB) build/tower.cof > $@

build/linked.exe: $(OBJ)
	$(CC) -o $@ $^ -lm
	$(CROSS)strip $@

build/%.o: %.c $(wildcard ../src/*.h platform/*.h) | build
	$(CC) $(CFLAGS) -c -o $@ $<

build:
	mkdir -p build

clean:
	rm -rf build

.PHONY: all clean

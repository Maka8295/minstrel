# Minstrel - a music player.  Needs SDL3, FFmpeg, libsoxr, ALSA, PipeWire,
# FreeType and fontconfig (with their headers).
PKGS    := sdl3 libavformat libavcodec libavutil libswscale soxr alsa libpipewire-0.3 freetype2 fontconfig
CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Wshadow -Wno-unused-parameter -Wno-missing-field-initializers \
           -Wno-deprecated-declarations $(shell pkg-config --cflags $(PKGS)) -pthread
LDLIBS  := $(shell pkg-config --libs $(PKGS)) -lm -pthread
PREFIX  ?= $(HOME)/.local

ENGINE  := util config dsp probe library decoder out_alsa out_pipewire out_file player playlist
UI      := font ui art app views simple dialogs session remote main
OBJ     := $(patsubst %,build/%.o,$(ENGINE) $(UI))
HDR     := $(wildcard src/*.h)

minstrel: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

build/%.o: src/%.c $(HDR) | build
	$(CC) $(CFLAGS) -c -o $@ $<

build/%.o: tests/%.c $(HDR) | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<

build:
	mkdir -p build

build/engine_test: build/engine_test.o $(patsubst %,build/%.o,$(ENGINE))
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/dsp_test: build/dsp_test.o build/dsp.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

check: build/dsp_test build/engine_test minstrel
	build/dsp_test
	tests/engine.sh
	tests/library.sh
	tests/window.sh

install: minstrel
	install -Dm755 minstrel $(DESTDIR)$(PREFIX)/bin/minstrel
	install -Dm644 minstrel.desktop $(DESTDIR)$(PREFIX)/share/applications/minstrel.desktop
	install -Dm644 assets/minstrel.png $(DESTDIR)$(PREFIX)/share/icons/hicolor/256x256/apps/minstrel.png

clean:
	rm -rf build minstrel

.PHONY: check install clean

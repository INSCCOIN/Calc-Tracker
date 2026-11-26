# Host build: the whole tracker on a terminal, plus test tools.
# The firmware is built with CMake + pico-sdk (see CMakeLists.txt and
# tools/build_firmware.sh).
CC      ?= cc
CFLAGS  ?= -std=gnu99 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation -Wno-restrict -fsigned-char
CFLAGS  += -Isrc -Iplatform/picocalc -Ilib/fatfs/include
LDLIBS  += -lm -lpthread
B        = build-host

ENGINE = src/engine.c src/song.c src/songfile.c src/kit.c src/sample.c src/render.c
CORE   = src/console.c src/lineedit.c src/config.c src/vfs_common.c src/audio.c $(ENGINE) \
         src/scr.c src/ui.c src/ui_views.c src/editor.c src/shell.c
POSIX  = platform/posix/hal_posix.c platform/posix/vfs_posix.c platform/picocalc/fonts.c
EMBED  = $(foreach f,$(wildcard songs/*.song),/CT/WIP/$(notdir $(f))=$(f)) \
         $(foreach f,$(wildcard kits/*.kit),/CT/kits/$(notdir $(f))=$(f))

all: $(B)/calctracker $(B)/ctrender

$(B):
	mkdir -p $(B)

$(B)/embedded.c: tools/embed.py $(wildcard songs/*.song) $(wildcard kits/*.kit) | $(B)
	python3 tools/embed.py $@ $(EMBED)

$(B)/calctracker: $(CORE) src/main.c $(POSIX) platform/posix/main_posix.c $(B)/embedded.c src/*.h | $(B)
	$(CC) $(CFLAGS) -o $@ $(CORE) src/main.c $(POSIX) platform/posix/main_posix.c $(B)/embedded.c $(LDLIBS)

# ctrender: load a .song and render it (or one pattern) to a WAV on the host
$(B)/ctrender: tools/ctrender.c $(CORE) $(POSIX) $(B)/embedded.c src/*.h | $(B)
	$(CC) $(CFLAGS) -o $@ tools/ctrender.c $(CORE) $(POSIX) $(B)/embedded.c $(LDLIBS)

test: all
	python3 tests/run_tests.py

clean:
	rm -rf $(B)

.PHONY: all test clean

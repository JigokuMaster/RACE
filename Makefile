# Standalone SDL 1.2 build of the RACE libretro core for the Nokia E5 (ARM1176, rapuyama-linux).
# Run from the RACE tree root (the dir with Makefile.common):
#   make -f Makefile.e5 [CROSS=arm-linux-gnueabi-] [SDLCONFIG=/path/to/sdl-config]
#   make -f Makefile.e5 CHECK=1     # abort + log on any out-of-range fast RAM write
#   make -f Makefile.e5 DRZ80=1     # ARM-asm Z80 core instead of CZ80 (optional, faster)
CROSS     ?= 
SDLCONFIG ?= sdl-config
CC        := $(CROSS)gcc
CORE_DIR  := $(CURDIR)
TARGET    := race_sdl

FLAGS := -O2 -DNDEBUG -fomit-frame-pointer -fno-strict-aliasing \
    -DGIT_VERSION=\"-e5\"
ifeq ($(CHECK),1)
FLAGS += -O0 -g -DRACE_CHECK_WRITES
endif

include $(CORE_DIR)/Makefile.common

SOURCES_C += $(CORE_DIR)/sdl12/race_sdl.c
OBJECTS   := $(SOURCES_C:.c=.o) $(SOURCES_ASM:.s=.o)

CFLAGS += $(FLAGS) $(INCFLAGS) $(shell $(SDLCONFIG) --cflags) -std=gnu99
LDLIBS  = $(shell $(SDLCONFIG) --libs) -lm

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) -o $@ $(OBJECTS) $(LDFLAGS) $(LDLIBS)

%.o: %.c
	$(CC) -c -o $@ $< $(CFLAGS)

%.o: %.s
	$(CC) -c -o $@ $<

clean:
	rm -f $(OBJECTS) $(TARGET)

.PHONY: all clean

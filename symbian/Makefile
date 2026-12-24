# Makefile.gcce - RACE (NGPC emulator, standalone SDL frontend) for S60 3rd ed. with ESDL, built with symbian.mk
#
#   cd <RACE root>/symbian
#   export EPOCROOT=/root/symbian-sdks/s60_31/     # or pass EPOCROOT=... ; CSL=/root/csl-gcc if the gcc is elsewhere
#   make -f Makefile.gcce            # build RACE.exe + resources + icon into symbian/build/
#   make -f Makefile.gcce sis        # also copies them into the SDK and runs makesis
#   make -f Makefile.gcce info       # print the resolved paths/flags
#   make -f Makefile.gcce DRZ80=1    # ARM asm Z80 core (needs ../DrZ80.s)
#   make -f Makefile.gcce DIRECTAUDIO=1   # CMdaAudioOutputStream instead of the SDL audio driver
# Experiments: OPT=-O3   APCS=   (no -mapcs)   ARCH='-march=armv6 -mtune=arm1136j-s' (never -mfpu=vfp)
PROJ    := $(patsubst %/,%,$(dir $(abspath $(firstword $(MAKEFILE_LIST)))))
ROOT    := $(abspath $(PROJ)/..)

NAME       := race
TARGETTYPE := exe
UID3       := 0xE0006179
CAPS       := ReadUserData+WriteUserData
STACK      := 0x8000
HEAP       := 0x5000,0x1000000

SRCROOT := $(ROOT)
SRCS    := symbian/src/SDLAppLauncher.cpp symbian/src/RaceFs.cpp \
           flash.c graphics.c main.c neopop_blip.c neopopsound.c ngpBios.c race-memory.c \
           sound.c state.c tlcs900h.c deps/blip/Blip_Buffer.c \
           standalone/race_direct.c sdl12/race_sdl.c
ifeq ($(DRZ80),1)
SRCS += DrZ80_support.c DrZ80.s
DEFS += DRZ80
else
SRCS += cz80.c cz80_support.c
DEFS += CZ80
endif

# Audio output: DIRECTAUDIO=1 plays through CMdaAudioOutputStream (WriteL + wait, "system queue") instead of the
# ESDL audio driver, which has a lot of latency. Falls back to SDL audio if the stream won't open.
#   make -f Makefile.gcce DIRECTAUDIO=1
ifeq ($(DIRECTAUDIO),1)
SRCS += symbian/src/SysAudioStream.cpp
DEFS += USE_DIRECTAUDIO
endif

DEFS      += S60V3 USE_ESDL RACE_STANDALONE __LIBRETRO__ _MAX_PATH=256 OPENC
USERINC   := $(ROOT) $(ROOT)/standalone $(ROOT)/deps/blip $(PROJ)/inc $(PROJ)/src
SYSINC_EXTRA  = $(EPOC32)/include/ESDL

LIBS       := euser fbscli ws32 gdi mediaclientaudiostream avkon efsrv bafl apparc apgrfx \
              eikcore cone bitgdi scdv hal flogger libc libm
STATICLIBS := ESDL

APP_RSS := $(PROJ)/data/race.rss
REG_RSS := $(PROJ)/data/race_reg.rss
MIF_SVG := $(PROJ)/gfx/RACE.svg
PKG     := $(PROJ)/sis/RACE_gcce.pkg

include $(PROJ)/symbian.mk

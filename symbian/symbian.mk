# ==============================================================================
# symbian.mk - reusable GNU make engine for Symbian OS 9.x / S60 3rd ed. (GCCE)
#
# Drives the CodeSourcery arm-none-symbianelf-* toolchain + elf2e32/rcomp/mifconv/makesis directly.
# No bldmake/abld/makmake/bld.inf, so none of their path handling (see the notes in README-SYMBIAN.txt).
# The compiler flags are copied from a real `abld build gcce urel` log of this project.
#
# Use it from a small project Makefile:
#     NAME := MyApp ; UID3 := 0xE0001234 ; SRCS := a.c b.cpp ; ... ; include symbian.mk
# Everything below marked "?=" can be overridden in the project file or on the command line.
#
# Targets:  all  clean  install-sdk  sis  sisx  deploy  run  info
# ==============================================================================

# ---------------------------------------------------------------- required from the project
# NAME        output name, e.g. RACE  (-> RACE.exe)
# TARGETTYPE  exe | dll | lib          (dll and lib are untested)
# UID3        0xE0006179               (also used as secure id unless SECUREID is set)
# SRCS        source files relative to SRCROOT (.c .cpp .s)
# optional:   USERINC SYSINC_EXTRA DEFS LIBS STATICLIBS CAPS STACK HEAP UID2 VENDORID
#             APP_RSS REG_RSS MIF_SVG PKG  CFLAGS_EXTRA CXXFLAGS_EXTRA
TARGETTYPE ?= exe
UID2       ?= 0x00000000
SECUREID   ?= $(UID3)
VENDORID   ?= 0x0
CAPS       ?= ReadUserData+WriteUserData
STACK      ?= 0x5000
HEAP       ?= 0x5000,0x1000000
SRCROOT    ?= $(CURDIR)
BUILD      ?= $(CURDIR)/build

# ---------------------------------------------------------------- SDK and toolchain locations
# EPOCROOT may be given with backslashes (\root\sdk\) as Symbian tools like; normalise it.
EPOCROOT   ?= $(HOME)/symbian-sdks/s60_31
EPOC32     := $(patsubst %/,%,$(subst \,/,$(EPOCROOT)))/epoc32
CSL        ?= $(HOME)/csl-gcc
CROSS      ?= arm-none-symbianelf-
export PATH := $(CSL)/bin:$(PATH)

CC   := $(CROSS)gcc
CXX  := $(CROSS)g++
CPP  := $(CROSS)cpp
LD   := $(CROSS)ld
AS   := $(CROSS)as
AR   := $(CROSS)ar
ELF2E32 ?= elf2e32
RCOMP   ?= rcomp
MIFCONV ?= mifconv
MAKESIS ?= makesis
SIGNSIS ?= signsis
RENV    ?= renv

GCCLIBDIR := $(firstword $(wildcard $(CSL)/lib/gcc/arm-none-symbianelf/*))
GCCINC    ?= $(GCCLIBDIR)/include

S60_VER ?= 30
OS_HRH  ?= $(EPOC32)/include/variant/symbian_os.hrh
RAU     := $(EPOC32)/release/armv5/urel
RAL     := $(EPOC32)/release/armv5/lib

# ---------------------------------------------------------------- code generation flags
# These are what abld passed. Knobs for experiments:
#   make OPT=-O3 | make APCS= (drop -mapcs frames) | make UAT= (allow unit-at-a-time)
#   Default is plain armv5t, soft float: runs on every S60v3 phone. Do NOT add -mfpu=vfp / -mfloat-abi=softfp:
#   some ARM11 ROMs (e.g. Nokia 6110 Navigator) do not let user code execute VFP instructions -> KERN-EXEC 3.
#   With a newer compiler you may try  ARCH='-march=armv6 -mtune=arm1136j-s'  (still no VFP).
OPT  ?= -O2
APCS ?= -mapcs
UAT  ?= -fno-unit-at-a-time
ARCH ?= -march=armv5t

ifeq ($(TARGETTYPE),dll)
KIND_DEF := -D__DLL__
else
KIND_DEF := -D__EXE__
endif
SYMDEFS := -D__SYMBIAN32__ -D__EPOC32__ -D__GCCE__ -D__MARM__ -D__EABI__ -D__MARM_ARMV5__ \
           -D__SERIES60_$(S60_VER)__ -D__SERIES60_3X__ $(KIND_DEF) -DNDEBUG -D_UNICODE \
           -D__SUPPORT_CPP_EXCEPTIONS__ -D__PRODUCT_INCLUDE__=\"$(OS_HRH)\"

SYSINC := $(EPOC32)/include $(EPOC32)/include/stdapis $(EPOC32)/include/variant $(SYSINC_EXTRA)
INCS   := $(addprefix -I,$(USERINC)) $(addprefix -I,$(SYSINC)) -I$(GCCINC)

COMMON := $(OPT) $(UAT) -Wall -Wno-unknown-pragmas -fexceptions $(APCS) -pipe -nostdinc $(ARCH) \
          -fomit-frame-pointer -fno-strict-aliasing -msoft-float $(SYMDEFS) $(addprefix -D,$(DEFS)) \
          -include $(EPOC32)/include/gcce/gcce.h $(INCS)
CFLAGS   := $(COMMON) -std=gnu99 $(CFLAGS_EXTRA)
CXXFLAGS := $(COMMON) -Wno-ctor-dtor-privacy $(CXXFLAGS_EXTRA)
ASFLAGS  ?= -march=armv5t

# ---------------------------------------------------------------- files
SRCS_ABS := $(abspath $(addprefix $(SRCROOT)/,$(SRCS)))
OBJDIR   := $(BUILD)/obj
OBJS     := $(patsubst $(SRCROOT)/%,$(OBJDIR)/%.o,$(SRCS_ABS))
DEPS     := $(OBJS:.o=.d)

UID3_8   := $(shell printf '%08x' $$(( $(UID3) )))
ELF      := $(BUILD)/$(NAME).elf
BIN      := $(BUILD)/$(NAME).$(TARGETTYPE)
LOWER    := $(shell echo $(NAME) | tr 'A-Z' 'a-z')

OUTPUTS := $(BIN)
ifneq ($(APP_RSS),)
APP_RSC := $(BUILD)/data/$(NAME).rsc
APP_RSG := $(BUILD)/data/$(LOWER).rsg
OUTPUTS += $(APP_RSC)
endif
ifneq ($(REG_RSS),)
REG_RSC := $(BUILD)/data/$(NAME)_reg.rsc
OUTPUTS += $(REG_RSC)
endif
ifneq ($(MIF_SVG),)
MIF := build/data/$(NAME)_aif.mif
OUTPUTS += $(MIF)
else ifneq ($(MIF_BMP),)
MIF := build/data/$(NAME)_aif.mbm
OUTPUTS += $(MIF)
endif

.PHONY: all clean info install-sdk sis sisx deploy run
all: $(OUTPUTS)

# ---------------------------------------------------------------- compile
$(OBJDIR)/%.c.o: $(SRCROOT)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -MF $(@:.o=.d) -x c -c $< -o $@

$(OBJDIR)/%.cpp.o: $(SRCROOT)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -MF $(@:.o=.d) -x c++ -c $< -o $@

$(OBJDIR)/%.s.o: $(SRCROOT)/%.s
	@mkdir -p $(@D)
	$(AS) $(ASFLAGS) -o $@ $<

-include $(DEPS)

# ---------------------------------------------------------------- link
ifeq ($(TARGETTYPE),exe)
STARTUP  := $(RAU)/eexe.lib
ENTRY    := _E32Startup
CRT      := $(RAU)/usrt2_2.lib
endif
ifeq ($(TARGETTYPE),dll)
STARTUP  := $(RAU)/edll.lib
ENTRY    := _E32Dll
CRT      := $(RAU)/usrt2_2.lib
endif
SYSLIBS  := $(patsubst %,$(RAL)/%.dso,$(basename $(LIBS))) \
            $(RAL)/dfpaeabi.dso $(RAL)/dfprvct2_2.dso $(RAL)/drtaeabi.dso $(RAL)/scppnwdl.dso $(RAL)/drtrvct2_2.dso
STATICS  := $(patsubst %,$(RAU)/%.lib,$(basename $(STATICLIBS)))

ifneq ($(TARGETTYPE),lib)
$(ELF): $(OBJS)
	@mkdir -p $(@D)
	$(LD) -L$(CSL)/arm-none-symbianelf/lib -L$(RAU) -L$(GCCLIBDIR) --target1-abs --no-undefined -nostdlib \
	    -shared -Ttext 0x8000 -Tdata 0x400000 --default-symver $(STARTUP) \
	    --soname '$(NAME){000a0000}[$(UID3_8)].$(TARGETTYPE)' --entry $(ENTRY) -u $(ENTRY) \
	    -Map $(BUILD)/$(NAME).map -o $@ $(OBJS) \
	    --start-group $(CRT) $(STATICS) --end-group $(SYSLIBS) -lsupc++ -lgcc

$(BIN): $(ELF)
	$(ELF2E32) --sid=$(SECUREID) --vid=$(VENDORID) --uid1=0x1000007a --uid2=$(UID2) --uid3=$(UID3) \
	    --stack=$(STACK) --heap=$(HEAP) --capability=$(CAPS) --fpu=softvfp --targettype=$(TARGETTYPE) \
	    --output=$@ --elfinput=$< --linkas='$(NAME){000a0000}[$(UID3_8)].$(TARGETTYPE)' --libpath=$(RAL)
else
$(BIN): $(OBJS)
	@mkdir -p $(@D)
	$(AR) rsc $@ $(OBJS)
endif

# ---------------------------------------------------------------- resources (rcomp) and icon (mifconv)
RSSDIRS := $(sort $(dir $(APP_RSS) $(REG_RSS)))
RSSINC  := $(addprefix -I,$(RSSDIRS)) $(addprefix -I,$(USERINC)) -I- -I$(BUILD)/data $(addprefix -I,$(SYSINC))
RSSDEFS := -DLANGUAGE_SC -D_UNICODE -include $(OS_HRH)

ifneq ($(APP_RSS),)
$(APP_RSG): $(APP_RSC) ;

$(APP_RSC): $(APP_RSS)
	@mkdir -p $(BUILD)/data
	$(CPP) -undef -C $(RSSINC) $(RSSDEFS) $< -o $(BUILD)/data/$(NAME).rpp
	$(RCOMP) -u -m045,046,047 -o$(APP_RSC) -h$(APP_RSG) -s$(BUILD)/data/$(NAME).rpp -i$<
	rm -f $(BUILD)/data/$(NAME).rpp
endif

ifneq ($(REG_RSS),)
$(REG_RSC): $(REG_RSS) $(APP_RSG)
	@mkdir -p $(BUILD)/data
	$(CPP) -undef -C $(RSSINC) $(RSSDEFS) $< -o $(BUILD)/data/$(NAME)_reg.rpp
	$(RCOMP) -u -m045,046,047 -o$@ -s$(BUILD)/data/$(NAME)_reg.rpp -i$<
	rm -f $(BUILD)/data/$(NAME)_reg.rpp
endif

ifneq ($(MIF_SVG),)
$(MIF): $(MIF_SVG)
	@mkdir -p $(@D)
	$(MIFCONV) $@ /c32 $<
else ifneq ($(MIF_BMP),)
# bitmap icon + mask instead of an SVG: set MIF_BMP and MIF_MASK (white = opaque; use *_mask_inverted.bmp if the
# icon shows inverted). mifconv syntax /c<colour bits>,<mask bits> <bitmap> <mask>.
$(MIF): $(MIF_BMP) $(MIF_MASK)
	@mkdir -p $(@D)
	$(MIFCONV) $@ /c24 $(MIF_BMP) /c8 $(MIF_MASK)
endif

# ---------------------------------------------------------------- SDK install, sis, device
# install-sdk copies the results to where the .pkg files expect them (epoc32/release/gcce/urel, epoc32/data/z/...)
install-sdk: $(OUTPUTS)
	mkdir -p $(EPOC32)/release/gcce/urel $(EPOC32)/data/z/resource/apps $(EPOC32)/data/z/private/10003a3f/import/apps
	cp $(BIN) $(EPOC32)/release/gcce/urel/
ifneq ($(APP_RSS),)
	cp $(APP_RSC) $(EPOC32)/data/z/resource/apps/
endif
ifneq ($(REG_RSS),)
	cp $(REG_RSC) $(EPOC32)/data/z/private/10003a3f/import/apps/
endif
ifneq ($(MIF_SVG)$(MIF_BMP),)
	cp $(MIF) $(EPOC32)/data/z/resource/apps/
endif

PKG ?= sis/$(NAME)_gcce.pkg
sis: install-sdk
	cd $(dir $(PKG)) && PLATFORM=gcce TARGET=urel $(MAKESIS) -v -d$(EPOCROOT) $(notdir $(PKG))

CERT ?= mycert.cer
KEY  ?= mykey.key
sisx: sis
	cd $(dir $(PKG)) && $(SIGNSIS) $(NAME)_gcce.sis $(NAME)_gcce.sisx $(CERT) $(KEY)

deploy:
	$(RENV) send "$(dir $(PKG))$(NAME)_gcce.sisx" "D:\\$(NAME)_gcce.sisx"
run: $(BIN)
	$(RENV) send "$(BIN)" "C:\\sys\\bin\\$(NAME).exe"
	$(RENV) start -w $(NAME).exe

clean:
	rm -rf $(BUILD)

info:
	@echo "EPOC32   = $(EPOC32)"; echo "CSL      = $(CSL)"; echo "gcc inc  = $(GCCINC)"
	@echo "UID3     = $(UID3) -> $(UID3_8)"; echo "outputs  = $(OUTPUTS)"
	@echo "CFLAGS   = $(CFLAGS)"
	@echo "objects  = $(words $(OBJS))"

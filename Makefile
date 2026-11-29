#---------------------------------------------------------------------------------
# LAIKA 64 PS3 - emulatore Nintendo 64 per PlayStation 3 (PSL1GHT)
# Porting di LAIKA 64 (Xbox 360) di ErickaguirreD: core portabile + frontend PS3.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(PSL1GHT)),)
$(error "Imposta PSL1GHT nell'ambiente: export PSL1GHT=<path>")
endif

include $(PSL1GHT)/ppu_rules

#---------------------------------------------------------------------------------
TARGET		:=	LAIKA64-PS3
BUILD		:=	build
SOURCES		:=	core/cart core/cheat core/common core/dynarec core/hle core/memory core/pif core/r4300 \
			core/rdp core/rsp core/savestate core/scheduler core/system core/vi \
			third_party/zlib platform/ps3 platform/ps3/compat render/xenos
DATA		:=
INCLUDES	:=	core render platform/ps3 platform/ps3/compat third_party/zlib
PKGFILES	:=	$(CURDIR)/pkgfiles

TITLE		:=	LAIKA 64 - Nintendo 64 emulator
APPID		:=	LAIK00064
CONTENTID	:=	UP0001-$(APPID)_00-0000000000000000
ICON0		:=	$(CURDIR)/pkgfiles/ICON0.PNG
SFOXML		:=	$(CURDIR)/sfo.xml

H64VER		?=	$(shell cat $(CURDIR)/VERSION)
PORTVER		?=	$(shell cat $(CURDIR)/PORT_VERSION)
export H64VER PORTVER
BUILD_ID	?=	local

#---------------------------------------------------------------------------------
# Stesse opzioni del CMake originale: -frounding-math (la FPU cambia l'arrotondamento),
# -fwrapv (il RDP software usa l'aritmetica con segno che si avvolge), -ffp-contract=off
# (niente FMA: la geometria HLE dà gli stessi risultati su ogni host).
COMMON		=	-O2 -mcpu=cell $(MACHDEP) $(INCLUDE) -fno-strict-aliasing -frounding-math -fwrapv -ffp-contract=off \
			-DH64_PS3 -DH64_D3D_COMPAT -DZ_SOLO -DH64_VERSION=$(H64VER) -DLAIKA_PS3_VERSION=\"$(PORTVER)\" -DLAIKA_BUILD=\"$(BUILD_ID)\"
CFLAGS		=	$(COMMON) -std=gnu99 -Wall -Wno-unused-function
CXXFLAGS	=	$(COMMON) -std=gnu++11 -Wall -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare
LDFLAGS		=	$(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS		:=	-lstdc++ -lrsx -lgcm_sys -lio -laudio -lsysutil -lsysmodule -lrt -llv2 -lm

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export TOPDIR	:=	$(CURDIR)
export OUTPUT	:=	$(CURDIR)/$(TARGET)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)
export BUILDDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
# solo per i test su PC
CFILES		:=	$(filter-out platform_host.c,$(CFILES))

export LD	:=	$(CXX)
# shaders_gen.c: gli shader Cg compilati con cgcomp (tools/gen_shaders.py), generato dentro build/
export OFILES	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) shaders_gen.o
export INCLUDE	:=	$(foreach dir,$(INCLUDES), -I$(CURDIR)/$(dir)) \
			$(LIBPSL1GHT_INC) -I$(CURDIR)/$(BUILD) -I$(PORTLIBS)/include
export LIBPATHS	:=	$(LIBPSL1GHT_LIB) -L$(PORTLIBS)/lib

.PHONY: $(BUILD) clean pkg

# la compilazione parallela avviene solo dentro build/ (JOBS=n), mai al livello superiore
JOBS		?=	1
$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -j$(JOBS) -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT).fake.self $(OUTPUT)*.pkg

pkg: $(BUILD)
	@$(MAKE) --no-print-directory $(OUTPUT).pkg

#---------------------------------------------------------------------------------
else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).self: $(OUTPUT).elf
$(OUTPUT).elf:	$(OFILES)

$(TOPDIR)/tools/cgcomp/cgcomp: $(wildcard $(TOPDIR)/tools/cgcomp/source/*.cpp)
	@echo cgcomp ...
	@g++ -O2 -w -I$(TOPDIR)/tools/cgcomp/include $^ -ldl -o $@

shaders_gen.c: $(wildcard $(TOPDIR)/platform/ps3/shaders/*) $(TOPDIR)/tools/gen_shaders.py $(TOPDIR)/tools/cgcomp/cgcomp
	@echo shaders ...
	@python3 $(TOPDIR)/tools/gen_shaders.py $(TOPDIR)/platform/ps3/shaders $@ shaders_tmp

-include $(DEPENDS)

endif

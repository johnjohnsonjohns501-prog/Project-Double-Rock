#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# DATA is a list of directories containing data files
# INCLUDES is a list of directories containing header files
# GRAPHICS is a list of directories containing graphics files
# GFXBUILD is the directory where converted graphics files will be placed
#   If set to $(BUILD), it will statically link in the converted
#   files as if they were data files.
#
# NO_SMDH: if set to anything, no SMDH file is generated.
# ROMFS is the directory which contains the RomFS, relative to the Makefile (Optional)
# APP_TITLE is the name of the app stored in the SMDH file (Optional)
# APP_DESCRIPTION is the description of the app stored in the SMDH file (Optional)
# APP_AUTHOR is the author of the app stored in the SMDH file (Optional)
# ICON is the filename of the icon (.png), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#     - <Project name>.png
#     - icon.png
#     - <libctru folder>/default_icon.png
#---------------------------------------------------------------------------------
# DR-152: one application per game: "make" or "make GAME=mm10".
GAME ?= mm9
ifeq ($(GAME),mm9)
GAME_NUMBER := 9
GAME_AOT_SYMBOL := _ZN11double_rock9generated11Mm9AotImageEv
OTHER_GAME := mm10
BUILD := build
else ifeq ($(GAME),mm10)
GAME_NUMBER := 10
GAME_AOT_SYMBOL := _ZN11double_rock9generated12Mm10AotImageEv
OTHER_GAME := mm9
BUILD := build-embedded-mm10
else
$(error GAME must be mm9 or mm10)
endif
# The name differs from every earlier version's file: those stay as they are.
TARGET := $(GAME)-v9.1-embedded
# "make COMMUNITY=1": an application that contains nothing taken from a game.
# It reads the user's own files from the SD card (tools/prepare_game.py).
ifeq ($(COMMUNITY),1)
TARGET := $(GAME)
BUILD := build-community-$(GAME)
endif
# "make GAME=... COOP=1": the whole game with the two-player modes in it. Without
# COMMUNITY=1 it needs build/<game>-v19-aot (scripts/build_coop_aot*.sh).
AOT_DIR := $(GAME)-aot
ifeq ($(COOP),1)
AOT_DIR := $(GAME)-v19-aot
ifeq ($(COMMUNITY),1)
TARGET := $(GAME)-coop
BUILD := build-coop-$(GAME)
else
TARGET := $(GAME)-coop-final
BUILD := build-coop-full-$(GAME)
endif
endif
APP_ICON_FILE := packaging/icon-$(GAME).png
SOURCES := app
DATA		:=	data
INCLUDES := include compiler/ppc/include runtime/native/include runtime/gx/include runtime/audio/include runtime/ios/include runtime/cnt/include compiler/dol/include compiler/memory/include $(if $(filter 1,$(COOP)),runtime/net/include)
GRAPHICS	:=	gfx
GFXBUILD	:=	$(BUILD)
ROMFS_SOURCE := romfs
# Only this game's files go into its application.
ifneq ($(COMMUNITY),1)
ROMFS := $(BUILD)/romfs-$(GAME)
endif

# MM9 startup opens base-title TMD index 2 through the CNT content store.
# These assets live in game/base in the source tree, so explicitly stage them
# into the RomFS path used by app/main.cpp before building the 3DSX.
MM9_BASE_TMD_ROMFS := $(ROMFS_SOURCE)/games/mm9/0001000157523945.tmd
MM9_BASE_INDEX2_ROMFS := $(ROMFS_SOURCE)/games/mm9/0000000d.app
# DR-144: content indexes 3-9 (strap images, fonts, Home Menu data), whose IDs
# equal their indexes. Staged when present; the game shows black without them.
MM9_BASE_EXTRA_ROMFS := $(patsubst game/base/%,$(ROMFS_SOURCE)/games/mm9/%,\
    $(wildcard $(foreach n,3 4 5 6 7 8 9,game/base/0000000$(n).app)))
ifeq ($(GAME),mm9)
MM9_BASE_ROMFS_ASSETS := $(MM9_BASE_TMD_ROMFS) $(MM9_BASE_INDEX2_ROMFS) $(MM9_BASE_EXTRA_ROMFS)
endif
ROMFS_GAME_FILES := $(sort $(wildcard $(ROMFS_SOURCE)/games/$(GAME)/* $(ROMFS_SOURCE)/dlc/$(GAME)/*) $(MM9_BASE_ROMFS_ASSETS))
#GFXBUILD	:=	$(ROMFS)/gfx

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

CFLAGS	:=	-g -Wall -O2 -mword-relocations \
			-ffunction-sections \
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -D__3DS__ -DDR_GAME=$(GAME_NUMBER) -DDR_EXTERNAL_GAME=$(if $(filter 1,$(COMMUNITY)),1,0) $(if $(filter 1,$(COOP)),-DDR_COOP=1) $(DR_DEFINES)

CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++17 -flto=auto

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=3dsx.specs -g $(ARCH) -O2 -flto=auto -mword-relocations -Wl,-Map,$(notdir $*.map)
ifneq ($(COMMUNITY),1)
LDFLAGS	+= -Wl,-u,double_rock_$(GAME)_aot_code_begin -Wl,-u,$(GAME_AOT_SYMBOL)
endif

LIBS	:= -lcitro3d -lctru -lm

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(CTRULIB)


#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(GRAPHICS),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(filter-out aot_$(OTHER_GAME).cpp $(if $(filter 1,$(COMMUNITY)),aot_$(GAME).cpp),$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp))))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
PICAFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.v.pica)))
SHLISTFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.shlist)))
GFXFILES	:=	$(foreach dir,$(GRAPHICS),$(notdir $(wildcard $(dir)/*.t3s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

#---------------------------------------------------------------------------------
# use CXX for linking C++ projects, CC for standard C
#---------------------------------------------------------------------------------
ifeq ($(strip $(CPPFILES)),)
#---------------------------------------------------------------------------------
	export LD	:=	$(CC)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
	export LD	:=	$(CXX)
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

#---------------------------------------------------------------------------------
ifeq ($(GFXBUILD),$(BUILD))
#---------------------------------------------------------------------------------
export T3XFILES :=  $(GFXFILES:.t3s=.t3x)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
export ROMFS_T3XFILES	:=	$(patsubst %.t3s, $(GFXBUILD)/%.t3x, $(GFXFILES))
export T3XHFILES		:=	$(patsubst %.t3s, $(BUILD)/%.h, $(GFXFILES))
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

export OFILES_SOURCES 	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o) $(if $(filter 1,$(COMMUNITY)),,aot_images.o)

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES)) \
			$(PICAFILES:.v.pica=.shbin.o) $(SHLISTFILES:.shlist=.shbin.o) \
			$(addsuffix .o,$(T3XFILES))

# Build every runtime object for the New 3DS from source. These paths are
# relative to BUILD because the devkitPro rules recurse into $(BUILD).
# Never silently link archived/stale ARM objects after a source/header change.
3DS_RUNTIME_SOURCES := \
    $(TOPDIR)/compiler/dol/src/dol_image.cpp \
    $(TOPDIR)/compiler/memory/src/guest_memory.cpp \
    $(TOPDIR)/compiler/memory/src/ppc_memory_bridge.cpp \
    $(TOPDIR)/compiler/ppc/src/ppc_control_flow.cpp \
    $(TOPDIR)/compiler/ppc/src/ppc_ir.cpp \
    $(TOPDIR)/compiler/ppc/src/armv6k_codegen.cpp \
    $(TOPDIR)/compiler/ppc/src/recompiler.cpp \
    $(TOPDIR)/compiler/ppc/src/translated_blocks.cpp \
    $(TOPDIR)/compiler/ppc/src/guest_function_hooks.cpp \
    $(TOPDIR)/compiler/ppc/src/scalar_fp_runtime.cpp \
    $(TOPDIR)/compiler/ppc/src/paired_single_runtime.cpp \
    $(TOPDIR)/compiler/ppc/src/integer_runtime.cpp \
    $(TOPDIR)/compiler/ppc/src/exception_runtime.cpp \
    $(TOPDIR)/runtime/cnt/src/cnt_content_store.cpp \
    $(TOPDIR)/runtime/cnt/src/u8_archive.cpp \
    $(TOPDIR)/runtime/cnt/src/cnt_guest_api.cpp \
    $(TOPDIR)/runtime/cnt/src/cnt_ppc_hook_bridge.cpp \
    $(TOPDIR)/runtime/ios/src/ios_server.cpp \
    $(TOPDIR)/runtime/ios/src/ios_devices.cpp \
    $(TOPDIR)/runtime/gx/src/gx_fifo.cpp \
    $(TOPDIR)/runtime/gx/src/gx_vertex.cpp \
    $(TOPDIR)/runtime/gx/src/gx_texture.cpp \
    $(TOPDIR)/runtime/gx/src/gx_stream_scanner.cpp \
    $(TOPDIR)/runtime/gx/src/gx_pipeline.cpp \
    $(TOPDIR)/runtime/gx/src/gx_display.cpp \
    $(TOPDIR)/runtime/gx/src/gx_bp_state.cpp \
    $(TOPDIR)/runtime/gx/src/gx_fragment_pipeline.cpp \
    $(TOPDIR)/runtime/gx/src/gx_efb.cpp \
    $(TOPDIR)/runtime/gx/src/gx_pass.cpp \
    $(TOPDIR)/runtime/audio/src/wii_audio_dma.cpp \
    $(TOPDIR)/runtime/audio/src/ndsp_pcm_output.cpp \
    $(TOPDIR)/runtime/audio/src/wii_dsp_ax_hle.cpp \
    $(TOPDIR)/runtime/native/src/native_runtime.cpp \
    $(TOPDIR)/runtime/native/src/mega_coop.cpp \
    $(TOPDIR)/runtime/native/src/new3ds_executable_arena.cpp

ifeq ($(COOP),1)
3DS_RUNTIME_SOURCES += $(TOPDIR)/runtime/net/src/coop_link.cpp \
    $(TOPDIR)/runtime/net/src/coop_session.cpp $(TOPDIR)/runtime/net/src/udp_transport.cpp \
    $(TOPDIR)/runtime/net/src/world_parties.cpp $(TOPDIR)/runtime/net/src/party.cpp $(TOPDIR)/runtime/net/src/monocypher_unit.cpp
endif

3DS_RUNTIME_OBJECTS := $(addprefix 3ds-runtime/,$(notdir $(3DS_RUNTIME_SOURCES:.cpp=.o)))
export 3DS_RUNTIME_SOURCES 3DS_RUNTIME_OBJECTS
EXTRA_3DS_OBJECTS := $(3DS_RUNTIME_OBJECTS)
export OFILES := $(OFILES_BIN) $(OFILES_SOURCES) $(EXTRA_3DS_OBJECTS)

export HFILES	:=	$(PICAFILES:.v.pica=_shbin.h) $(SHLISTFILES:.shlist=_shbin.h) \
			$(addsuffix .h,$(subst .,_,$(BINFILES))) \
			$(GFXFILES:.t3s=.h)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export _3DSXDEPS	:=	$(if $(NO_SMDH),,$(OUTPUT).smdh)

ifneq ($(APP_ICON_FILE),)
	export APP_ICON := $(TOPDIR)/$(APP_ICON_FILE)
else ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.png)
	ifneq (,$(findstring $(TARGET).png,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).png
	else
		ifneq (,$(findstring icon.png,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.png
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_SMDH)),)
	export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh
endif

ifneq ($(ROMFS),)
	export _3DSXFLAGS += --romfs=$(CURDIR)/$(ROMFS)
endif

.PHONY: all clean

#---------------------------------------------------------------------------------
all: $(BUILD) $(GFXBUILD) $(DEPSDIR) $(ROMFS_T3XFILES) $(T3XHFILES) $(if $(ROMFS),$(ROMFS)/.stamp)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

$(BUILD):
	@mkdir -p $@

ifneq ($(ROMFS),)
$(ROMFS)/.stamp: $(ROMFS_GAME_FILES) | $(BUILD)
	@rm -rf $(ROMFS)
	@mkdir -p $(ROMFS)/games $(ROMFS)/dlc
	@cp -r $(ROMFS_SOURCE)/games/$(GAME) $(ROMFS)/games/
	@if [ -d $(ROMFS_SOURCE)/dlc/$(GAME) ]; then cp -r $(ROMFS_SOURCE)/dlc/$(GAME) $(ROMFS)/dlc/; fi
	@touch $@

# Stage the exact base-game files expected by prepareMm9Base(). Content index 2
# is content ID 0x0000000d in the verified MM9 base TMD.
ifneq ($(wildcard game/base/0001000157523945.tmd),)
$(MM9_BASE_TMD_ROMFS): game/base/0001000157523945.tmd
	@mkdir -p $(dir $@)
	@cp $< $@
endif

ifneq ($(wildcard game/base/0000000d.app),)
$(MM9_BASE_INDEX2_ROMFS): game/base/0000000d.app
	@mkdir -p $(dir $@)
	@cp $< $@
endif

$(MM9_BASE_EXTRA_ROMFS): $(ROMFS_SOURCE)/games/mm9/%: game/base/%
	@mkdir -p $(dir $@)
	@cp $< $@

endif

ifneq ($(GFXBUILD),$(BUILD))
$(GFXBUILD):
	@mkdir -p $@
endif

ifneq ($(DEPSDIR),$(BUILD))
$(DEPSDIR):
	@mkdir -p $@
endif

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(OUTPUT).smdh $(TARGET).elf $(GFXBUILD)

#---------------------------------------------------------------------------------
$(GFXBUILD)/%.t3x	$(BUILD)/%.h	:	%.t3s
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@tex3ds -i $< -H $(BUILD)/$*.h -d $(DEPSDIR)/$*.d -o $(GFXBUILD)/$*.t3x

#---------------------------------------------------------------------------------
else

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
.DEFAULT_GOAL := $(OUTPUT).3dsx

# Build all runtime sources with target-appropriate flags and generated header
# dependencies. Several runtime/compiler sources intentionally use C++
# exceptions for allocation/error rollback, so -fexceptions is required even
# though the small menu translation unit itself is built without exceptions.
# DR-152: no function may take a large part of the main thread's stack.
3DS_RUNTIME_CXXFLAGS := $(CXXFLAGS) -fexceptions -Werror=frame-larger-than=4096

3ds-runtime:
	@mkdir -p $@

# Generate one explicit target/prerequisite pair per source. This avoids relying
# on vpath state being propagated through devkitPro's recursive make invocation.
define 3DS_RUNTIME_COMPILE_RULE
3ds-runtime/$(notdir $(basename $(1))).o: $(1) | 3ds-runtime
	@echo [3DS CXX] $$<
	@$$(CXX) $$(3DS_RUNTIME_CXXFLAGS) $$(INCLUDE) -MMD -MP -MF $$(@:.o=.d) -MT $$@ -c $$< -o $$@
endef
$(foreach source,$(3DS_RUNTIME_SOURCES),$(eval $(call 3DS_RUNTIME_COMPILE_RULE,$(source))))

-include $(patsubst %.o,%.d,$(3DS_RUNTIME_OBJECTS))

# Reassemble the embedded AOT sections on every app link. The uploaded
# project contained an aot_images.o that predated the current code.bin files;
# clock-skewed timestamps let that stale object survive an incremental build.
.PHONY: FORCE_AOT_IMAGES
FORCE_AOT_IMAGES:

aot_images.o: $(TOPDIR)/app/aot_images.S $(TOPDIR)/build/$(AOT_DIR)/code.bin FORCE_AOT_IMAGES
	@echo Linking the current $(GAME) AOT image
	@$(CC) $(ASFLAGS) -DDR_GAME=$(GAME_NUMBER) $(if $(filter 1,$(COOP)),-DDR_COOP=1) -Wa,-I$(TOPDIR)/build -c $(TOPDIR)/app/aot_images.S -o $@

$(OUTPUT).3dsx	:	$(OUTPUT).elf $(_3DSXDEPS)

# Rebuild the RomFS image whenever the MM9 CNT startup assets change.
ifneq ($(ROMFS),)
$(OUTPUT).3dsx: $(TOPDIR)/$(ROMFS)/.stamp
endif

$(OFILES_SOURCES) : $(HFILES)

$(OUTPUT).elf	:	$(OFILES)

#---------------------------------------------------------------------------------
# you need a rule like this for each extension you use as binary data
#---------------------------------------------------------------------------------
%.bin.o	%_bin.h :	%.bin
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

#---------------------------------------------------------------------------------
.PRECIOUS	:	%.t3x %.shbin
#---------------------------------------------------------------------------------
%.t3x.o	%_t3x.h :	%.t3x
#---------------------------------------------------------------------------------
	$(SILENTMSG) $(notdir $<)
	$(bin2o)

#---------------------------------------------------------------------------------
%.shbin.o %_shbin.h : %.shbin
#---------------------------------------------------------------------------------
	$(SILENTMSG) $(notdir $<)
	$(bin2o)

-include $(DEPSDIR)/*.d

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------

ifeq ($(COMMUNITY),1)
APP_TITLE := Mega Man $(GAME_NUMBER)
APP_DESCRIPTION := Mega Man $(GAME_NUMBER) - Project Double Rock V9.1
else
APP_TITLE := PROJECT DOUBLE ROCK
APP_DESCRIPTION := Mega Man $(GAME_NUMBER) V9.1 - New Nintendo 3DS
endif
APP_AUTHOR := Double Rock Team

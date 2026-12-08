#---------------------------------------------------------------------------------
# MistyFile - app Switch (homebrew .nro), d'apres le modele devkitPro.
# Compilation : dans le terminal "MSYS2 / devkitPro", lancer `make` dans ce dossier.
# Le code commun (../core, ../ui, ../remote) et Dear ImGui sont compiles avec l'app.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "DEVKITPRO n'est pas defini : installe devkitPro puis ouvre le terminal devkitPro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := MistyFile
BUILD       := build
SOURCES     := source ../core ../ui ../remote ../third_party/imgui ../third_party/miniz
INCLUDES    := source ../core ../ui ../remote ../third_party/imgui ../third_party/miniz

APP_TITLE   := MistyFile
APP_AUTHOR  := MistyFile
APP_VERSION := 0.7.0

ARCH     := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS   := -g -Wall -O2 -ffunction-sections $(ARCH) $(DEFINES)
CFLAGS   += $(INCLUDE) -D__SWITCH__ -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS -DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS
CFLAGS   += -DMINIZ_NO_STDIO -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES
# Chemins des sources écrits dans le .nro (messages des assert d'ImGui) : relatifs au projet,
# pour ne pas publier le dossier, ni le nom d'utilisateur, de la machine qui compile.
ROOTDIR     := $(abspath $(TOPDIR)/..)
ROOTDIR_WIN := $(shell cygpath -m "$(ROOTDIR)" 2>/dev/null)
CFLAGS   += -ffile-prefix-map=$(ROOTDIR)/= $(if $(ROOTDIR_WIN),-ffile-prefix-map=$(ROOTDIR_WIN)/=)
CXXFLAGS := $(CFLAGS) -std=gnu++17
ASFLAGS  := -g $(ARCH)
LDFLAGS   = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)
LIBS     := -lnx
LIBDIRS  := $(PORTLIBS) $(LIBNX)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))

export LD         := $(CXX)
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o)
export OFILES     := $(OFILES_SRC)
export INCLUDE    := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                     $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                     -I$(CURDIR)/$(BUILD)
export LIBPATHS   := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export APP_ICON := $(TOPDIR)/icon.jpg
export NROFLAGS += --icon=$(APP_ICON) --nacp=$(CURDIR)/$(TARGET).nacp

.PHONY: $(BUILD) clean all

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@sh $(CURDIR)/google_client.sh "$(CURDIR)/../google_client.txt" "$(CURDIR)/$(BUILD)/google_client.h" "$(CURDIR)/$(BUILD)/google.o"
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf

else

DEPENDS := $(OFILES:.o=.d)

all: $(OUTPUT).nro

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp

$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif

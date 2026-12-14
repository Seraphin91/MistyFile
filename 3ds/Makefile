#---------------------------------------------------------------------------------
# MistyFile - app 3DS (homebrew .3dsx), d'apres le modele devkitPro.
# Compilation : dans le terminal "MSYS2 / devkitPro", lancer `make` dans ce dossier.
# Paquets : 3ds-dev, 3ds-mbedtls.
# Le code commun (../core, ../remote, ../compact) est compile avec l'app, sans Dear ImGui.
# `make cia` : MistyFile.cia, à installer sur le menu HOME (voir cia/). En plus : makerom et
# bannertool, dans tools/ ou dans le PATH.
# `make TEST=1` : MistyFileTest.3dsx, qui essaie l'app toute seule (voir test/).
# `make TEST=start`, `make TEST=home` : la même app, qui se ferme toute seule (voir test/exit/).
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITARM)),)
$(error "DEVKITARM n'est pas defini : installe devkitPro puis ouvre le terminal devkitPro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

ifeq ($(TEST),)
TARGET      := MistyFile
BUILD       := build
else
TARGET      := MistyFileTest
BUILD       := build-test
endif

# App installée : numéro à elle parmi tous les programmes de la console. L'essai a le sien.
APP_UNIQUE_ID   := $(if $(TEST),0xF4D47,0xF4D46)
# Son de la bannière (3 s au plus, stéréo) : cia/son.wav (à vous seul, ignoré par git), sinon
# cia/musique.wav (publié avec le code, fait par tools/make_banner_sound.ps1), sinon du silence.
SON             ?= $(firstword $(wildcard cia/son.wav) $(wildcard cia/musique.wav) cia/silence.wav)
APP_VERSION     := $(subst ., ,$(shell sed -n 's/.*kCtrVersion = "\(.*\)".*/\1/p' "$(TOPDIR)/source/version.hpp"))
MAKEROM         ?= makerom
BANNERTOOL      ?= bannertool

APP_TITLE       := $(TARGET)
APP_DESCRIPTION := Synchronise vos sauvegardes 3DS et DS
APP_AUTHOR      := MistyFile

INCLUDES    := source ../core ../remote ../ui ../compact ../third_party/miniz

ARCH     := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS   := -g -Wall -O2 -mword-relocations -ffunction-sections -fdata-sections $(ARCH)
CFLAGS   += $(INCLUDE) -D__3DS__ -DMINIZ_NO_STDIO -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES
# Chemins des sources : relatifs au projet, pour ne pas publier le nom d'utilisateur de la machine.
ROOTDIR     := $(abspath $(TOPDIR)/..)
ROOTDIR_WIN := $(shell cygpath -m "$(ROOTDIR)" 2>/dev/null)
CFLAGS   += -ffile-prefix-map=$(ROOTDIR)/= $(if $(ROOTDIR_WIN),-ffile-prefix-map=$(ROOTDIR_WIN)/=)
CXXFLAGS := $(CFLAGS) -std=gnu++17
ASFLAGS  := -g $(ARCH)
# --wrap : fils d'execution avec une pile assez grande (source/threads.cpp).
LDFLAGS   = -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections -Wl,--wrap=__syscall_thread_create -Wl,-Map,$(notdir $*.map)
# Essai : défauts du réseau d'une vraie console, que les émulateurs n'ont pas (test/real_console.cpp).
ifeq ($(TEST),1)
LDFLAGS  += -Wl,--wrap=getsockopt
else ifneq ($(TEST),)
CXXFLAGS += $(if $(filter home,$(TEST)),-DEXIT_HOME)
LDFLAGS  += -Wl,--wrap=aptMainLoop -Wl,--wrap=aptShouldClose -Wl,--wrap=hidKeysDown -Wl,--wrap=gfxExit -Wl,--wrap=connect
endif
LIBS     := -lmbedtls -lmbedx509 -lmbedcrypto -lcitro2d -lcitro3d -lctru -lm
LIBDIRS  := $(PORTLIBS) $(CTRULIB)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export DEPSDIR := $(CURDIR)/$(BUILD)

SOURCES  := $(wildcard source/*.cpp) $(wildcard ../core/*.cpp) $(wildcard ../compact/*.cpp) \
            ../remote/drive_model.cpp ../remote/remote_model.cpp ../remote/pc_link.cpp ../ui/texts.cpp
ifeq ($(TEST),1)
SOURCES  := $(filter-out source/main.cpp,$(SOURCES)) $(wildcard test/*.cpp)
else ifneq ($(TEST),)
SOURCES  += test/exit/exit_test.cpp
endif

export VPATH   := $(foreach dir,$(sort $(dir $(SOURCES))) ../third_party/miniz,$(CURDIR)/$(dir))
export LD      := $(CXX)
export OFILES  := $(notdir $(SOURCES:.cpp=.o)) miniz.o
export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                  $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                  -I$(CURDIR)/$(BUILD)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)
export APP_ICON := $(TOPDIR)/icon.png
export _3DSXDEPS  := $(OUTPUT).smdh
export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh

.PHONY: $(BUILD) clean all cia

all: $(BUILD)

cia: export PATH := $(CURDIR)/tools:$(PATH)
cia: $(BUILD)
	@$(BANNERTOOL) makebanner -ci cia/banner.cgfx -a $(SON) -o $(BUILD)/cia.bnr > /dev/null
	@$(BANNERTOOL) makesmdh -s "$(APP_TITLE)" -l "Sync your 3DS and DS saves" -fl "Synchronise vos sauvegardes 3DS et DS" \
		-p "$(APP_AUTHOR)" -i icon.png -f visible,recordusage,nosavebackups -o $(BUILD)/cia.icn > /dev/null
	@$(MAKEROM) -f cia -target t -exefslogo -o $(TARGET).cia -elf $(TARGET).elf -rsf cia/mistyfile.rsf \
		-icon $(BUILD)/cia.icn -banner $(BUILD)/cia.bnr -DAPP_UNIQUE_ID=$(APP_UNIQUE_ID) \
		-major $(word 1,$(APP_VERSION)) -minor $(word 2,$(APP_VERSION)) -micro $(word 3,$(APP_VERSION))
	@echo built ... $(TARGET).cia, son : $(SON)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@sh $(CURDIR)/../switch/google_client.sh "$(CURDIR)/../google_client.txt" "$(CURDIR)/$(BUILD)/google_client.h" "$(CURDIR)/$(BUILD)/google.o"
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr build build-test MistyFile.3dsx MistyFile.smdh MistyFile.elf MistyFile.cia \
		MistyFileTest.3dsx MistyFileTest.smdh MistyFileTest.elf MistyFileTest.cia

else

all: $(OUTPUT).3dsx

$(OUTPUT).3dsx: $(OUTPUT).elf $(_3DSXDEPS)



$(OUTPUT).elf: $(OFILES)

-include $(OFILES:.o=.d)

endif

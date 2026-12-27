#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=/opt/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

#---------------------------------------------------------------------------------
# Build Modes:
#   nro    -> MonolithNX.nro (standalone hbmenu test app)
#   menu   -> atmosphere/contents/010000000000100B/exefs.nsp (LibraryApplet GPU UI)
#   system -> atmosphere/contents/0100000000001000/exefs.nsp (tiny Core-3 qlaunch)
#---------------------------------------------------------------------------------
BUILD_MODE  ?= nro
TARGET      := MonolithNX
BUILD       := build_$(BUILD_MODE)
INCLUDES    := include src
DATA        :=

APP_TITLE   := Switch Homescreen Replacement
APP_AUTHOR  := m3talun1t3d
APP_VERSION := 1.0.5
APP_ICON    := $(TOPDIR)/icon.jpg

ifeq ($(BUILD_MODE),system)
SOURCES     := system
TARGET      := MonolithSystem
else ifeq ($(BUILD_MODE),hbboot)
SOURCES     := hbboot
TARGET      := hbmenu_trampoline
else
SOURCES     := src
endif

ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS := -g -Wall -O2 -ffunction-sections $(ARCH) $(DEFINES)
CFLAGS += $(INCLUDE) -D__SWITCH__
ifeq ($(BUILD_MODE),menu)
CFLAGS += -DMONOLITH_MENU_APPLET=1
endif

CXXFLAGS := $(CFLAGS) -fno-rtti -std=gnu++17
ASFLAGS  := -g $(ARCH)
LDFLAGS  := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)
export LD := $(CXX)

ifeq ($(BUILD_MODE),system)
LIBS := -lnx -lm
else ifeq ($(BUILD_MODE),hbboot)
LIBS := -lnx
else
LIBS := \
  -lSDL2_image -lSDL2_ttf -lSDL2 -lEGL -lGLESv2 -lglapi -ldrm_nouveau \
  -lcurl -lmbedtls -lmbedx509 -lmbedcrypto \
  -lfreetype -lharfbuzz -lbz2 -lpng -ljpeg -lwebp -lz -lzstd \
  -lnx -lm
endif

PORTLIBS := $(DEVKITPRO)/portlibs/switch
LIBNX    := $(DEVKITPRO)/libnx
LIBDIRS  := $(PORTLIBS) $(LIBNX)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export TOPDIR  := $(CURDIR)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
export OFILES := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o)

export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                  $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                  -I$(PORTLIBS)/include/SDL2 \
                  -I$(CURDIR)/$(BUILD)

export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: all nro menu system hbboot qlaunch sdpack clean

all: nro system menu hbboot

nro:
	@$(MAKE) BUILD_MODE=nro --no-print-directory -C $(CURDIR) _build_nro

system:
	@$(MAKE) BUILD_MODE=system --no-print-directory -C $(CURDIR) _build_system

menu:
	@$(MAKE) BUILD_MODE=menu --no-print-directory -C $(CURDIR) _build_menu

hbboot:
	@$(MAKE) BUILD_MODE=hbboot --no-print-directory -C $(CURDIR) _build_hbboot

qlaunch: system menu hbboot

_build_nro:
	@[ -d build_nro ] || mkdir -p build_nro
	@$(MAKE) BUILD_MODE=nro BUILD=build_nro --no-print-directory -C build_nro -f $(CURDIR)/Makefile $(CURDIR)/MonolithNX.nro

_build_system:
	@[ -d build_system ] || mkdir -p build_system
	@$(MAKE) BUILD_MODE=system BUILD=build_system --no-print-directory -C build_system -f $(CURDIR)/Makefile system_nsp

_build_menu:
	@[ -d build_menu ] || mkdir -p build_menu
	@$(MAKE) BUILD_MODE=menu BUILD=build_menu --no-print-directory -C build_menu -f $(CURDIR)/Makefile menu_nsp

_build_hbboot:
	@[ -d build_hbboot ] || mkdir -p build_hbboot
	@$(MAKE) BUILD_MODE=hbboot BUILD=build_hbboot --no-print-directory -C build_hbboot -f $(CURDIR)/Makefile $(CURDIR)/hbmenu_trampoline.nro

sdpack: nro system menu hbboot
	@rm -rf out/sdcard
	@mkdir -p out/sdcard/atmosphere/contents/0100000000001000
	@mkdir -p out/sdcard/atmosphere/contents/010000000000100B
	@mkdir -p out/sdcard/atmosphere/contents/0100000000001042
	@mkdir -p out/sdcard/switch/MonolithNX
	@mkdir -p out/sdcard/monolith/art
	@mkdir -p out/sdcard/monolith/sfx
	@cp -f out/system_exefs.nsp out/sdcard/atmosphere/contents/0100000000001000/exefs.nsp
	@cp -f out/menu_100B_exefs.nsp out/sdcard/atmosphere/contents/010000000000100B/exefs.nsp
	@cp -f out/menu_1042_exefs.nsp out/sdcard/atmosphere/contents/0100000000001042/exefs.nsp
	@cp -f MonolithNX.nro out/sdcard/switch/MonolithNX/MonolithNX.nro
	@cp -f hbmenu_trampoline.nro out/sdcard/monolith/hbmenu_trampoline.nro
	@cp -f config.default.json out/sdcard/monolith/config.json
	@echo "Packaged SD card layout (0x1000 + 0x100B + 0x1042 + NRO + hbmenu_trampoline) in out/sdcard/"

clean:
	@rm -rf build_nro build_menu build_system build_hbboot out MonolithNX.elf MonolithNX.nro MonolithNX.nacp MonolithSystem.elf hbmenu_trampoline.elf hbmenu_trampoline.nro hbmenu_trampoline.nacp

else

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp
$(OUTPUT).elf: $(OFILES)

system_nsp: $(OUTPUT).elf
	@mkdir -p $(TOPDIR)/out/exefs_system
	@elf2nso $(OUTPUT).elf $(TOPDIR)/out/exefs_system/main
	@npdmtool $(TOPDIR)/system/uSystem.json $(TOPDIR)/out/exefs_system/main.npdm
	@build_pfs0 $(TOPDIR)/out/exefs_system $(TOPDIR)/out/system_exefs.nsp
	@echo "Built qlaunch backend (0100000000001000): $(TOPDIR)/out/system_exefs.nsp"

menu_nsp: $(OUTPUT).elf
	@mkdir -p $(TOPDIR)/out/exefs_menu_100B $(TOPDIR)/out/exefs_menu_1042
	@elf2nso $(OUTPUT).elf $(TOPDIR)/out/exefs_menu_100B/main
	@npdmtool $(TOPDIR)/menu.json $(TOPDIR)/out/exefs_menu_100B/main.npdm
	@build_pfs0 $(TOPDIR)/out/exefs_menu_100B $(TOPDIR)/out/menu_100B_exefs.nsp
	@cp -f $(TOPDIR)/out/exefs_menu_100B/main $(TOPDIR)/out/exefs_menu_1042/main
	@npdmtool $(TOPDIR)/menu_1042.json $(TOPDIR)/out/exefs_menu_1042/main.npdm
	@build_pfs0 $(TOPDIR)/out/exefs_menu_1042 $(TOPDIR)/out/menu_1042_exefs.nsp
	@echo "Built MonolithMenu LibraryApplet UI for BOTH 010000000000100B and 0100000000001042"

-include $(DEPENDS)

endif

# make builds the plugin into build/sd, which is laid out like the SD card. make test runs the tests on this computer.

# This file isn't in git, and can set KAIHEN and CHLORINE.
-include local.mk

ifeq ($(strip $(DEVKITPRO)),)
DEVKITPRO := /opt/devkitpro
endif
VERSION := 1.0.0

# The plugin runtime comes from a kaiHEN checkout. ouncebrew/kaihen#84 adds pluginRunWithStack.
KAIHEN ?= ../kaihen
LIBKAIHEN := $(KAIHEN)/libkaihen
# Chlorine's code reads the crash records and names the programs.
CHLORINE ?= ../Chlorine
CHLORINE_SOURCE := $(CHLORINE)/chlorine-nro/source
ifneq ($(MAKECMDGOALS),clean)
ifeq ($(shell grep -s pluginRunWithStack $(LIBKAIHEN)/include/kaihen/plugin.h),)
$(error Set KAIHEN to a kaiHEN checkout that has pluginRunWithStack: make KAIHEN=path/to/kaihen)
endif
ifeq ($(wildcard $(CHLORINE_SOURCE)/game.c),)
$(error Set CHLORINE to a checkout of Chlorine 1.3.0 or newer: make CHLORINE=path/to/Chlorine)
endif
endif

PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
include $(DEVKITPRO)/libounce/switch2_cpu.mk
ARCH := $(SWITCH2_CPU) -mtp=soft -fPIE
COMMON := $(ARCH) -O2 -g -Wall -Wextra -Wno-format-truncation -ffunction-sections -fdata-sections -MMD -MP \
    -D__SWITCH__ -D__SWITCH2__ -I$(DEVKITPRO)/libounce/include -I$(LIBKAIHEN)/include \
    -I$(DEVKITPRO)/portlibs/switch/include
CFLAGS := -std=gnu11 $(COMMON) -I$(CHLORINE_SOURCE) -DVERSION='"$(VERSION)"'
CXXFLAGS := -std=gnu++20 -Wno-missing-field-initializers -fno-exceptions -fno-rtti $(COMMON)
LDFLAGS := $(ARCH) -specs=$(DEVKITPRO)/libounce/switch.specs -Wl,--gc-sections
LIBS := -L$(DEVKITPRO)/libounce/lib -L$(DEVKITPRO)/portlibs/switch/lib -lz -lstdc++ -lounce_core

NSO := build/sd/kaihen/plugins/chlorinate/chlorinate.nso
OBJS := $(patsubst source/%.c,build/%.o,$(wildcard source/*.c)) \
    $(addprefix build/chlorine/,game.o names.o plugins.o record.o) \
    $(addprefix build/kaihen/,plugin_runtime.o plugin_server.o)

all: $(NSO)

build/%.o: source/%.c Makefile
	@mkdir -p $(@D)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

build/chlorine/%.o: $(CHLORINE_SOURCE)/%.c Makefile
	@mkdir -p $(@D)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

build/kaihen/%.o: $(LIBKAIHEN)/source/%.cpp Makefile
	@mkdir -p $(@D)
	$(PREFIX)g++ $(CXXFLAGS) -c $< -o $@

build/chlorinate.elf: $(OBJS)
	$(PREFIX)gcc $(LDFLAGS) $^ $(LIBS) -o $@

$(NSO): build/chlorinate.elf
	@mkdir -p $(@D)
	$(DEVKITPRO)/tools/bin/elf2nso $< $@

# build/release has the files for a GitHub release: the plugin, and hpak's package.json with this version. The changelog in
# hpak.json starts with the version, so an old one stops the release.
release: $(NSO)
	@grep -qF '"changelog": "$(VERSION): ' hpak.json || \
	    { echo "Update the changelog in hpak.json for $(VERSION)"; exit 1; }
	rm -rf build/release
	mkdir -p build/release
	cp $(NSO) build/release/
	sed 's/@VERSION@/$(VERSION)/' hpak.json > build/release/package.json

clean:
	rm -rf build

TEST := build/test
TEST_FLAGS := -std=gnu11 -g -Wall -Wextra -fsanitize=address,undefined -I$(CHLORINE_SOURCE) -DCARD='"$(TEST)/sd"' \
    -DCHLORINE='"$(TEST)/sd/chlorine"' -DPLUGIN='"$(TEST)/sd/plugin"' -DFOLDER='"$(TEST)/sd/erpt"'
TEST_OBJS := $(addprefix $(TEST)/,test.o folder.o crash.o names.o) \
    $(addprefix $(TEST)/chlorine/,names.o plugins.o record.o)

test: $(TEST)/folder
	@mkdir -p $(TEST)/sd
	$(TEST)/folder

$(TEST)/folder: $(TEST_OBJS)
	c++ -fsanitize=address,undefined $^ -o $@

$(TEST)/test.o: test/folder.c Makefile
	@mkdir -p $(@D)
	cc $(TEST_FLAGS) -MMD -c $< -o $@

$(TEST)/chlorine/%.o: $(CHLORINE_SOURCE)/%.c Makefile
	@mkdir -p $(@D)
	cc $(TEST_FLAGS) -MMD -c $< -o $@

$(TEST)/%.o: source/%.c Makefile
	@mkdir -p $(@D)
	cc $(TEST_FLAGS) -MMD -c $< -o $@

.PHONY: all test release clean
-include $(OBJS:.o=.d) $(TEST_OBJS:.o=.d)

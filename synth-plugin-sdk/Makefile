# Polyend Community Edition Synth Plugin SDK (.psyn) Makefile
# Builds standalone relocatable SD-card synth plugins (/Synths/*.psyn)

SDK_DIR       := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO_ROOT     := $(abspath $(SDK_DIR)/..)

ifneq ($(wildcard $(REPO_ROOT)/agt/10.3/bin/arm-none-eabi-g++),)
  TOOLCHAIN   ?= $(REPO_ROOT)/agt/10.3/bin/arm-none-eabi-
else ifneq ($(wildcard $(REPO_ROOT)/../tracker-ce/agt/10.3/bin/arm-none-eabi-g++),)
  TOOLCHAIN   ?= $(REPO_ROOT)/../tracker-ce/agt/10.3/bin/arm-none-eabi-
else
  TOOLCHAIN   ?= arm-none-eabi-
endif

CXX           := $(TOOLCHAIN)g++
PYTHON        ?= python3
BUILD_DIR     ?= $(SDK_DIR)/build

# Engines described by engines/<name>.psyn.args are built without editing this file, so
# engines added on separate branches do not conflict here. The args file holds the
# psyn_builder.py options (shell quoting, any number per line, # comment lines; no
# --elf/--out). The engine is built from engines/<name>.cpp (plus engines/<name>/*.h)
# into <NAME>.psyn. Extra targets for an engine (preset generators, host tests) go in
# engines/<name>.mk, read here: use the compiler flags below only inside recipes.
PSYN_AUTO_NAMES := $(patsubst $(SDK_DIR)/engines/%.psyn.args,%,$(wildcard $(SDK_DIR)/engines/*.psyn.args))
PSYN_DEPS       := $(SDK_DIR)/include/psyn/psyn_plugin.h $(SDK_DIR)/include/psyn/psyn_cpp_bridge.h $(SDK_DIR)/tools/psyn.ld

define PSYN_AUTO_RULE
$$(BUILD_DIR)/$(2).elf: $$(SDK_DIR)/engines/$(1).cpp $$(wildcard $$(SDK_DIR)/engines/$(1)/*.h) $$(PSYN_DEPS)
	@mkdir -p $$(BUILD_DIR)
	$$(CXX) $$(CXXFLAGS) -I$$(SDK_DIR)/engines $$< $$(LDFLAGS) -o $$@

$$(BUILD_DIR)/$(2).psyn: $$(BUILD_DIR)/$(2).elf $$(SDK_DIR)/engines/$(1).psyn.args $$(SDK_DIR)/tools/psyn_builder.py
	grep -v '^[[:space:]]*#' $$(SDK_DIR)/engines/$(1).psyn.args | \
		xargs $$(PYTHON) $$(SDK_DIR)/tools/psyn_builder.py --elf $$< --out $$@

all: $$(BUILD_DIR)/$(2).psyn
endef
$(foreach n,$(PSYN_AUTO_NAMES),$(eval $(call PSYN_AUTO_RULE,$(n),$(shell echo '$(n)' | tr a-z A-Z))))
-include $(wildcard $(SDK_DIR)/engines/*.mk)
.DEFAULT_GOAL := all

CXXFLAGS      := -std=c++20 -includecstdint -felide-constructors -Wno-psabi \
                 -fno-exceptions -fno-rtti -fno-use-cxa-atexit -fno-threadsafe-statics \
                 -fcheck-new -Wall -Wextra -fno-builtin -fno-common \
                 -ffunction-sections -fdata-sections -ffreestanding \
                 -fsingle-precision-constant -ffast-math -O3 -DNDEBUG \
                 -mcpu=cortex-m7 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 \
                 -mfp16-format=ieee -mword-relocations \
                 -DPRODUCT=WAVE -DPRODUCT_WAVE \
                 -I$(SDK_DIR)/include \
                 -I$(REPO_ROOT)/synth/include \
                 -I$(REPO_ROOT)/synth/config \
                 -I$(REPO_ROOT)/util/include \
                 -I$(REPO_ROOT)/util/3rdparty \
                 -I$(REPO_ROOT)/thirdparty/boost/include \
                 -I$(REPO_ROOT)/thirdparty/enum_util/include

LDFLAGS       := -nostartfiles --specs=nano.specs \
                 -T$(SDK_DIR)/tools/psyn.ld \
                 -Wl,--gc-sections -Wl,--emit-relocs \
                 -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=calloc \
                 -Wl,--wrap=_malloc_r -Wl,--wrap=_free_r -Wl,--wrap=_calloc_r

all: $(BUILD_DIR)/CHIP.psyn $(BUILD_DIR)/OXIDE.psyn

$(BUILD_DIR)/CHIP.elf: $(SDK_DIR)/engines/chip.cpp $(SDK_DIR)/include/psyn/psyn_plugin.h $(SDK_DIR)/include/psyn/psyn_cpp_bridge.h $(SDK_DIR)/tools/psyn.ld
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< $(LDFLAGS) -o $@

$(BUILD_DIR)/OXIDE.elf: $(SDK_DIR)/engines/oxide.cpp $(SDK_DIR)/include/psyn/psyn_plugin.h $(SDK_DIR)/include/psyn/psyn_cpp_bridge.h $(SDK_DIR)/tools/psyn.ld
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< $(LDFLAGS) -o $@

HAS_SAMPLE_SLOTS ?= 0
SUPPORTS_IDLE_SLEEP ?= 1
HAS_VOICE_TICK_IDLE ?= 1
HAS_RANDOMIZE_PATCH ?= 1

$(BUILD_DIR)/CHIP.psyn: $(BUILD_DIR)/CHIP.elf $(SDK_DIR)/tools/psyn_builder.py
	$(PYTHON) $(SDK_DIR)/tools/psyn_builder.py \
		--elf $< \
		--out $@ \
		--code-name "CHIP" \
		--display-name "Chiptune" \
		--patch-folder "CHIP" \
		--type-id-wave 12 \
		--type-id-play-tracker 8 \
		--default-voices 4 \
		--max-voices 8 \
		--output-channels 1 \
		--renders-aux 0 \
		--has-sample-slots $(HAS_SAMPLE_SLOTS) \
		--supports-idle-sleep $(SUPPORTS_IDLE_SLEEP) \
		--has-voice-tick-idle $(HAS_VOICE_TICK_IDLE) \
		--has-randomize-patch $(HAS_RANDOMIZE_PATCH)

$(BUILD_DIR)/OXIDE.psyn: $(BUILD_DIR)/OXIDE.elf $(SDK_DIR)/tools/psyn_builder.py
	$(PYTHON) $(SDK_DIR)/tools/psyn_builder.py \
		--elf $< \
		--out $@ \
		--code-name "OXIDE" \
		--display-name "Oxide" \
		--patch-folder "OXIDE" \
		--type-id-wave 100 \
		--type-id-play-tracker 100 \
		--default-voices 4 \
		--max-voices 8 \
		--output-channels 2 \
		--renders-aux 0 \
		--has-sample-slots 1 \
		--supports-idle-sleep 1 \
		--has-voice-tick-idle 1 \
		--has-randomize-patch 1

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean

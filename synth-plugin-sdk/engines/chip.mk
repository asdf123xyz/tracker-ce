# CHIP extra targets, read by synth-plugin-sdk/Makefile (CHIP.psyn itself has its own rules there).

# Regenerates the CHIP factory patches (tools/chip_presets.py) and checks each one on the build
# machine: it must load with the firmware's decoder, match the plugin's parameters and macros,
# and make sound at a sane level.
#   make chip-presets                        -> sd-card/System/Synths/Patches/CHIP/*.patch
#   make chip-presets CHIP_PATCH_WAVS=dir    -> also renders every patch to dir/<name>.wav
HOST_CXX        ?= g++
HOST_CC         ?= gcc
CHIP_PATCH_DIR  ?= $(REPO_ROOT)/sd-card/System/Synths/Patches/CHIP
CHIP_PATCH_WAVS ?=
CHIP_PB_INCLUDES := -I$(REPO_ROOT)/synth -I$(REPO_ROOT)/util/3rdparty/nanopb
CHIP_CHECK_FLAGS := -std=c++20 -include cstdint -O2 -w -fcheck-new -fno-exceptions -fno-rtti \
                    -fsingle-precision-constant -ffast-math -DNDEBUG -DPRODUCT=WAVE -DPRODUCT_WAVE \
                    -I$(SDK_DIR)/include -I$(REPO_ROOT)/synth/include -I$(REPO_ROOT)/synth/config \
                    -I$(REPO_ROOT)/util/include -I$(REPO_ROOT)/util/3rdparty $(CHIP_PB_INCLUDES)
# The firmware's patch-file decoder, so the factory patches are checked with the real thing.
CHIP_PB_SOURCES := $(REPO_ROOT)/util/3rdparty/nanopb/pb_decode.c \
                   $(REPO_ROOT)/util/3rdparty/nanopb/pb_common.c \
                   $(REPO_ROOT)/synth/source/patch/Patch.pb.c \
                   $(REPO_ROOT)/synth/source/sequencer/Sequence.pb.c

$(BUILD_DIR)/chip_pb.o: $(CHIP_PB_SOURCES)
	@mkdir -p $(BUILD_DIR)/chip_pb
	cd $(BUILD_DIR)/chip_pb && $(HOST_CC) -O2 -w $(CHIP_PB_INCLUDES) -c $(CHIP_PB_SOURCES)
	$(HOST_CC) -r -o $@ $(BUILD_DIR)/chip_pb/*.o

$(BUILD_DIR)/chip_patch_check: $(SDK_DIR)/tools/chip_patch_check.cpp $(SDK_DIR)/engines/chip.cpp $(BUILD_DIR)/chip_pb.o
	@mkdir -p $(BUILD_DIR)
	$(HOST_CXX) $(CHIP_CHECK_FLAGS) $< $(BUILD_DIR)/chip_pb.o -o $@

# Generated into a staging folder first, so only this set is checked (not the other patches that
# live in CHIP_PATCH_DIR) and nothing is installed unless the check passes.
chip-presets: $(BUILD_DIR)/chip_patch_check
	rm -rf $(BUILD_DIR)/chip_patches
	$(PYTHON) $(SDK_DIR)/tools/chip_presets.py $(BUILD_DIR)/chip_patches
	$(if $(CHIP_PATCH_WAVS),@mkdir -p $(CHIP_PATCH_WAVS))
	$(BUILD_DIR)/chip_patch_check $(BUILD_DIR)/chip_patches $(CHIP_PATCH_WAVS)
	@mkdir -p $(CHIP_PATCH_DIR)
	cp $(BUILD_DIR)/chip_patches/*.patch $(CHIP_PATCH_DIR)/

.PHONY: chip-presets

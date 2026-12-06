# WEAVE extra targets, read by synth-plugin-sdk/Makefile (WEAVE.psyn itself: weave.psyn.args).

WEAVE_SOURCES := $(SDK_DIR)/engines/weave.cpp $(wildcard $(SDK_DIR)/engines/weave/*.h)

# Offline check of WEAVE on the build machine (no hardware needed): drives the plugin through the
# real .psyn ABI and verifies every model's level/tuning plus the Carry / Strike behaviour.
#   make weave-test                      -> run all checks
#   make weave-test WEAVE_ARGS="demo d"  -> also writes audition .wav files into directory d
HOST_CXX      ?= g++
HOST_CC       ?= gcc
WEAVE_ARGS    ?=
WEAVE_PATCH_DIR ?= $(REPO_ROOT)/sd-card/System/Synths/Patches/WEAVE
WEAVE_PB_INCLUDES := -I$(REPO_ROOT)/synth -I$(REPO_ROOT)/util/3rdparty/nanopb
WEAVE_TEST_FLAGS := -std=c++20 -include cstdint -O2 -w -fcheck-new -fno-exceptions -fno-rtti \
                    -fsingle-precision-constant -ffast-math -DNDEBUG -DPRODUCT=WAVE -DPRODUCT_WAVE \
                    -I$(SDK_DIR)/include -I$(SDK_DIR)/engines -I$(REPO_ROOT)/synth/include \
                    -I$(REPO_ROOT)/synth/config -I$(REPO_ROOT)/util/include -I$(REPO_ROOT)/util/3rdparty \
                    $(WEAVE_PB_INCLUDES)
# The firmware's patch-file decoder, so the factory patches are checked with the real thing.
WEAVE_PB_SOURCES := $(REPO_ROOT)/util/3rdparty/nanopb/pb_decode.c \
                    $(REPO_ROOT)/util/3rdparty/nanopb/pb_common.c \
                    $(REPO_ROOT)/synth/source/patch/Patch.pb.c \
                    $(REPO_ROOT)/synth/source/sequencer/Sequence.pb.c

$(BUILD_DIR)/weave_pb.o: $(WEAVE_PB_SOURCES)
	@mkdir -p $(BUILD_DIR)/weave_pb
	cd $(BUILD_DIR)/weave_pb && $(HOST_CC) -O2 -w $(WEAVE_PB_INCLUDES) -c $(WEAVE_PB_SOURCES)
	$(HOST_CC) -r -o $@ $(BUILD_DIR)/weave_pb/*.o

$(BUILD_DIR)/weave_test: $(SDK_DIR)/engines/weave/host_test.cpp $(WEAVE_SOURCES) $(BUILD_DIR)/weave_pb.o
	@mkdir -p $(BUILD_DIR)
	$(HOST_CXX) $(WEAVE_TEST_FLAGS) $< $(BUILD_DIR)/weave_pb.o -o $@

weave-test: $(BUILD_DIR)/weave_test
	$(BUILD_DIR)/weave_test $(WEAVE_ARGS)

# Regenerates the WEAVE factory patches (tools/weave_presets.py) and checks each one: it must load
# with the firmware's decoder, match the plugin's parameters and make sound.
#   make weave-presets                          -> sd-card/System/Synths/Patches/WEAVE/*.patch
#   make weave-presets WEAVE_PATCH_WAVS=dir     -> also renders every patch to dir/<name>.wav
WEAVE_PATCH_WAVS ?=
weave-presets: $(BUILD_DIR)/weave_test
	$(PYTHON) $(SDK_DIR)/tools/weave_presets.py $(WEAVE_PATCH_DIR)
	$(BUILD_DIR)/weave_test patches $(WEAVE_PATCH_DIR) $(WEAVE_PATCH_WAVS)

.PHONY: weave-test weave-presets

# DRONE extra targets, read by synth-plugin-sdk/Makefile (DRONE.psyn itself: drone.psyn.args).

# Regenerate the DRONE factory patch bank (sd-card/System/Synths/Patches/DRONE/*.patch).
drone-presets:
	$(PYTHON) $(SDK_DIR)/tools/drone_presets.py

.PHONY: drone-presets

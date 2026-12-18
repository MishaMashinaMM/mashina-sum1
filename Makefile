CC      ?= cc
SUM1_VERSION ?= $(shell if [ -n "$${GITHUB_REF_NAME}" ] && [ "$${GITHUB_REF_NAME#v}" != "$${GITHUB_REF_NAME}" ]; then printf '%s' "$${GITHUB_REF_NAME#v}"; elif [ -n "$${GITEA_REF_NAME}" ] && [ "$${GITEA_REF_NAME#v}" != "$${GITEA_REF_NAME}" ]; then printf '%s' "$${GITEA_REF_NAME#v}"; else v=`git -c safe.directory='*' describe --tags --abbrev=0 2>/dev/null`; printf '%s' "$${v#v}"; fi)
ifeq ($(strip $(SUM1_VERSION)),)
  override SUM1_VERSION := 0.4.0
endif
override SUM1_VERSION := $(patsubst v%,%,$(strip $(SUM1_VERSION)))
export SUM1_VERSION
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O2 -Isrc -DS1_VERSION=\"$(SUM1_VERSION)\"

BUILD_DIR := build
DIST_DIR  := $(BUILD_DIR)/dist

.PHONY: all bbs test firmware dist docker-build clean

all: test

bbs:
	python3 scripts/pack_bbs.py

$(BUILD_DIR)/test_spike: tests/test_spike.c src/mix/s1_dsp.h src/mix/s1_stream.c src/mix/s1_stream.h src/mix/s1_vocoder.c src/mix/s1_vocoder.h src/mix/s1_autotune.c src/mix/s1_autotune.h src/mix/s1_choir.c src/mix/s1_choir.h src/mix/s1_mixer.c src/mix/s1_mixer.h src/midi/s1_midi_ctrl.c src/midi/s1_midi_ctrl.h src/midi/s1_midi_remote.c src/midi/s1_midi_remote.h src/store/s1_store.c src/store/s1_store.h src/ui/s1_text.c src/ui/s1_text.h src/ui/s1_palette.h src/ui/s1_splash.c src/ui/s1_splash.h src/ui/s1_splash_glyphs.inc src/ui/s1_ui.c src/ui/s1_ui.h src/usb/uac_host_desc.h src/debug/s1_diag.c src/debug/s1_diag.h src/debug/s1_rpc.c src/debug/s1_rpc.h src/debug/s1_wifi_cfg.h src/core/s1_proto.c src/core/s1_proto.h src/net/s1_mini_tcp.c src/net/s1_mini_tcp.h src/net/s1_usb_ncm.c src/net/s1_usb_ncm.h src/net/bbs_assets.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) tests/test_spike.c src/mix/s1_stream.c src/mix/s1_vocoder.c src/mix/s1_autotune.c src/mix/s1_choir.c src/mix/s1_mixer.c src/midi/s1_midi_ctrl.c src/midi/s1_midi_remote.c src/store/s1_store.c src/ui/s1_text.c src/ui/s1_splash.c src/ui/s1_ui.c src/debug/s1_diag.c src/debug/s1_rpc.c src/core/s1_proto.c src/net/s1_mini_tcp.c src/net/s1_usb_ncm.c -o $@

$(BUILD_DIR)/test_fm1_printf: tests/test_fm1_printf.c src/platform/fm1/s1_libc.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) tests/test_fm1_printf.c -o $@

test: bbs $(BUILD_DIR)/test_spike $(BUILD_DIR)/test_fm1_printf
	./$(BUILD_DIR)/test_spike
	./$(BUILD_DIR)/test_fm1_printf
	node tests/test_bbs.mjs

# Flashable FM-1 package (run inside the WL82 Docker image, see README)
firmware: bbs
	python3 scripts/build_fwsc.py

# Package distributable firmware & helper scripts with SHA256 checksums
dist: test
	@rm -rf $(DIST_DIR) && mkdir -p $(DIST_DIR)
	cp README.md LICENSE scripts/fm1_flash.py scripts/s1_debug.py $(DIST_DIR)/
	@if [ -f $(BUILD_DIR)/fm1/sum1.fwsc ]; then cp $(BUILD_DIR)/fm1/sum1.fwsc $(BUILD_DIR)/fm1/sum1.bin $(DIST_DIR)/; fi
	@if [ -f $(BUILD_DIR)/fm1/fm1_install.py ]; then cp $(BUILD_DIR)/fm1/fm1_install.py $(DIST_DIR)/; fi
	@for f in $(BUILD_DIR)/fm1/LICENSE-* $(BUILD_DIR)/fm1/NOTICE-*; do [ -f "$$f" ] && cp "$$f" $(DIST_DIR)/ || true; done
	cd $(DIST_DIR) && sha256sum * > SHA256SUMS.txt
	tar -czf $(BUILD_DIR)/sum1-dist.tar.gz -C $(DIST_DIR) .
	@echo "Packaged $(BUILD_DIR)/sum1-dist.tar.gz"

# Run the exact Gitea DinD containerized build locally
docker-build:
	docker build -f docker/Dockerfile.build -t sum1-builder:local .
	docker run --rm -u $$(id -u):$$(id -g) -v "$$(pwd):/work" -w /work sum1-builder:local sh -c "make clean && make all && make dist"

clean:
	rm -rf $(BUILD_DIR)

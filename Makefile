CC      ?= cc
SUM1_VERSION ?= $(shell if [ -n "$${GITHUB_REF_NAME}" ] && [ "$${GITHUB_REF_NAME#v}" != "$${GITHUB_REF_NAME}" ]; then printf '%s' "$${GITHUB_REF_NAME#v}"; elif [ -n "$${GITEA_REF_NAME}" ] && [ "$${GITEA_REF_NAME#v}" != "$${GITEA_REF_NAME}" ]; then printf '%s' "$${GITEA_REF_NAME#v}"; else v=`git -c safe.directory='*' describe --tags --abbrev=0 2>/dev/null`; printf '%s' "$${v#v}"; fi)
ifeq ($(strip $(SUM1_VERSION)),)
  override SUM1_VERSION := 0.4.0
endif
override SUM1_VERSION := $(patsubst v%,%,$(strip $(SUM1_VERSION)))
export SUM1_VERSION
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O2 -Isrc -DS1_VERSION=\"$(SUM1_VERSION)\"

BUILD_DIR := build

.PHONY: all test firmware clean

all: test

$(BUILD_DIR)/test_spike: tests/test_spike.c src/mix/s1_stream.c src/mix/s1_stream.h src/mix/s1_mixer.c src/mix/s1_mixer.h src/ui/s1_text.c src/ui/s1_text.h src/ui/s1_ui.c src/ui/s1_ui.h src/usb/uac_host_desc.h src/debug/s1_diag.c src/debug/s1_diag.h src/debug/s1_rpc.c src/debug/s1_rpc.h src/debug/s1_wifi_cfg.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) tests/test_spike.c src/mix/s1_stream.c src/mix/s1_mixer.c src/ui/s1_text.c src/ui/s1_ui.c src/debug/s1_diag.c src/debug/s1_rpc.c -o $@

test: $(BUILD_DIR)/test_spike
	./$(BUILD_DIR)/test_spike

# Flashable FM-1 package (run inside the WL82 Docker image, see README)
firmware:
	python3 scripts/build_fwsc.py

clean:
	rm -rf $(BUILD_DIR)

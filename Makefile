# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
# evdi-aoa-display
PREFIX  ?= /usr/local
CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra
PKGS     = libusb-1.0 gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 libpipewire-0.3
EVDI_CFLAGS ?=
EVDI_LIBS   ?= -levdi
VERSION := $(shell sed -n 's/^#define VERSION "\(.*\)"/\1/p' host/main.c)
ARCH    ?= $(shell uname -m)

BUILD = build
SRCS  = host/main.c host/aoa.c host/edid.c host/encoder.c host/audio.c
BIN   = $(BUILD)/evdi-aoa-display
APKS  = $(BUILD)/evdi-aoa-display-headless.apk $(BUILD)/evdi-aoa-display-launcher.apk

.PHONY: all host apk install-apk dist release clean

all: host apk

host: $(BIN)

# make EVDI=bundled: link a static libevdi into the binary instead of the
# system one (release builds do this, see scripts/libevdi.sh)
ifeq ($(EVDI),bundled)
EVDI_DIR    = $(BUILD)/libevdi
EVDI_CFLAGS = -I$(EVDI_DIR)/library
EVDI_LIBS   = $(EVDI_DIR)/library/libevdi.a
$(BIN): $(EVDI_LIBS)
$(EVDI_LIBS):
	scripts/libevdi.sh $(EVDI_DIR)
endif

$(BIN): $(SRCS) host/*.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(EVDI_CFLAGS) $(shell pkg-config --cflags $(PKGS)) \
		-o $@ $(SRCS) $(EVDI_LIBS) $(shell pkg-config --libs $(PKGS)) -lpthread -lm

ANDROID_SRC = $(shell find android -type f -not -path 'android/build/*')

apk: $(APKS)

$(BUILD)/evdi-aoa-display-%.apk: $(ANDROID_SRC)
	@mkdir -p $(BUILD)
	android/build.sh $@ $*

# make install-apk [VARIANT=launcher]
VARIANT ?= headless
install-apk: $(BUILD)/evdi-aoa-display-$(VARIANT).apk
	adb install -r $<

# Release tarball: the binary plus what install.sh needs, so it installs
# without building. Use EVDI=bundled for a binary that runs on most distros.
DIST = evdi-aoa-display-$(VERSION)-$(ARCH)
dist: host
	rm -rf $(BUILD)/dist/$(DIST) $(BUILD)/dist/$(DIST).tar.gz
	mkdir -p $(BUILD)/dist/$(DIST)/build
	cp -r install.sh system README.md LICENSE $(BUILD)/dist/$(DIST)/
	cp $(BIN) $(BUILD)/dist/$(DIST)/build/
	if [ "$(EVDI)" = bundled ]; then cp $(EVDI_DIR)/library/LICENSE \
		$(BUILD)/dist/$(DIST)/LICENSE.libevdi; fi
	tar -C $(BUILD)/dist --sort=name --owner=0 --group=0 --numeric-owner \
		-czf $(BUILD)/dist/$(DIST).tar.gz $(DIST)
	@echo "built $(BUILD)/dist/$(DIST).tar.gz"

# Release APKs signed with your key:
#   KEYSTORE=key.p12 KEY_ALIAS=alias KS_PASS=... KEY_PASS=... make release
release:
	@test -n "$$KEYSTORE" || { echo "set KEYSTORE, KEY_ALIAS, KS_PASS, KEY_PASS" >&2; exit 1; }
	@mkdir -p $(BUILD)/release
	android/build.sh $(BUILD)/release/evdi-aoa-display-headless.apk headless
	android/build.sh $(BUILD)/release/evdi-aoa-display-launcher.apk launcher

clean:
	rm -rf $(BUILD) android/build

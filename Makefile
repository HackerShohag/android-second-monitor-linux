# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
# evdi-aoa-display
PREFIX  ?= /usr/local
CC      ?= cc
CFLAGS  ?= -O2 -g -Wall -Wextra
PKGS     = libusb-1.0 gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0 libpipewire-0.3
EVDI_CFLAGS ?=
EVDI_LIBS   ?= -levdi

BUILD = build
SRCS  = host/main.c host/aoa.c host/edid.c host/encoder.c host/audio.c
BIN   = $(BUILD)/evdi-aoa-display
APKS  = $(BUILD)/evdi-aoa-display-headless.apk $(BUILD)/evdi-aoa-display-launcher.apk

.PHONY: all host apk install-apk release clean

all: host apk

host: $(BIN)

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

# Release APKs signed with your key:
#   KEYSTORE=key.p12 KEY_ALIAS=alias KS_PASS=... KEY_PASS=... make release
release: host
	@test -n "$$KEYSTORE" || { echo "set KEYSTORE, KEY_ALIAS, KS_PASS, KEY_PASS" >&2; exit 1; }
	@mkdir -p $(BUILD)/release
	android/build.sh $(BUILD)/release/evdi-aoa-display-headless.apk headless
	android/build.sh $(BUILD)/release/evdi-aoa-display-launcher.apk launcher
	cp $(BIN) $(BUILD)/release/evdi-aoa-display-x86_64

clean:
	rm -rf $(BUILD) android/build

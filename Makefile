# Makefile for BreezyBox ESP32 project
# Wraps idf.py with ESP-IDF environment setup

IDF_PATH ?= $(HOME)/esp/esp-idf
SHELL    := /bin/bash
PORT     ?= /dev/ttyUSB0

# Board selection: ESP32-8048S043C (4.3-inch display)
export BOARD_ESP32_8048S043C := 1

# Source ESP-IDF environment before every idf.py invocation
IDF := . $(IDF_PATH)/export.sh 2>/dev/null &&

.PHONY: build flash monitor clean fullclean menuconfig patch

build:
	$(IDF) idf.py build

flash:
	$(IDF) idf.py -p $(PORT) flash

monitor:
	$(IDF) idf.py -p $(PORT) monitor

flash-monitor:
	$(IDF) idf.py -p $(PORT) flash monitor

clean:
	$(IDF) idf.py clean

fullclean:
	$(IDF) idf.py fullclean

menuconfig:
	$(IDF) idf.py menuconfig

# Apply local patches to managed components.
# Patches live in patches/ and use git-style a/b prefixes (-p1).
# --forward skips already-applied patches instead of failing.
patch:
	@for p in patches/*.patch; do \
		echo "Applying $$p ..."; \
		patch -p1 --forward < "$$p" || true; \
	done

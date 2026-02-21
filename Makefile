# Makefile for BreezyBox ESP32 project
# Wraps idf.py with ESP-IDF environment setup

IDF_PATH ?= $(HOME)/esp/esp-idf
SHELL    := /bin/bash
PORT     ?= /dev/ttyUSB0

# Source ESP-IDF environment before every idf.py invocation
IDF := . $(IDF_PATH)/export.sh 2>/dev/null &&

.PHONY: build flash monitor clean fullclean menuconfig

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

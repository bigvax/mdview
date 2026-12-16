CC ?= cc
FAR2L_ROOT ?= $(firstword $(wildcard $(HOME)/tmp/far2l ../far2l /usr/src/far2l /usr/include/far2l))
FAR2L_INC ?= $(firstword $(wildcard $(FAR2L_ROOT)/far2l/far2sdk $(FAR2L_ROOT)/far2sdk $(FAR2L_ROOT)))
WINPORT_INC ?= $(firstword $(wildcard $(FAR2L_ROOT)/WinPort $(FAR2L_ROOT)))
CFLAGS ?= -O2
CFLAGS += -std=gnu11 -Wall -Wextra -Wformat=2 -fPIC

VERSION := 1.7
TARGET := build/mdview.far-plug-wide
RELEASE_TAR := build/mdview-$(VERSION)-linux-x86_64.tar.gz
SRCS := src/md_render.c src/md_plugin.c
HDRS := src/md_render.h
PLUGIN_DIR := /usr/lib/far2l/Plugins/mdview
INSTALL_DIR := $(PLUGIN_DIR)/plug

.PHONY: all check-sdk test install release clean

all: $(TARGET)

check-sdk:
	@test -f "$(FAR2L_INC)/farplug-wide.h" || { \
		echo "Error: farplug-wide.h not found. Pass FAR2L_ROOT=/path/to/far2l" >&2; \
		exit 1; \
	}

$(TARGET): check-sdk $(SRCS) $(HDRS) Makefile
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(FAR2L_INC) -I$(WINPORT_INC) -shared -o $@ $(SRCS) $(LDFLAGS) $(LDLIBS)

release: $(TARGET) README.md LICENSE doc/README.md doc/CHANGELOG.md
	rm -rf build/stage
	mkdir -p build/stage/mdview/plug
	cp $(TARGET) build/stage/mdview/plug/mdview.far-plug-wide
	cp hlf/*.hlf build/stage/mdview/
	cp hlf/*.hlf build/stage/mdview/plug/
	cp -r README.md LICENSE doc build/stage/mdview/
	tar -czf $(RELEASE_TAR) -C build/stage mdview

install: $(TARGET)
	sudo mkdir -p $(INSTALL_DIR)
	sudo install -m 0755 $(TARGET) $(INSTALL_DIR)/
	sudo install -m 0644 hlf/*.hlf $(PLUGIN_DIR)/
	sudo install -m 0644 hlf/*.hlf $(INSTALL_DIR)/

clean:
	$(RM) -r build

test: src/md_render.c src/md_render.h tests/test_render.c
	mkdir -p build
	$(CC) -std=gnu11 -Wall -Wextra -Wformat=2 -g -fsanitize=address,undefined -Isrc -o build/test_render src/md_render.c tests/test_render.c
	./build/test_render

CC ?= cc
FAR2L_ROOT ?= $(firstword $(wildcard $(HOME)/tmp/far2l ../far2l /usr/src/far2l /usr/include/far2l))
FAR2L_INC ?= $(firstword $(wildcard $(FAR2L_ROOT)/far2l/far2sdk $(FAR2L_ROOT)/far2sdk $(FAR2L_ROOT)))
WINPORT_INC ?= $(firstword $(wildcard $(FAR2L_ROOT)/WinPort $(FAR2L_ROOT)))
CFLAGS ?= -O2
CFLAGS += -std=gnu11 -Wall -Wextra -Wformat=2 -fPIC

VERSION := 2.1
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

deb: build/mdview.far-plug-wide
	@rm -rf build/deb/mdview_$(VERSION)_amd64 build/mdview_$(VERSION)_amd64.deb
	@mkdir -p build/deb/mdview_$(VERSION)_amd64/DEBIAN \
	  build/deb/mdview_$(VERSION)_amd64/usr/lib/far2l/Plugins/mdview/plug \
	  build/deb/mdview_$(VERSION)_amd64/usr/share/doc/mdview \
	  build/deb/mdview_$(VERSION)_amd64/etc/skel/.config/far2l/plugins/mdview
	@install -m 0755 build/mdview.far-plug-wide build/deb/mdview_$(VERSION)_amd64/usr/lib/far2l/Plugins/mdview/plug/
	@install -m 0644 hlf/*.hlf build/deb/mdview_$(VERSION)_amd64/usr/lib/far2l/Plugins/mdview/
	@install -m 0644 hlf/*.hlf build/deb/mdview_$(VERSION)_amd64/usr/lib/far2l/Plugins/mdview/plug/
	@install -m 0644 mdview.conf build/deb/mdview_$(VERSION)_amd64/etc/skel/.config/far2l/plugins/mdview/
	@install -m 0644 README.md LICENSE mdview.conf doc/* build/deb/mdview_$(VERSION)_amd64/usr/share/doc/mdview/
	@printf '%s\n' \
	  'Package: mdview' \
	  'Version: $(VERSION)' \
	  'Section: utils' \
	  'Priority: optional' \
	  'Architecture: amd64' \
	  'Depends: far2l, libc6' \
	  'Maintainer: bigvax <bigvax@https://github.com>' \
	  'Homepage: https://github.com' \
	  'Description: Markdown preview plugin for far2l with 24-bit TrueColor' \
	  ' Renders Markdown files, GFM tables, YAML frontmatter, syntax-highlighted' \
	  ' fenced code blocks, anchors, TOC (F6), folding (Space), and HLF help (F1).' \
	  > build/deb/mdview_$(VERSION)_amd64/DEBIAN/control
	@dpkg-deb --build --root-owner-group build/deb/mdview_$(VERSION)_amd64 build/mdview_$(VERSION)_amd64.deb

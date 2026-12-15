CC ?= cc
FAR2L_ROOT ?= /home/max/tmp/far2l
FAR2L_INC ?= $(FAR2L_ROOT)/far2l/far2sdk
WINPORT_INC ?= $(FAR2L_ROOT)/WinPort
CFLAGS ?= -O2
CFLAGS += -std=gnu11 -Wall -Wextra -Wformat=2 -fPIC

TARGET := build/mdview.far-plug-wide
SRCS := src/md_render.c src/md_plugin.c
HDRS := src/md_render.h
INSTALL_DIR := /usr/lib/far2l/Plugins/mdview/plug

.PHONY: all install clean

all: $(TARGET)

$(TARGET): $(SRCS) $(HDRS) Makefile
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(FAR2L_INC) -I$(WINPORT_INC) -shared -o $@ $(SRCS) $(LDFLAGS) $(LDLIBS)

install: $(TARGET)
	sudo mkdir -p $(INSTALL_DIR)
	sudo install -m 0755 $(TARGET) $(INSTALL_DIR)/

clean:
	$(RM) -r build

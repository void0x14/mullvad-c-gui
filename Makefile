CC      ?= cc
PKGS    := gtk+-3.0 gio-2.0
CFLAGS  += -O2 -Wall -Wextra -Wno-unused-parameter -std=c11
CFLAGS  += $(shell pkg-config --cflags $(PKGS))
LDFLAGS += $(shell pkg-config --libs $(PKGS))

PREFIX  ?= /usr/local
DESTDIR ?=
VERSION := 1.0.0
TARGET  := mullvad-c-gui

BINDIR  := $(DESTDIR)$(PREFIX)/bin
APPDIR  := $(DESTDIR)$(PREFIX)/share/applications
ICONDIR := $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps

all: $(TARGET)

$(TARGET): mullvad-c-gui.c
	$(CC) $(CFLAGS) -DAPP_VERSION='"$(VERSION)"' -o $@ $< $(LDFLAGS)

install: $(TARGET)
	install -Dm755 $(TARGET) $(BINDIR)/$(TARGET)
	install -Dm644 mullvad-c-gui.desktop $(APPDIR)/mullvad-vpn.desktop
	install -Dm644 icons/mullvad-c-gui.svg $(ICONDIR)/mullvad-c-gui.svg

uninstall:
	rm -f $(BINDIR)/$(TARGET)
	rm -f $(APPDIR)/mullvad-vpn.desktop
	rm -f $(ICONDIR)/mullvad-c-gui.svg

check: $(TARGET)
	./$(TARGET) --version

clean:
	rm -f $(TARGET)

.PHONY: all install uninstall check clean

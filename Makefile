# fcft is linked directly: its .pc pulls in tllist, a header-only build dep.
VERSION = 0.1
PREFIX  = /usr/local
PKG_CONFIG = pkg-config
PKGS    = wlroots-0.20 wayland-server xkbcommon libinput pixman-1 libdrm libpng

MCFLAGS = -Iprotocols -std=c11 -pedantic -Wall -Wextra -Wno-unused-parameter -O2 \
          -D_POSIX_C_SOURCE=200809L -DWLR_USE_UNSTABLE -DVERSION=\"$(VERSION)\" \
          `$(PKG_CONFIG) --cflags $(PKGS)` $(CPPFLAGS) $(CFLAGS)
MLIBS   = $(LDFLAGS) `$(PKG_CONFIG) --libs $(PKGS)` -lfcft -lm

all: moonchild

config.h:
	cp config.def.h $@

moonchild: moonchild.c config.h protocols/wlr-layer-shell-unstable-v1-protocol.h
	$(CC) $(MCFLAGS) -o $@ moonchild.c $(MLIBS)

protocols/wlr-layer-shell-unstable-v1-protocol.h: protocols/wlr-layer-shell-unstable-v1.xml
	wayland-scanner server-header $< $@

clean:
	rm -f moonchild protocols/*-protocol.h

install: moonchild
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/wayland-sessions \
	         $(DESTDIR)$(PREFIX)/share/xdg-desktop-portal
	cp -f moonchild $(DESTDIR)$(PREFIX)/bin
	cp -f moonchild.desktop $(DESTDIR)$(PREFIX)/share/wayland-sessions
	cp -f moonchild-portals.conf $(DESTDIR)$(PREFIX)/share/xdg-desktop-portal

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/moonchild \
	      $(DESTDIR)$(PREFIX)/share/wayland-sessions/moonchild.desktop \
	      $(DESTDIR)$(PREFIX)/share/xdg-desktop-portal/moonchild-portals.conf

.PHONY: all clean install uninstall

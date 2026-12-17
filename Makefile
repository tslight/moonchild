VERSION = 0.1
PREFIX  = /usr/local
MANPREFIX = $(PREFIX)/share/man
PKG_CONFIG = pkg-config
PKGS    = wlroots-0.20 wayland-server xkbcommon libinput

# DEBUG=1 make: symbols and debugger-friendly optimisation; the default is stripped -O2
ifdef DEBUG
OPT     = -Og -g
else
OPT     = -O2
STRIP   = -s
endif

MCFLAGS = -Iprotocols -std=c11 -pedantic -Wall -Wextra -Wno-unused-parameter $(OPT) \
          -D_POSIX_C_SOURCE=200809L -DWLR_USE_UNSTABLE -DVERSION=\"$(VERSION)\" \
          `$(PKG_CONFIG) --cflags $(PKGS)` $(CPPFLAGS) $(CFLAGS)
MLIBS   = $(STRIP) $(LDFLAGS) `$(PKG_CONFIG) --libs $(PKGS)` -lm

all: moonchild

moonchild: moonchild.c config.h protocols/wlr-layer-shell-unstable-v1-protocol.h
	$(CC) $(MCFLAGS) -o $@ moonchild.c $(MLIBS)

protocols/wlr-layer-shell-unstable-v1-protocol.h: protocols/wlr-layer-shell-unstable-v1.xml
	wayland-scanner server-header $< $@

clean:
	rm -f moonchild protocols/*-protocol.h

test:
	sh test/run.sh

install: moonchild
	install -Dm755 moonchild $(DESTDIR)$(PREFIX)/bin/moonchild
	install -Dm644 moonchild.desktop $(DESTDIR)$(PREFIX)/share/wayland-sessions/moonchild.desktop
	install -Dm644 moonchild.1 $(DESTDIR)$(MANPREFIX)/man1/moonchild.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/moonchild \
	      $(DESTDIR)$(PREFIX)/share/wayland-sessions/moonchild.desktop \
	      $(DESTDIR)$(MANPREFIX)/man1/moonchild.1

.PHONY: all clean test install uninstall

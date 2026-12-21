CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
GTK = $(shell pkg-config --cflags --libs gtksourceview-5)
PREFIX ?= $(HOME)/.local

coconut: coconut.c markup.c markup.h multiple.c multiple.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $< markup.c multiple.c -o $@ $(GTK)

install: coconut
	install -Dm644 -t "$(DESTDIR)$(PREFIX)/share/coconut/language-specs" assets/language-specs/*.lang
	install -Dm755 coconut $(DESTDIR)$(PREFIX)/bin/coconut
	install -Dm644 coconut.desktop $(DESTDIR)$(PREFIX)/share/applications/coconut.desktop

clean:
	rm -f coconut coconut-test

.PHONY: clean install

.PHONY: check
check:
	$(CC) $(CPPFLAGS) $(CFLAGS) test.c markup.c multiple.c -o coconut-test $(GTK)
	G_DEBUG=fatal-criticals ./coconut-test
	rm -f coconut-test

FLATPAK_ID = io.github.pyluyten.Coconut
FLATPAK_BUNDLE = dist/Coconut-$(shell flatpak --default-arch).flatpak

.PHONY: flatpak
flatpak:
	mkdir -p dist
	flatpak-builder --disable-rofiles-fuse --force-clean --repo=dist/repo --default-branch=stable dist/build $(FLATPAK_ID).yml
	flatpak build-bundle --runtime-repo=https://flathub.org/repo/flathub.flatpakrepo dist/repo $(FLATPAK_BUNDLE) $(FLATPAK_ID) stable

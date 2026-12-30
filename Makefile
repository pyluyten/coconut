CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
GTK = $(shell pkg-config --cflags --libs gtksourceview-5)
PREFIX ?= $(HOME)/.local

FLATPAK_ID = io.github.pyluyten.Coconut
METAINFO = packaging/$(FLATPAK_ID).metainfo.xml
VERSION := $(shell awk -F'"' '/<release version=/{print $$2; exit}' $(METAINFO))
ifeq ($(strip $(VERSION)),)
$(error Missing release version in $(METAINFO))
endif
VERSION_FLAG = -DCOCONUT_VERSION='"$(VERSION)"'

coconut: coconut.c markup.c markup.h multiple.c multiple.h history.c history.h $(METAINFO) Makefile
	$(CC) $(CPPFLAGS) $(VERSION_FLAG) $(CFLAGS) $< markup.c multiple.c history.c -o $@ $(GTK)

install: coconut
	install -Dm644 -t "$(DESTDIR)$(PREFIX)/share/coconut/language-specs" assets/language-specs/*.lang
	install -Dm755 coconut $(DESTDIR)$(PREFIX)/bin/coconut
	install -Dm644 assets/coconut.png $(DESTDIR)$(PREFIX)/share/coconut/coconut.png
	install -Dm644 coconut.desktop $(DESTDIR)$(PREFIX)/share/applications/coconut.desktop

clean:
	rm -f coconut coconut-test

.PHONY: clean install

.PHONY: check
check:
	$(CC) $(CPPFLAGS) $(VERSION_FLAG) $(CFLAGS) test.c markup.c multiple.c history.c -o coconut-test $(GTK)
	G_DEBUG=fatal-criticals ./coconut-test
	rm -f coconut-test

ARCH = $(shell flatpak --default-arch)
FLATPAK_BUNDLE = dist/Coconut-$(ARCH).flatpak
ARCHIVE = dist/coconut-$(VERSION)-linux-$(ARCH).tar.gz

.PHONY: version
version:
	@echo $(VERSION)

.PHONY: release-notes
TAG ?= v$(VERSION)
release-notes:
	@if [ "$(TAG)" != "v$(VERSION)" ]; then \
		echo "Expected tag v$(VERSION) from $(METAINFO), got $(TAG)" >&2; exit 1; \
	fi
	@awk -v version="$(VERSION)" '/^## / { if (found) exit; found = ($$2 == version); next } found && NF { print; notes++ } END { if (!notes) { print "Missing notes for " version " in CHANGELOG.md" > "/dev/stderr"; exit 1 } }' CHANGELOG.md

.PHONY: flatpak
flatpak:
	mkdir -p dist
	flatpak-builder --disable-rofiles-fuse --force-clean --repo=dist/repo --default-branch=stable dist/build $(FLATPAK_ID).yml
	flatpak build-bundle --runtime-repo=https://flathub.org/repo/flathub.flatpakrepo dist/repo $(FLATPAK_BUNDLE) $(FLATPAK_ID) stable

.PHONY: release
release: flatpak
	tar -czf "$(ARCHIVE)" -C dist/build/files bin/coconut share/coconut \
		share/applications share/icons share/metainfo share/licenses/$(FLATPAK_ID)/LICENSE \
		libexec/coconut/git share/licenses/git
	cd dist && sha256sum "$(notdir $(FLATPAK_BUNDLE))" "$(notdir $(ARCHIVE))" > SHA256SUMS
	cd dist && sha256sum --check SHA256SUMS

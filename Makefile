CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
GTK = $(shell pkg-config --cflags --libs gtksourceview-5)
PREFIX ?= $(HOME)/.local

coconut: coconut.c markup.c markup.h
	$(CC) $(CFLAGS) $< markup.c -o $@ $(GTK)

install: coconut
	install -Dm644 -t "$(DESTDIR)$(PREFIX)/share/coconut/language-specs" assets/language-specs/*.lang
	install -Dm755 coconut $(DESTDIR)$(PREFIX)/bin/coconut
	install -Dm644 coconut.desktop $(DESTDIR)$(PREFIX)/share/applications/coconut.desktop

clean:
	rm -f coconut coconut-test

.PHONY: clean install

.PHONY: check
check:
	$(CC) $(CFLAGS) test.c markup.c -o coconut-test $(GTK)
	G_DEBUG=fatal-criticals ./coconut-test
	rm -f coconut-test

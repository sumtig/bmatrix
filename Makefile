CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr/local

all: bmatrix

bmatrix: bmatrix.c
	$(CC) $(CFLAGS) -o $@ bmatrix.c

run: bmatrix
	./bmatrix

install: bmatrix
	install -Dm755 bmatrix "$(DESTDIR)$(PREFIX)/bin/bmatrix"
	install -Dm644 README.md "$(DESTDIR)$(PREFIX)/share/doc/bmatrix/README.md"

clean:
	rm -f bmatrix

.PHONY: all run clean install

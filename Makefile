CFLAGS ?= -O2 -Wall -Wextra -Wpedantic
override CFLAGS += -std=c11 -D_POSIX_C_SOURCE=200809L

PREFIX ?= /usr/local

byte-cutter: byte-cutter.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

install: byte-cutter
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	install -m 755 byte-cutter $(DESTDIR)$(PREFIX)/bin/byte-cutter

clean:
	rm -f byte-cutter

.PHONY: install clean

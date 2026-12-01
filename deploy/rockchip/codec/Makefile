CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /opt/qtremotedesktop-codec

kms-source: kms-source.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(shell pkg-config --cflags libdrm) $< $(LDFLAGS) $(shell pkg-config --libs libdrm) -o $@

install: kms-source
	install -d "$(DESTDIR)$(PREFIX)"
	install -m 0755 kms-source "$(DESTDIR)$(PREFIX)"
	install -m 0644 scanout.py "$(DESTDIR)$(PREFIX)"

.PHONY: install

CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /opt/qtremotedesktop-codec

all: kms-source kms-updates

kms-source: kms-source.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(shell pkg-config --cflags libdrm) $< $(LDFLAGS) $(shell pkg-config --libs libdrm) -o $@

kms-updates: kms-updates.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -O3 -std=c++14 -Wall -Wextra $(shell pkg-config --cflags libdrm libjpeg) $< $(LDFLAGS) $(shell pkg-config --libs libdrm libjpeg) -ldl -o $@

kms-damage-opencl.so: kms-damage-opencl.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -O3 -std=c++14 -Wall -Wextra -fPIC -shared $< $(LDFLAGS) -l:libOpenCL.so.1 -o $@

install-opencl: kms-damage-opencl.so
	install -d "$(DESTDIR)$(PREFIX)"
	install -m 0755 $< "$(DESTDIR)$(PREFIX)"

install: all
	install -d "$(DESTDIR)$(PREFIX)"
	install -m 0755 kms-source kms-updates "$(DESTDIR)$(PREFIX)"
	install -m 0644 scanout.py interactive-power.py "$(DESTDIR)$(PREFIX)"

.PHONY: all install install-opencl

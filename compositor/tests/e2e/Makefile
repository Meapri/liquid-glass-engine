.PHONY: all
B := ../../build/e2e
P := $(shell pkg-config --variable=pkgdatadir wayland-protocols)
all: $(B)/client $(B)/headless_gpu.so $(B)/headless_cursor.so
$(B)/headless_cursor.so: headless_cursor.cpp $(B)/gen
	$(CXX) -std=c++23 -shared -fPIC -O2 $< -o $@ $(shell pkg-config --cflags aquamarine hyprutils pixman-1 libdrm)
$(B)/headless_gpu.so: headless_gpu.c $(B)/gen
	$(CC) -shared -fPIC -O2 $< -o $@
$(B)/client: client.c $(B)/gen
	$(CC) -std=gnu17 -O1 -g -Wall -Wextra -I$(B) client.c $(B)/*.c -o $@ $(shell pkg-config --cflags --libs wayland-client cairo)
$(B)/gen: Makefile ../../../protocol/lumen-glass-v1.xml wlr-layer-shell-unstable-v1.xml
	mkdir -p $(B)
	set -e; for f in lumen-glass-v1=../../../protocol/lumen-glass-v1.xml wlr-layer-shell=wlr-layer-shell-unstable-v1.xml \
	  viewporter=$(P)/stable/viewporter/viewporter.xml xdg-shell=$(P)/stable/xdg-shell/xdg-shell.xml \
	  ext-session-lock=$(P)/staging/ext-session-lock/ext-session-lock-v1.xml; do \
	  wayland-scanner client-header $${f#*=} $(B)/$${f%%=*}-client.h; wayland-scanner private-code $${f#*=} $(B)/$${f%%=*}.c; done
	touch $@

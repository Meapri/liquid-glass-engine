# lumen-glass.so for the exact Hyprland binary installed on this machine.
B        := build
HYPRLAND ?= /usr/bin/Hyprland
PREFIX   ?= $(HOME)/.local/lib
XML      := ../protocol/lumen-glass-v1.xml
WARN     := -Wall -Wextra -Wpedantic
COMMON   := -O2 -g1 -fPIC -fvisibility=hidden -fno-semantic-interposition -ffunction-sections -fdata-sections $(WARN)
CXXFLAGS := -fvisibility-inlines-hidden
HOSTFLAGS = $(shell pkg-config --cflags hyprland lua | sed 's/-I/-isystem /g')
BUILD_ID  = $(shell readelf -n $(HYPRLAND) | sed -n 's/.*Build ID: //p')
CORE     := $(B)/core.o $(B)/gl.o $(B)/lua_config.o

all: $(B)/lumen-glass.so

$(B):
	mkdir -p $@
$(B)/lumen-glass-v1-server.h: $(XML) | $(B)
	wayland-scanner server-header $< $@
$(B)/lumen-glass-v1-client.h: $(XML) | $(B)
	wayland-scanner client-header $< $@
$(B)/lumen-glass-v1.c: $(XML) | $(B)
	wayland-scanner private-code $< $@

$(B)/shim.so: protocol_shim.c protocol_shim.h $(B)/lumen-glass-v1.c $(B)/lumen-glass-v1-server.h
	$(CC) -std=c17 $(COMMON) -shared -I$(B) -I. protocol_shim.c $(B)/lumen-glass-v1.c -o $@ -Wl,-z,defs -lwayland-server
$(B)/shim_blob.o: shim_blob.S $(B)/shim.so
	$(CC) -c -DSHIM_PATH='"$(B)/shim.so"' $< -o $@

# -fno-gnu-unique: one unique symbol (std::regex has some) and dlclose never lets the plugin go, so the
# next load gets the old code again.
$(CORE): $(B)/%.o: %.cpp DESIGN.hpp core.hpp gl.hpp lua_config.hpp shaders.hpp | $(B)
	$(CXX) -std=c++20 $(COMMON) $(CXXFLAGS) -fno-gnu-unique -c $< -o $@
# Relinks nothing by itself: a new Hyprland needs `make clean all`.
$(B)/host.o: host.cpp DESIGN.hpp core.hpp gl.hpp lua_config.hpp protocol_shim.h reveal.hpp $(HYPRLAND) | $(B)
	test -n "$(BUILD_ID)"
	$(CXX) -std=c++23 $(COMMON) $(CXXFLAGS) -fno-gnu-unique $(HOSTFLAGS) -DLUMEN_HOST_BUILD_ID='"$(BUILD_ID)"' -c $< -o $@

# Hyprland itself provides the GLES, EGL, Lua and wayland-server symbols.
$(B)/lumen-glass.so: $(CORE) $(B)/host.o $(B)/shim_blob.o
	$(CXX) -shared -fPIC -Wl,-z,relro,-z,now,--gc-sections $^ -o $@

install: $(B)/lumen-glass.so
	mkdir -p $(PREFIX)
	cp $< $(PREFIX)/lumen-glass.so.tmp && mv $(PREFIX)/lumen-glass.so.tmp $(PREFIX)/lumen-glass.so

test: all
	$(MAKE) -C tests

clean:
	rm -rf $(B)

.PHONY: all install test clean

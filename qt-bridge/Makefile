# LumenGlass QML plugin: make, make check, make install
CXX       ?= g++
CXXFLAGS  ?= -O2 -g
QT        := Qt6Quick Qt6WaylandClient wayland-client
QTVER     := $(shell pkg-config --modversion Qt6Gui)
QTINC     := $(shell pkg-config --variable=includedir Qt6Gui)
MOC       := $(shell pkg-config --variable=libexecdir Qt6Core)/moc
PROTO     := ../protocol/lumen-glass-v1.xml
B         := build
DEST      ?= $(HOME)/.config/quickshell/LumenGlass

FLAGS     := -std=c++20 -Wall -Wextra -fPIC -fvisibility=hidden -DQT_NO_KEYWORDS -I. -Isrc -I$(B)
# qpa/qplatformwindow_p.h is private: rebuild after every Qt update.
QTFLAGS   := $(shell pkg-config --cflags $(QT)) $(foreach m,QtCore QtGui,-isystem $(QTINC)/$(m)/$(QTVER) -isystem $(QTINC)/$(m)/$(QTVER)/$(m))
SERVER    := $(shell pkg-config --cflags --libs wayland-server)

OBJS := $(addprefix $(B)/,manager.o controller.o items.o plugin.o moc_manager.o moc_controller.o moc_items.o lumen-glass-v1.o)
XDG  := $(shell pkg-config --variable=pkgdatadir wayland-protocols)/stable/xdg-shell/xdg-shell.xml
LAYER := tests/protocol/wlr-layer-shell-unstable-v1.xml

all: $(B)/LumenGlass/liblumenglassqml.so $(B)/LumenGlass/qmldir

$(B)/LumenGlass/liblumenglassqml.so: $(OBJS)
	@mkdir -p $(@D)
	$(CXX) -shared -Wl,--no-undefined $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs $(QT))

$(B)/LumenGlass/qmldir: qmldir
	@mkdir -p $(@D)
	cp $< $@

$(B)/%.o: src/%.cpp $(wildcard src/*.hpp) $(B)/lumen-glass-v1-client-protocol.h $(B)/plugin.moc
	$(CXX) $(FLAGS) $(CXXFLAGS) $(QTFLAGS) -c $< -o $@
$(B)/moc_%.o: $(B)/moc_%.cpp
	$(CXX) $(FLAGS) $(CXXFLAGS) $(QTFLAGS) -c $< -o $@
$(B)/moc_%.cpp: src/%.hpp | $(B)
	$(MOC) $(filter -D% -I%,$(QTFLAGS)) -p . $< -o $@
$(B)/plugin.moc: src/plugin.cpp src/items.hpp | $(B)
	$(MOC) $(filter -D% -I%,$(QTFLAGS)) $< -o $@

$(B)/lumen-glass-v1-client-protocol.h: $(PROTO) | $(B)
	wayland-scanner client-header $< $@
$(B)/lumen-glass-v1.c: $(PROTO) | $(B)
	wayland-scanner private-code $< $@
$(B)/lumen-glass-v1.o: $(B)/lumen-glass-v1.c
	$(CC) -O2 -fPIC -c $< -o $@

# ---- Tests ----
$(B)/wire_test: tests/wire_test.cpp src/wire.hpp ../compositor/DESIGN.hpp | $(B)
	$(CXX) -std=c++20 -Wall -Wextra -g -Isrc -I../compositor $< -o $@

# "namespace" is an argument name in layer-shell and a keyword in C++.
$(B)/%-server.h: | $(B)
	wayland-scanner server-header $(filter %/$*.xml,$(PROTO) $(XDG) $(LAYER)) $@
	sed -i 's/\*namespace\b/*name_space/' $@
$(B)/%-code.o: | $(B)
	wayland-scanner private-code $(filter %/$*.xml,$(PROTO) $(XDG) $(LAYER)) $(B)/$*-code.c
	$(CC) -O2 -c $(B)/$*-code.c -o $@
MOCK := lumen-glass-v1 xdg-shell wlr-layer-shell-unstable-v1
$(B)/mock_compositor: tests/mock_compositor.cpp $(MOCK:%=$(B)/%-server.h) $(MOCK:%=$(B)/%-code.o)
	$(CXX) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -g -I$(B) $< $(filter %.o,$^) $(SERVER) -o $@

check: all $(B)/wire_test $(B)/mock_compositor
	$(B)/wire_test
	python3 tests/run.py

install: all
	install -Dm755 $(B)/LumenGlass/liblumenglassqml.so $(DEST)/liblumenglassqml.so.new
	mv -f $(DEST)/liblumenglassqml.so.new $(DEST)/liblumenglassqml.so
	install -Dm644 $(B)/LumenGlass/qmldir $(DEST)/qmldir

$(B):
	mkdir -p $@
clean:
	rm -rf $(B)
.PHONY: all check install clean
.SECONDARY:

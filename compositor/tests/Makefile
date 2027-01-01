B     := ../build/tests
FLAGS := -std=c++20 -O1 -g -Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
DEPS  := $(wildcard ../*.hpp ../*.cpp ipr/*) check.hpp

run: $(B)/core_test $(B)/lua_test $(B)/gl_test
	$(B)/core_test
	$(B)/lua_test
	ASAN_OPTIONS=detect_leaks=0 $(B)/gl_test # Mesa keeps its own allocations

$(B):
	mkdir -p $@
$(B)/core_test: core_test.cpp $(DEPS) | $(B)
	$(CXX) $(FLAGS) $< ../core.cpp -o $@
$(B)/lua_test: lua_test.cpp $(DEPS) | $(B)
	$(CXX) $(FLAGS) $< ../core.cpp ../lua_config.cpp -o $@ $(shell pkg-config --libs lua)
$(B)/gl_test: gl_test.cpp $(DEPS) | $(B)
	$(CXX) $(FLAGS) -DFIXTURES='"$(CURDIR)/ipr/"' $< ../core.cpp ../gl.cpp -o $@ -lEGL -lGLESv2

.PHONY: run

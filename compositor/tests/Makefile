B     := ../build/tests
FLAGS := -std=c++20 -O1 -g -Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
DEPS  := $(wildcard ../*.hpp ../*.cpp ipr/* dark-reference/*) check.hpp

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
# the plugin before light glass changed, in a namespace of its own
$(B)/dark-%.o: dark-reference/%.cpp $(DEPS) | $(B)
	$(CXX) $(FLAGS) -Dglass=darkReference -c $< -o $@
$(B)/gl_test: gl_test.cpp $(B)/dark-core.o $(B)/dark-gl.o $(DEPS) | $(B)
	$(CXX) $(FLAGS) -DFIXTURES='"$(CURDIR)/ipr/"' $< ../core.cpp ../gl.cpp $(B)/dark-core.o $(B)/dark-gl.o -o $@ -lEGL -lGLESv2

.PHONY: run

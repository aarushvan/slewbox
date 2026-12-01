ifeq ($(origin CXX),default)
CXX = clang++
endif
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra

.PHONY: build test test-web bench clean

build: build/slewbox

test: build/dsp_test
	./build/dsp_test

test-web: build/slewbox
	node tests/worklet_test.mjs ./build/slewbox

bench: build/dsp_test
	./build/dsp_test --bench

build/slewbox: src/main.cpp src/dsp.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/main.cpp $(LDFLAGS) $(LDLIBS) -o $@

build/dsp_test: tests/dsp_test.cpp src/dsp.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/dsp_test.cpp $(LDFLAGS) $(LDLIBS) -o $@

clean:
	rm -rf build

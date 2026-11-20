CXX ?= g++
CPPFLAGS += -Isrc
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic

CORE := src/hash_tables.cpp src/graph.cpp
BENCHMARK := src/main.cpp src/workloads.cpp
HEADERS := $(wildcard src/*.hpp)

.PHONY: all test

all: build/t14

build:
	mkdir -p $@

build/t14: $(CORE) $(BENCHMARK) $(HEADERS) | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CORE) $(BENCHMARK) $(LDFLAGS) $(LDLIBS) -o $@

build/hash-tables-test: $(CORE) tests/hash_tables_test.cpp $(HEADERS) | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CORE) tests/hash_tables_test.cpp $(LDFLAGS) $(LDLIBS) -o $@

test: build/hash-tables-test
	./build/hash-tables-test

# SPDX-License-Identifier: GPL-3.0-or-later
B ?= build
PSBC ?= third_party/ps5-opengl/third_party/opengnm-psbc
FGNG ?= third_party/fgng
CXXFLAGS ?= -O2 -g -std=c++17 -Wall -Wextra
CFLAGS ?= -O2 -g -std=gnu11 -Wall -Wextra
LIB := src/dll.cpp src/spirv_rewrite.cpp src/graph.cpp
HEADERS := $(wildcard src/*.h) $(B)/gen/pyramid_spv.h

all: $(B)/lsfg-convert $(B)/packcheck $(B)/rewrite_tool

$(B)/gen/pyramid_spv.h: shaders/pyramid.comp tools/spv2h.py
	@mkdir -p $(B)/gen
	glslangValidator -V --target-env vulkan1.1 -o $(B)/gen/pyramid.raw $< > $(B)/gen/pyramid.log
	spirv-opt -O --strip-debug --target-env=vulkan1.1 $(B)/gen/pyramid.raw -o $(B)/gen/pyramid.bin
	python3 -I tools/spv2h.py $(B)/gen/pyramid.bin kPyramidSpv $@

$(B)/lsfg-convert: src/main.cpp src/compile.cpp $(LIB) $(HEADERS)
	$(CXX) $(CXXFLAGS) -I$(B)/gen -I$(PSBC)/libpsbc -o $@ src/main.cpp src/compile.cpp $(LIB) $(PSBC)/libpsbc.a -lm -pthread

$(B)/rewrite_tool: tests/rewrite_tool.cpp src/spirv_rewrite.cpp src/spirv_rewrite.h
	@mkdir -p $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/rewrite_tool.cpp src/spirv_rewrite.cpp

$(B)/packcheck: tests/packcheck.c
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -I$(FGNG) -o $@ $< $(FGNG)/gpu/ng_graph.c $(FGNG)/gpu/ng_gpu_words.c

.PHONY: all

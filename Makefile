# SPDX-License-Identifier: GPL-3.0-or-later
B ?= build
PSBC ?= third_party/ps5-opengl/third_party/opengnm-psbc
FGNG ?= third_party/fgng
CXXFLAGS ?= -O2 -g -std=c++17 -Wall -Wextra
CFLAGS ?= -O2 -g -std=gnu11 -Wall -Wextra
LIB := src/dll.cpp src/spirv_rewrite.cpp src/graph.cpp
HEADERS := $(wildcard src/*.h) $(B)/gen/pyramid_spv.h

VKH ?= third_party/ps5-opengl/third_party/Vulkan-Headers/include
VK := -I$(VKH) -l:libvulkan.so.1

all: $(B)/lsfg-convert $(B)/packcheck $(B)/rewrite_tool $(B)/packplay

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

$(B)/packplay: tests/packplay.cpp tests/vk.h
	@mkdir -p $(B)
	$(CXX) $(CXXFLAGS) -Wno-missing-field-initializers -I$(FGNG) -o $@ $< $(VK)



DROIDDECK_LSFG ?= /nonexistent
REF := $(addprefix $(DROIDDECK_LSFG)/lsfg_,chain.cpp alpha.cpp beta.cpp gamma.cpp delta.cpp mipmaps.cpp generate.cpp common.cpp shaders.cpp dll.cpp)

$(B)/refchain: tests/refchain.cpp tests/vk.h
	$(CXX) $(CXXFLAGS) -std=c++20 -w -Itests/shim -I$(DROIDDECK_LSFG) -o $@ $< $(REF) $(VK)

$(B)/equiv: tests/equiv.cpp tests/vk.h src/dll.cpp src/spirv_rewrite.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -Wno-missing-field-initializers -o $@ $< src/dll.cpp src/spirv_rewrite.cpp $(VK)

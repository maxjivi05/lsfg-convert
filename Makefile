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

.PHONY: all
all: $(B)/lsfg-convert $(B)/lsfg-convert-c $(B)/lsfg-convert-helper $(B)/packcheck $(B)/rewrite_tool $(B)/packplay $(B)/equiv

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

$(B)/lsfg-convert-c: src/convert_cli.c src/lsfg_convert.cpp src/compile.cpp $(LIB) $(HEADERS)
	$(CC) $(CFLAGS) -c -o $(B)/convert_cli.o src/convert_cli.c
	$(CXX) $(CXXFLAGS) -I$(B)/gen -I$(PSBC)/libpsbc -o $@ $(B)/convert_cli.o src/lsfg_convert.cpp src/compile.cpp $(LIB) $(PSBC)/libpsbc.a -lm -pthread

$(B)/lsfg-convert-helper: src/console_helper.c src/lsfg_convert.cpp src/compile.cpp $(LIB) $(HEADERS)
	$(CC) $(CFLAGS) -c -o $(B)/console_helper.o src/console_helper.c
	$(CXX) $(CXXFLAGS) -I$(B)/gen -I$(PSBC)/libpsbc -o $@ $(B)/console_helper.o src/lsfg_convert.cpp src/compile.cpp $(LIB) $(PSBC)/libpsbc.a -lm -pthread

PS5_CC := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
PS5_CXX := $(PS5_PAYLOAD_SDK)/bin/prospero-clang++

$(B)/lsfg-convert-ps5.elf: src/convert_cli.c src/lsfg_convert.cpp src/compile.cpp $(LIB) $(HEADERS)
	$(PS5_CC) -O2 -std=gnu11 -Wall -Wextra -c -o $(B)/convert_cli.ps5.o src/convert_cli.c
	$(PS5_CXX) -O2 -std=c++17 -Wall -Wextra -I$(B)/gen -I$(PSBC)/libpsbc -Wl,--gc-sections -s -o $@ $(B)/convert_cli.ps5.o src/lsfg_convert.cpp src/compile.cpp $(LIB) $(PSBC)/libpsbc.ps5.a -lpthread

$(B)/lsfg-convert.elf: src/console_helper.c src/lsfg_convert.cpp src/compile.cpp $(LIB) $(HEADERS)
	$(PS5_CC) -O2 -std=gnu11 -Wall -Wextra -c -o $(B)/console_helper.ps5.o src/console_helper.c
	$(PS5_CXX) -O2 -std=c++17 -Wall -Wextra -I$(B)/gen -I$(PSBC)/libpsbc -Wl,--gc-sections -s -o $@ $(B)/console_helper.ps5.o src/lsfg_convert.cpp src/compile.cpp $(LIB) $(PSBC)/libpsbc.ps5.a -lpthread

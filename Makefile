CC       = gcc
CXX      = g++
PYTHON   ?= python3
PIO      ?= pio
CFLAGS   ?= -O2
CXXFLAGS ?= -O2
SANITIZE ?= -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

# gnu99 is the oldest C dialect the firmware frameworks build with
# (Arduino-ESP32 2.x, STM32duino). -Wpedantic keeps out GNU extensions.
WARNINGS := -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wsign-conversion \
            -Wdouble-promotion -Wfloat-equal -Wformat=2 -Wundef -Wcast-qual -Wcast-align=strict \
            -Wwrite-strings -Wpointer-arith -Wnull-dereference -Wduplicated-cond \
            -Wduplicated-branches -Wlogical-op -Wredundant-decls -Wmissing-declarations \
            -Wswitch-enum -Wswitch-default -Wvla -Walloca -Wimplicit-fallthrough=5 -Wunused-macros \
            -Wstrict-overflow=2
C_ONLY   := -std=gnu99 $(WARNINGS) -Wstrict-prototypes -Wmissing-prototypes \
            -Wold-style-definition -Wnested-externs -Wbad-function-cast -Wjump-misses-init $(CFLAGS)
CXX_ONLY := -std=gnu++11 $(WARNINGS) -Wold-style-cast -Wuseless-cast \
            -Wzero-as-null-pointer-constant $(CXXFLAGS)

BUILD    := build
SOURCES  := src/mecp.c src/mecp.h
VECTORS  := test/data/upstream/freetext/tests.json

LLVM_VERSION := 23.1.8
TOOLS        := .tools
CLANG_TIDY   := $(TOOLS)/bin/clang-tidy
CLANG_FORMAT := $(TOOLS)/bin/clang-format
LLVM_TOOLS   := $(TOOLS)/llvm-$(LLVM_VERSION)
FORMATTED    := src/mecp.c src/mecp.h test/test_mecp.c test/fuzz_mecp.c examples/DecodeEncode/DecodeEncode.ino

FUZZ_CC      ?= clang
FUZZ_SECONDS ?= 60

.PHONY: lib test fuzz lint format footprint clean

lib: $(BUILD)/libmecp.a $(BUILD)/header_cpp.o

$(BUILD):
	mkdir -p $@

$(BUILD)/mecp.o: $(SOURCES) | $(BUILD)
	$(CC) $(C_ONLY) -Isrc -c src/mecp.c -o $@

$(BUILD)/libmecp.a: $(BUILD)/mecp.o
	$(AR) rcs $@ $^

# The header compiled as C++.
$(BUILD)/header_cpp.o: src/mecp.h | $(BUILD)
	echo '#include "mecp.h"' | $(CXX) $(CXX_ONLY) -Isrc -x c++ -c - -o $@

$(BUILD)/vectors.h: $(VECTORS) tools/gen_vectors.py | $(BUILD)
	$(PYTHON) -I tools/gen_vectors.py $(VECTORS) $@

# test_c_<MECP_CONVENTIONS>_<MECP_ENCODER>, for every level with and without
# the encoder.
LEVELS  := 1 2 3 4 5 6 7 8 9
C_TESTS := $(foreach level,$(LEVELS),$(BUILD)/test_c_$(level)_1 $(BUILD)/test_c_$(level)_0)

$(BUILD)/test_c_%: test/test_mecp.c $(SOURCES) $(BUILD)/vectors.h
	$(CC) $(C_ONLY) $(SANITIZE) -DMECP_CONVENTIONS=$(word 1,$(subst _, ,$*)) \
		-DMECP_ENCODER=$(word 2,$(subst _, ,$*)) -Isrc -I$(BUILD) test/test_mecp.c src/mecp.c -o $@

# The same tests compiled as C++, against the library compiled as C.
$(BUILD)/test_cpp: test/test_mecp.c $(BUILD)/mecp.o $(BUILD)/vectors.h
	$(CXX) $(CXX_ONLY) -Isrc -I$(BUILD) -x c++ test/test_mecp.c -x none $(BUILD)/mecp.o -o $@

# The tests built at another level than the library, which must not link.
$(BUILD)/test_mismatched.o: test/test_mecp.c $(SOURCES) $(BUILD)/vectors.h
	$(CC) $(C_ONLY) -DMECP_CONVENTIONS=MECP_THROUGH_GPS -Isrc -I$(BUILD) -c test/test_mecp.c -o $@

test: lib $(C_TESTS) $(BUILD)/test_cpp $(BUILD)/test_mismatched.o
	for test in $(C_TESTS) $(BUILD)/test_cpp; do ./$$test || exit 1; done
	$(CC) $(BUILD)/test_mismatched.o $(BUILD)/mecp.o -o $(BUILD)/test_mismatched 2>&1 | \
		grep -q "undefined reference to .mecp_decode_3conventions_48codes_200freetext"
	$(CC) -std=gnu99 -DMECP_CONVENTIONS=MECP_THROUGH_GSP -Isrc -c src/mecp.c -o /dev/null 2>&1 | \
		grep -q "MECP_CONVENTIONS must be"

$(BUILD)/fuzz_mecp: test/fuzz_mecp.c $(SOURCES) | $(BUILD)
	$(FUZZ_CC) -std=gnu99 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -Isrc \
		test/fuzz_mecp.c src/mecp.c -o $@

# The seed corpus: each conformance input as a file.
$(BUILD)/fuzz_corpus: $(VECTORS) | $(BUILD)
	mkdir -p $@
	$(PYTHON) -I -c 'import json, pathlib, sys; [pathlib.Path(sys.argv[2], str(index)).write_bytes(case["input"].encode()) for index, case in enumerate(json.load(open(sys.argv[1], encoding="utf-8")))]' $(VECTORS) $@

# Inputs up to 1024 bytes, so oversize messages are cut too. A failing input
# is saved in $(BUILD)/.
fuzz: $(BUILD)/fuzz_mecp $(BUILD)/fuzz_corpus
	$(BUILD)/fuzz_mecp -max_total_time=$(FUZZ_SECONDS) -max_len=1024 -artifact_prefix=$(BUILD)/ $(BUILD)/fuzz_corpus

$(LLVM_TOOLS):
	$(PYTHON) -m venv $(TOOLS)
	$(TOOLS)/bin/pip install --quiet clang-tidy==$(LLVM_VERSION) clang-format==$(LLVM_VERSION)
	touch $@

format: $(LLVM_TOOLS)
	$(CLANG_FORMAT) -i $(FORMATTED)

lint: $(LLVM_TOOLS) $(BUILD)/vectors.h
	$(CLANG_FORMAT) --dry-run --Werror $(FORMATTED)
	$(CLANG_TIDY) src/mecp.c test/test_mecp.c test/fuzz_mecp.c -- -std=gnu99 -Isrc -I$(BUILD)
	$(CLANG_TIDY) src/mecp.c test/test_mecp.c -- -std=gnu99 -DMECP_CONVENTIONS=MECP_CODES_ONLY -DMECP_ENCODER=0 -Isrc \
		-I$(BUILD)
	$(CC) $(C_ONLY) -fanalyzer -Isrc -I$(BUILD) -c src/mecp.c -o /dev/null
	$(CC) $(C_ONLY) -fanalyzer -Isrc -I$(BUILD) -c test/test_mecp.c -o /dev/null
	$(CC) $(C_ONLY) -fanalyzer -Isrc -c test/fuzz_mecp.c -o /dev/null

# Builds the example for each board in test/platformio.ini from the packed
# library, the files that get published, then measures them.
footprint: | $(BUILD)
	rm -rf $(BUILD)/package $(BUILD)/pio
	mkdir -p $(BUILD)/package/mecp
	$(PIO) pkg pack --output $(BUILD)/package/mecp.tar.gz
	tar -xzf $(BUILD)/package/mecp.tar.gz -C $(BUILD)/package/mecp
	$(PIO) ci --lib=$(BUILD)/package/mecp --project-conf=test/platformio.ini --build-dir=$(BUILD)/pio \
		--keep-build-dir examples/DecodeEncode/DecodeEncode.ino
	$(PYTHON) -I tools/footprint.py $(BUILD)/pio $(BUILD)/footprint

clean:
	rm -rf $(BUILD)

CXX      = g++
PYTHON   ?= python3
PIO      ?= pio
CXXFLAGS ?= -O2
SANITIZE ?= -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

# gnu++11 is the oldest C++ dialect the firmware frameworks build with
# (Arduino-ESP32 2.x, Adafruit nRF52).
# Adafruit nRF52 and STM32 build without exceptions or RTTI.
WARNINGS := -Wall -Wextra -Werror -Wshadow -Wconversion -Wsign-conversion \
            -Wdouble-promotion -Wfloat-equal -Wformat=2 -Wundef -Wcast-qual -Wcast-align=strict \
            -Wwrite-strings -Wpointer-arith -Wnull-dereference -Wduplicated-cond \
            -Wduplicated-branches -Wlogical-op -Wredundant-decls -Wmissing-declarations \
            -Wswitch-enum -Wswitch-default -Wvla -Walloca -Wimplicit-fallthrough=5 -Wunused-macros \
            -Wstrict-overflow=2
CXX_FLAGS := -std=gnu++11 -fno-exceptions -fno-rtti $(WARNINGS) -Wold-style-cast -Wuseless-cast \
             -Wzero-as-null-pointer-constant $(CXXFLAGS)

# Symbols of the heap and the C++ runtime, which the library must not need.
RUNTIME_SYMBOLS := _Zn[wa].*|_Zd[la].*|malloc|calloc|realloc|free|__cxa_.*|__gxx_personality.*|_ZSt.*|_ZNSt.*|_ZTI.*

BUILD    := build
SOURCES  := src/mecp.cpp src/mecp.h
VECTORS  := test/data/upstream/freetext/tests.json

LLVM_VERSION := 23.1.8
TOOLS        := .tools
CLANG_TIDY   := $(TOOLS)/bin/clang-tidy
CLANG_FORMAT := $(TOOLS)/bin/clang-format
LLVM_TOOLS   := $(TOOLS)/llvm-$(LLVM_VERSION)
FORMATTED    := src/mecp.cpp src/mecp.h test/test_mecp.cpp test/fuzz_mecp.cpp test/footprint.cpp

# clang-tidy reads the C++ headers of the GCC that builds the library.
TIDY_FLAGS   := -std=gnu++11 --gcc-install-dir=$(dir $(shell $(CXX) -print-libgcc-file-name)) -Isrc -I$(BUILD)

FUZZ_CXX     ?= clang++
FUZZ_SECONDS ?= 60

.PHONY: lib test fuzz lint format footprint clean

lib: $(BUILD)/libmecp.a

$(BUILD):
	mkdir -p $@

$(BUILD)/mecp.o: $(SOURCES) | $(BUILD)
	$(CXX) $(CXX_FLAGS) -Isrc -c src/mecp.cpp -o $@

$(BUILD)/libmecp.a: $(BUILD)/mecp.o
	$(AR) rcs $@ $^

$(BUILD)/vectors.h: $(VECTORS) tools/gen_vectors.py | $(BUILD)
	$(PYTHON) -I tools/gen_vectors.py $(VECTORS) $@

# test_<MECP_CONVENTIONS>_<MECP_ENCODER>, for every level with and without
# the encoder.
LEVELS := 1 2 3 4 5 6 7 8 9
TESTS  := $(foreach level,$(LEVELS),$(BUILD)/test_$(level)_1 $(BUILD)/test_$(level)_0)

$(BUILD)/test_%: test/test_mecp.cpp $(SOURCES) $(BUILD)/vectors.h
	$(CXX) $(CXX_FLAGS) $(SANITIZE) -DMECP_CONVENTIONS=$(word 1,$(subst _, ,$*)) \
		-DMECP_ENCODER=$(word 2,$(subst _, ,$*)) -Isrc -I$(BUILD) test/test_mecp.cpp src/mecp.cpp -o $@

test: lib $(TESTS)
	for test in $(TESTS); do ./$$test || exit 1; done
	if nm -uj $(BUILD)/mecp.o | grep -xE '$(RUNTIME_SYMBOLS)'; then exit 1; fi
	$(CXX) -std=gnu++11 -DMECP_CONVENTIONS=MECP_THROUGH_GSP -Isrc -c src/mecp.cpp -o /dev/null 2>&1 | \
		grep -q "MECP_CONVENTIONS must be"
	printf '%s\n' '#include <mecp.h>' 'int main() { mecp::Message message; return mecp::Message::decode("", message); }' | \
		$(CXX) -std=gnu++11 -DMECP_CONVENTIONS=MECP_THROUGH_GPS -Isrc -x c++ - -x none $(BUILD)/libmecp.a -o /dev/null 2>&1 | \
		grep -q 'undefined reference to .mecp::through_gps::Message::decode'

$(BUILD)/fuzz_mecp: test/fuzz_mecp.cpp $(SOURCES) | $(BUILD)
	$(FUZZ_CXX) -std=gnu++11 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -Isrc \
		test/fuzz_mecp.cpp src/mecp.cpp -o $@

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
	$(CLANG_TIDY) src/mecp.cpp test/test_mecp.cpp test/fuzz_mecp.cpp -- $(TIDY_FLAGS)
	$(CLANG_TIDY) src/mecp.cpp test/test_mecp.cpp -- $(TIDY_FLAGS) -DMECP_CONVENTIONS=MECP_CODES_ONLY -DMECP_ENCODER=0
	$(CXX) $(CXX_FLAGS) -fanalyzer -Isrc -I$(BUILD) -c src/mecp.cpp -o /dev/null
	$(CXX) $(CXX_FLAGS) -fanalyzer -Isrc -I$(BUILD) -c test/test_mecp.cpp -o /dev/null
	$(CXX) $(CXX_FLAGS) -fanalyzer -Isrc -c test/fuzz_mecp.cpp -o /dev/null

# Builds test/footprint.cpp for each board in test/platformio.ini from the
# packed library, the files that get published, then measures them.
footprint: | $(BUILD)
	rm -rf $(BUILD)/package $(BUILD)/pio
	mkdir -p $(BUILD)/package/mecp
	$(PIO) pkg pack --output $(BUILD)/package/mecp.tar.gz
	tar -xzf $(BUILD)/package/mecp.tar.gz -C $(BUILD)/package/mecp
	$(PIO) ci --lib=$(BUILD)/package/mecp --project-conf=test/platformio.ini --build-dir=$(BUILD)/pio \
		--keep-build-dir test/footprint.cpp
	$(PYTHON) -I tools/footprint.py $(BUILD)/pio $(BUILD)/footprint.md

clean:
	rm -rf $(BUILD)

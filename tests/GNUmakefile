# Recording-split date-token tests.
# These are expected to fail (non-zero) while the split crash is present.
#
#   make -C tests test

CXX ?= g++
ROOT := ..
BUILD := build
BIN := $(BUILD)/split_recording_date_token_test

CXXFLAGS := -std=c++14 -O2 -g -ffunction-sections -fdata-sections -Wall \
	-Wno-unused-function -Wno-unused-variable \
	-I$(BUILD) -I$(ROOT)/src -I$(ROOT)/src/FLTK \
	$(shell fltk-config --cxxflags)
LDFLAGS := -Wl,--gc-sections $(shell fltk-config --ldflags) -lm

SRCS := split_recording_date_token_test.cpp \
	$(ROOT)/src/strfuncs.cpp \
	$(ROOT)/src/util.cpp \
	$(ROOT)/src/parseconfig.cpp \
	$(ROOT)/src/FLTK/fl_funcs.cpp \
	$(ROOT)/src/FLTK/fl_timer_funcs.cpp

.PHONY: test clean

test: $(BIN)
	$(BIN) $(ARGS)

$(BUILD)/config.h:
	mkdir -p $(BUILD)
	printf '%s\n' \
		'#define VISIBILITY 1' \
		'#define PACKAGE_STRING "butt 0.2.17"' \
		'#define PACKAGE_VERSION "0.2.17"' \
		'#define VERSION "0.2.17"' \
		'#define HAVE_LIBFDK_AAC 1' \
		> $@

$(BIN): $(SRCS) $(BUILD)/config.h
	mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ $(SRCS) $(LDFLAGS)

clean:
	rm -rf $(BUILD)

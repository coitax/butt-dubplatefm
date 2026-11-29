# Tests for the song-file watcher. They are meant to fail until short lines
# no longer index before the stack buffer in songfile_timer().
#
#   make -C tests test

ROOT := ..
CXX ?= g++
CXXFLAGS := -std=c++11 -g -O1 -fsanitize=address -fno-omit-frame-pointer \
	-ffunction-sections -fdata-sections \
	-I$(ROOT)/xcode/include -I$(ROOT)/src -I$(ROOT)/src/FLTK
LDFLAGS := -fsanitize=address -Wl,--gc-sections -Wl,--wrap=fgets
LIBS := $(shell fltk-config --ldflags)

.PHONY: test clean

test: songfile_short_line_test
	ASAN_OPTIONS=abort_on_error=1:detect_leaks=0:halt_on_error=1 \
		./run_songfile_short_line_tests.sh

songfile_short_line_test: songfile_short_line_test.cpp $(ROOT)/src/FLTK/fl_timer_funcs.cpp
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ songfile_short_line_test.cpp \
		$(ROOT)/src/FLTK/fl_timer_funcs.cpp $(LIBS)

clean:
	rm -f songfile_short_line_test

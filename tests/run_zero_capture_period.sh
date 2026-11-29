#!/bin/sh
# Run the zero capture-period tests.
#
# The startup-zero, import-zero, and streaming-zero cases abort under
# AddressSanitizer while the overflow is present. normal and omitted should
# pass on the unfixed code as well.
#
# Usage, from the repository root:
#   tests/run_zero_capture_period.sh

set -u

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
SRC="$ROOT/src"
OUT="${TMPDIR:-/tmp}/zero_capture_period_test"
INC=$(mktemp -d)
cat > "$INC/config.h" << 'EOF'
#ifndef CONFIG_H
#define CONFIG_H
#define PACKAGE_STRING "butt 0.2.17"
#define VISIBILITY 0
#endif
EOF

if ! pkg-config --exists portaudio-2.0 samplerate || ! command -v fltk-config >/dev/null; then
    echo "portaudio, libsamplerate, and fltk development files are required" >&2
    exit 2
fi

g++ -std=c++14 -g -O1 -fsanitize=address -fno-omit-frame-pointer \
    -ffunction-sections -fdata-sections \
    -I"$INC" -I"$SRC" -I"$SRC/FLTK" \
    -o "$OUT" \
    "$ROOT/tests/zero_capture_period_test.cpp" \
    "$SRC/port_audio.cpp" \
    "$SRC/cfg.cpp" \
    "$SRC/parseconfig.cpp" \
    "$SRC/ringbuffer.cpp" \
    "$SRC/strfuncs.cpp" \
    "$SRC/util.cpp" \
    "$SRC/dsp.cpp" \
    "$SRC/Biquad.cpp" \
    -Wl,--gc-sections \
    -fsanitize=address \
    $(pkg-config --libs portaudio-2.0 samplerate) $(fltk-config --ldflags) \
    -pthread -lm
cc=$?
if [ "$cc" -ne 0 ]; then
    echo "compile failed" >&2
    exit "$cc"
fi

HOME_DIR=$(mktemp -d)
export HOME="$HOME_DIR"
python3 -c 'open("/tmp/zero-capture-silence.raw","wb").write(b"\x00"*(44100*2*2))'
cat > "$HOME/.asoundrc" << 'EOF'
pcm.virtmic {
    type file
    slave.pcm null
    file "/dev/null"
    infile "/tmp/zero-capture-silence.raw"
    format raw
}
EOF

export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:abort_on_error=1:halt_on_error=1}"

fail=0
for mode in normal omitted startup-zero import-zero streaming-zero; do
    echo "===== $mode ====="
    "$OUT" "$mode"
    status=$?
    if [ "$status" -ne 0 ]; then
        echo "===== $mode exited $status ====="
        fail=1
    fi
done

rm -rf "$HOME_DIR" "$INC"
exit "$fail"

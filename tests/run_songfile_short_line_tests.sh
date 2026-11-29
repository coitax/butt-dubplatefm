#!/bin/sh
# Run every song-file watcher case. Exit non-zero if any case fails.
set -u
cd "$(dirname "$0")"
BIN=./songfile_short_line_test
if [ ! -x "$BIN" ]; then
    echo "missing $BIN; run make -C tests" >&2
    exit 2
fi

fail=0
for case in \
    long-lf \
    long-crlf \
    long-none \
    boundary-lf \
    boundary-crlf \
    empty-read \
    short-lf \
    short-one \
    short-cr \
    short-nul-lf \
    short-nul \
    plant-long-lf \
    plant-long-crlf \
    plant-short-lf \
    plant-short-one \
    plant-short-cr \
    plant-short-nul-lf \
    plant-short-nul
do
    echo "=== $case ==="
    if ! "$BIN" "$case"; then
        echo "FAILED $case"
        fail=1
    fi
done

exit "$fail"

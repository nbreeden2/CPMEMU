#!/bin/sh
# Build the Linux runtime package: dist/cpmemu-<version>-linux-x64.tar.gz.
# Build first (cmake -S . -B build-linux && cmake --build build-linux).
# See packaging/make_dist_linux.py for what goes in.
exec python3 "$(dirname "$0")/make_dist_linux.py" "$@"

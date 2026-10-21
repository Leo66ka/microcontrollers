#!/bin/zsh
# Build and flash the pump controller over USB, no buttons needed.
#   ./flash.sh          build + flash
#   ./flash.sh --no-build
set -e
cd "${0:A:h}"
. ../idf_env.sh
[[ "$1" == "--no-build" ]] || idf.py build
python tools/flash.py

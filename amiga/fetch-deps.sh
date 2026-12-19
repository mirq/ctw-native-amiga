#!/bin/sh
# Fetches the two third-party sources the Amiga build needs, at the versions port/CMakeLists.txt pins:
#   SDL2 2.30.9   headers only (the Amiga layer implements the few SDL calls the game makes)
#   brotli 1.1.0  the decoder's C sources (port/src/gfx/uifont.cpp reads WOFF2)
# Into amiga/deps/, which git ignores. Run once; it skips what is already there.
set -eu
cd "$(dirname "$0")"
mkdir -p deps
fetch() {   # name repository tag
    if [ -d "deps/$1/.git" ]; then
        echo "deps/$1: present"
        return
    fi
    git clone --quiet --depth 1 --branch "$3" "$2" "deps/$1"
    echo "deps/$1: $3"
}
fetch SDL2 https://github.com/libsdl-org/SDL.git release-2.30.9
fetch brotli https://github.com/google/brotli.git v1.1.0

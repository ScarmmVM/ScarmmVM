#!/bin/sh
# Development aid: build Arculator on macOS with the ScarmmVM patches (main-thread SDL,
# keyboard bridge, and a control socket for scripted input and screenshots; see README.md).
#
#   EMU=~/arc ./build-arculator.sh
#
# EMU must contain an Arculator source checkout (EMU/arculator, already configured with
# ./configure) and a static SDL2 install (EMU/sdl2, e.g. cmake -DSDL_STATIC=ON
# -DCMAKE_INSTALL_PREFIX=EMU/sdl2). wxWidgets comes from wx-config (Homebrew wxwidgets).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
EMU=$(cd "${EMU:-$HERE/../../../emu}" && pwd)
SDL=$EMU/sdl2
WXC=$(wx-config --cxxflags)
CFL="$WXC -I$SDL/include -I$SDL/include/SDL2 -D_THREAD_SAFE -O2"
cd "$EMU/arculator"
python3 -I "$HERE/patches/macos-main-thread.py" src
make -C src clean >/dev/null
clang -O2 -c -I"$SDL/include/SDL2" -o src/mac-events.o "$HERE/patches/mac-events.m"
clang -O2 -c -I"$SDL/include/SDL2" -D_THREAD_SAFE -o src/arcctl.o "$HERE/patches/arcctl.c"
make -C src arculator arculator_CFLAGS="$CFL" arculator_CXXFLAGS="$CFL" arculator_LDADD="-ldl" \
  LIBS="-lpthread -lz $PWD/src/mac-events.o $PWD/src/arcctl.o $($SDL/bin/sdl2-config --static-libs) \
        -framework OpenGL $(wx-config --libs all)"
cp src/arculator arculator.new && mv arculator.new arculator
echo "built $EMU/arculator/arculator"

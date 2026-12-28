#!/bin/bash
# Rebuilds the two small encoders (texture and sound) for Linux and, if MinGW is installed, for Windows.
# The FMA flags matter: they keep the output identical on every machine.
cd "$(dirname "$0")"; F="-O3 -march=x86-64 -msse4.1 -mavx -mfma -mprefer-vector-width=128 -ffp-contract=fast -shared -s"
gcc $F -fPIC dxt.c -o ../bin/dxt-linux-x64.so -lm && gcc -O2 -shared -s -fPIC adpcm.c -o ../bin/adpcm-linux-x64.so
W=x86_64-w64-mingw32-gcc; command -v $W > /dev/null || exit 0
$W $F -static-libgcc dxt.c -o ../bin/dxt-win-x64.dll && $W -O2 -shared -s -static-libgcc adpcm.c -o ../bin/adpcm-win-x64.dll

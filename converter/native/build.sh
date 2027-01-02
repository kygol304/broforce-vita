#!/bin/bash
# Rebuilds the two small encoders (texture and sound) for Linux and, if they are installed, for Windows (MinGW) and for Macs (zig, rcodesign).
# The FMA flags matter: they keep the output identical on every machine.
cd "$(dirname "$0")"; F="-O3 -march=x86-64 -msse4.1 -mavx -mfma -mprefer-vector-width=128 -ffp-contract=fast -shared -s"
gcc $F -fPIC dxt.c -o ../bin/dxt-linux-x64.so -lm && gcc -O2 -shared -s -fPIC adpcm.c -o ../bin/adpcm-linux-x64.so
W=x86_64-w64-mingw32-gcc; command -v $W > /dev/null && {
$W $F -static-libgcc dxt.c -o ../bin/dxt-win-x64.dll && $W -O2 -shared -s -static-libgcc adpcm.c -o ../bin/adpcm-win-x64.dll; }
# Macs: no AVX nor FMA on the oldest Intel ones. Apple Silicon only runs signed code: "ad hoc", without an Apple account.
command -v zig > /dev/null && command -v rcodesign > /dev/null || exit 0
for l in dxt adpcm; do
  zig cc -target aarch64-macos.11.0 -O3 -ffp-contract=fast -shared -fPIC -s -Wl,-install_name,@rpath/$l.dylib $l.c -o ../bin/$l-osx-arm64.dylib
  zig cc -target x86_64-macos.10.15 -msse4.1 -O3 -ffp-contract=fast -shared -fPIC -s -Wl,-install_name,@rpath/$l.dylib $l.c -o ../bin/$l-osx-x64.dylib
  for a in arm64 x64; do rcodesign sign --binary-identifier $l ../bin/$l-osx-$a.dylib; done
done
# The tool that patches the game's code, in ../patcher:
#   dotnet publish -c Release -r osx-arm64 --self-contained -p:PublishSingleFile=true -p:EnableCompressionInSingleFile=true   (and osx-x64), then rcodesign sign

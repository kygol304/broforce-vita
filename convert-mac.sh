#!/bin/sh
# Converts your own copy of Broforce for the PS Vita port, on a Mac:  sh convert-mac.sh ["folder of the game"]
# Nothing to install: a Python of its own goes in converter/cache, and nowhere else.
cd "$(dirname "$0")" || exit 1
fail() { echo "$1"; exit 1; }
[ "$(uname -s)" = Darwin ] || fail "This one is for Macs. On Linux: sh convert.sh"
C=converter/cache; P=$C/python-mac/bin/python3; B=https://github.com/astral-sh/python-build-standalone/releases/download/20261215
if [ "$(sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ]; then       # Apple Silicon, even if this Terminal runs under Rosetta
  CPU=aarch64; T=arm64; NEED=11.0; H=31560ea435133f1f81691492e56a84471e618ce242a835eb87e24c79c57c993c
else
  CPU=x86_64; T=x64; NEED=10.15; H=9e108fdb39f20ebcd1e618c3ece8d34e9b98731429e5f81729c867e94604b191
fi
OS=$(sw_vers -productVersion)
[ "$(printf '%s\n%s\n' "$NEED" "$OS" | sort -t. -k1,1n -k2,2n | head -n 1)" = "$NEED" ] || fail "This converter needs macOS $NEED or newer (this Mac has $OS)."
if [ ! -f "$C/python-mac/ready" ]; then
  echo "Preparing Python (only the first time)"
  rm -rf "$C/python-mac"; mkdir -p "$C/python-mac"; A=$C/python-mac.tar.gz
  curl -fsSL --retry 3 -o "$A" "$B/cpython-3.14.11%2B20261215-$CPU-apple-darwin-install_only_stripped.tar.gz" || fail "Could not download Python. Check the Internet connection and start again."
  [ "$(shasum -a 256 "$A" | cut -d ' ' -f 1)" = "$H" ] || fail "The Python that was downloaded is not the expected one. Start again."
  tar -xzf "$A" -C "$C/python-mac" --strip-components 1 && rm "$A" || fail "Could not extract Python. Is the disk full?"
  "$P" -m pip install -q --disable-pip-version-check --no-warn-script-location -r converter/requirements.txt && touch "$C/python-mac/ready" || fail "Could not prepare Python. Check the Internet connection and start again."
fi
# The three tools below are not signed by a registered Apple developer: macOS refuses them as long as they carry its "downloaded" mark.
for f in asmpatch-osx-$T dxt-osx-$T.dylib adpcm-osx-$T.dylib; do
  [ -f "converter/bin/$f" ] || fail "Missing file: converter/bin/$f. Extract the whole zip again."
  xattr -d com.apple.quarantine "converter/bin/$f" 2>/dev/null
done
[ -n "$SSL_CERT_FILE" ] || [ ! -f /etc/ssl/cert.pem ] || { SSL_CERT_FILE=/etc/ssl/cert.pem; export SSL_CERT_FILE; }
exec "$P" converter/convert.py "$@"

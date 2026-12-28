#!/bin/sh
# Converts your own copy of Broforce for the PS Vita port:  ./convert.sh [folder of the game]
cd "$(dirname "$0")" || exit 1
V=converter/cache/venv
P=$(command -v python3) || { echo "Python 3.11 or newer is needed. Install it with your package manager."; exit 1; }
"$P" -c 'import sys; sys.exit(sys.version_info < (3, 11))' || { echo "Python 3.11 or newer is needed."; exit 1; }
if [ ! -f "$V/ready" ]; then
  echo "Preparing Python (only the first time)"
  "$P" -m venv --clear "$V" && "$V/bin/python" -m pip install -q --disable-pip-version-check -r converter/requirements.txt && touch "$V/ready" || { echo "Could not prepare Python. On Debian or Ubuntu, install the package python3-venv."; exit 1; }
fi
exec "$V/bin/python" converter/convert.py "$@"

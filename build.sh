#!/bin/sh
# One command from your own copy of Recettear to everything the PS Vita needs.
#   ./build.sh "/path/to/Recettear"
# It installs what is missing (it asks first), builds the program and prepares the game data.
# See ./build.sh --help. The work is done by tools/build.py.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
# Homebrew's folders are not in the PATH of every terminal.
[ "$(uname -s)" != Darwin ] || PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
"$ROOT/setup.sh" --prepare "$@"         # Python, and Homebrew on a Mac
exec python3 -B "$ROOT/tools/build.py" "$@"

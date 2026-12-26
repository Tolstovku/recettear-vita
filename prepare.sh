#!/bin/sh
# Makes the game data for the Vita from your own copy of Recettear.
#   ./prepare.sh "/path/to/Recettear"
# Without a folder it asks for it. ./prepare.sh --help shows all options.
# This script only looks for Python. The work is done by tools/prepare.py.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
# Homebrew's folders are not in the PATH of every terminal.
[ "$(uname -s)" != Darwin ] || PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
if ! python3 -c 'import sys; sys.exit(sys.version_info < (3, 9))' >/dev/null 2>&1; then
    echo "ERROR: Python 3.9 or newer is missing. Install it, then start this again:" >&2
    if [ "$(uname -s)" = Darwin ]; then
        echo "  https://www.python.org/downloads/macos/" >&2
    else
        echo "  Debian, Ubuntu: sudo apt-get install python3" >&2
    fi
    exit 1
fi
exec python3 -B "$ROOT/tools/prepare.py" "$@"

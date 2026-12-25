#!/bin/sh
# Makes the game data for the Vita from your own copy of Recettear. Builds nothing.
#   ./prepare.sh "/path/to/Recettear"
# Without a folder it asks for it. The opening movie needs FFmpeg: it asks before it installs
# anything, and --no-movie leaves the movie out. See ./prepare.sh --help.
exec "$(dirname -- "$0")/build.sh" --data-only "$@"

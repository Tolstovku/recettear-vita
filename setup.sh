#!/bin/sh
# Installs the programs that build.sh needs, on macOS, Debian and Ubuntu.
#   ./setup.sh            asks before it installs anything
#   ./setup.sh --help     all options
# This script only makes sure that Python works. The rest is done by tools/setup.py.
# build.sh calls it with --prepare first: then it stops after that part.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SYSTEM=$(uname -s)
YES=
PREPARE=
DATA=
MOVIE=1
for word in "$@"; do
    case $word in --yes) YES=1 ;; --prepare) PREPARE=1 ;; --data-only) DATA=1 ;; --no-movie) MOVIE= ;; esac
done

agree() {
    [ -z "$YES" ] || return 0
    printf '%s [y/N] ' "$1"
    read -r answer || answer=
    case $answer in [yY] | [yY][eE][sS]) return 0 ;; esac
    echo "Nothing was installed." >&2
    return 1
}
have() { command -v "$1" >/dev/null 2>&1; }
complete() {        # nothing is left that Homebrew would have to install
    { [ -z "$MOVIE" ] || have ffmpeg; } && { [ -n "$DATA" ] || { have cmake && have ninja; }; }
}

if [ "$SYSTEM" = Darwin ]; then
    # Homebrew's folders are not in the PATH of every terminal.
    PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
    # This comes before the Python check: without Apple's command line tools, which Homebrew
    # installs, python3 on a Mac is only a placeholder.
    if ! have brew && ! complete &&
        { [ -z "$PREPARE" ] || [ -n "$YES" ] || [ -t 0 ]; }; then
        echo "Homebrew is missing. It installs programs on a Mac: https://brew.sh"
        [ -z "$DATA" ] || echo "Here it is only needed for the opening movie. Answer n to go on without the movie."
        echo "Its own installer explains what it does and asks for your Mac password."
        if agree "Start the Homebrew installer?"; then
            installer=$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)
            /bin/bash -c "$installer"
        elif [ -z "$PREPARE" ]; then
            exit 1
        fi
    fi
fi

if ! python3 -c 'import sys; sys.exit(sys.version_info < (3, 9))' >/dev/null 2>&1; then
    if [ "$SYSTEM" = Darwin ] && have brew; then
        agree "Python is missing. It is needed first. Install it?" || exit 1
        brew install python
    elif have apt-get; then
        agree "Python is missing. It is needed first. Install it?" || exit 1
        sudo apt-get update
        sudo apt-get install -y python3
    else
        echo "ERROR: install Python 3.9 or newer, then start again." >&2
        exit 1
    fi
fi
[ -z "$PREPARE" ] || exit 0
exec python3 -B "$ROOT/tools/setup.py" "$@"

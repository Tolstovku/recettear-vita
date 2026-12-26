"""Makes the game data for the Vita from your own copy of Recettear.

Start it with prepare.bat (Windows) or prepare.sh (macOS, Linux). It asks for the folder of
the PC game, offers to install FFmpeg for the opening movie, and makes out/data/VSBT00001.
Python 3.9+, standard library.
"""

import glob
import os
import re
import shlex
import shutil
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

import install_vita  # noqa: E402
import prepare_game  # noqa: E402
from recettear import Game, GameError  # noqa: E402

OUT = os.path.join(ROOT, "out")
GUIDE = "https://github.com/Tolstovku/recettear-vita/blob/main/docs/INSTALL.md"

# The test variable lets the Windows branches run on other systems.
WINDOWS = os.name == "nt" or os.environ.get("OPENRECET_TEST_WINDOWS") == "1"
SYSTEM = "windows" if WINDOWS else "macos" if sys.platform == "darwin" else "linux"
MANAGER = {"macos": "brew", "linux": "apt-get", "windows": "winget"}[SYSTEM]
FFMPEG = "Gyan.FFmpeg" if WINDOWS else "ffmpeg"        # its name for the package manager

USAGE = """\
Usage: {run} {path}
  Makes the game data for the Vita from your own copy of the PC game.
  {path} is the folder with recettear.exe. It is only read, never changed.
  Without a folder it asks for it.

  {install}
               also copy the data to the Vita (VitaShell, SELECT = FTP)
  {no_movie:<12} leave out the opening movie; then FFmpeg is not needed
  {yes:<12} install what is missing without asking
  {help:<12} this text

Result: out/data/VSBT00001   copy it to ux0:data/ on the Vita"""


class ToolError(Exception):
    pass


def usage():
    if WINDOWS:
        return USAGE.format(run="prepare.bat", path='"C:\\path\\to\\Recettear"', install="-Install VITA_IP",
                            no_movie="-NoMovie", yes="-Yes", help="-Help")
    return USAGE.format(run="./prepare.sh", path='"/path/to/Recettear"', install="--install VITA_IP",
                        no_movie="--no-movie", yes="--yes", help="--help")


def in_this_shell(text, names="no-movie|install|yes|help"):
    """Option names as the person typed them: -NoMovie on Windows, --no-movie elsewhere."""
    if not WINDOWS:
        return text
    return re.sub(r"(?<![\w-])--(%s)\b" % names, lambda found: "-" + found.group(1).title().replace("-", ""), text)


def say(text):
    print("\n== " + text, flush=True)


# --- the game folder ----------------------------------------------------------------

def ask_for_game():
    """Started without a folder, for example with a double click: look in the usual places, then ask."""
    found = []
    for folder in (os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles")):
        if folder:
            found += glob.glob(os.path.join(glob.escape(folder), "Steam", "steamapps", "common", "Recettear*"))
            found += glob.glob(os.path.join(glob.escape(folder), "GOG Galaxy", "Games", "Recettear*"))
    found += glob.glob("C:\\GOG Games\\Recettear*")
    found = [path for path in found if os.path.isfile(os.path.join(path, "recettear.exe"))]
    print("Which folder is your installed PC game in (the one with recettear.exe)?")
    if found:
        print("Press Enter to use %s" % found[0])
    print("Type the path, or drag the folder into this window, then press Enter.")
    answer = input("> ").strip().strip('"')
    if not WINDOWS and answer and not os.path.isdir(answer):
        try:                            # a folder dragged into a terminal has \ before spaces, or quotes
            answer = " ".join(shlex.split(answer))
        except ValueError:
            pass
    return answer or (found[0] if found else None)


# --- installing with the package manager of the system ---------------------------------

def run(command, **more):
    print("> " + " ".join('"%s"' % word if " " in word else word for word in command), flush=True)
    try:
        return subprocess.run(command, **more).returncode == 0
    except OSError as error:
        raise ToolError("%s could not be started: %s" % (command[0], error))


def read_new_path():
    """Programs that Windows installed a moment ago are only in the PATH of new windows."""
    try:
        import winreg
    except ImportError:
        return
    for root, key in ((winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\Session Manager\Environment"),
                      (winreg.HKEY_CURRENT_USER, "Environment")):
        try:
            with winreg.OpenKey(root, key) as opened:
                os.environ["PATH"] += os.pathsep + winreg.ExpandEnvironmentStrings(winreg.QueryValueEx(opened, "Path")[0])
        except OSError:
            pass


def install_packages(packages, yes):
    if SYSTEM == "macos":
        run(["brew", "install", *packages])
    elif SYSTEM == "linux":
        admin = [] if os.geteuid() == 0 else ["sudo"]
        run(admin + ["apt-get", "update"])
        run(admin + ["apt-get", "install", *(["-y"] if yes else []), *packages])
    else:
        for package in packages:        # winget itself asks about its terms and for permission
            run(["winget", "install", "-e", "--id", package, "--source", "winget"])
        read_new_path()


def offer_ffmpeg(yes):
    """The opening movie has to be converted. Without FFmpeg only the movie is missing."""
    if shutil.which("ffmpeg"):
        return
    print("FFmpeg is not on this computer. It is only needed for the opening movie. The game works without it.")
    if not shutil.which(MANAGER):
        print("Going on without the movie. If you want it, install FFmpeg (https://ffmpeg.org) and start this again.")
        return
    if not yes:
        if not sys.stdin.isatty():
            return
        if input("Install FFmpeg now? [y/N] ").strip().lower() not in ("y", "yes"):
            print("Going on without the movie.")
            return
    install_packages([FFMPEG], yes)
    if not shutil.which("ffmpeg"):
        print("FFmpeg could not be installed. Going on without the movie.")


# --- all together ---------------------------------------------------------------------

def main(arguments):
    folder = vita = None
    movie, yes = True, False
    rest = list(arguments)
    while rest:
        word = rest.pop(0)
        name, equals, value = word.partition("=")
        if name == "--install":
            if not equals and not rest:
                raise ToolError("--install needs the address of the Vita")
            vita = value if equals else rest.pop(0)
        elif word == "--no-movie":
            movie = False
        elif word == "--yes":
            yes = True
        elif word in ("-h", "--help"):
            print(usage())
            return
        elif word.startswith("-"):
            raise ToolError("unknown option %s. --help shows all options." % word)
        elif folder is not None:
            raise ToolError('two game folders given: "%s" and "%s". Put a path with spaces in quotes.' % (folder, word))
        else:
            folder = word
    if not folder and sys.stdin.isatty():
        folder = ask_for_game()
    if not folder:
        print(usage(), file=sys.stderr)
        raise ToolError("give the folder of your installed PC game")

    say("Checking the game folder")     # first, so that nothing is installed for a wrong folder
    game = Game(folder.strip().strip('"'))
    prepare_game.describe(game)
    if movie:
        offer_ffmpeg(yes)
    say("Preparing the game data")
    data = os.path.join(OUT, "data", prepare_game.TITLE_ID)
    prepare_game.prepare(game, data, movie)
    if vita:
        say("Copying to the Vita")
        install_vita.install_to(vita, None, data)
    say("Done")
    if vita:
        print("The data is on the Vita.")
    else:
        print("Your data folder: %s\nCopy it to ux0:data/ on the Vita, so that it is ux0:data/%s there."
              % (data, prepare_game.TITLE_ID))
    print("Help: " + GUIDE)


def start(work, errors=(), names=None):
    """Runs main and turns the expected problems into one readable line."""
    try:
        work(sys.argv[1:])
    except (ToolError, GameError, install_vita.InstallError, OSError, *errors) as error:
        sys.exit("\nERROR: %s" % (in_this_shell(str(error), names) if names else in_this_shell(str(error))))
    except (KeyboardInterrupt, EOFError):
        sys.exit("\nStopped. Run the same command again to go on.")


if __name__ == "__main__":
    start(main)

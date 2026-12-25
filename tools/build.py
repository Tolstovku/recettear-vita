"""The build itself. Start it with build.sh (macOS, Linux) or build.bat / build.ps1 (Windows).

It checks the computer, makes the pictures from the person's own game copy,
compiles the program and prepares the data folder. Python 3.9+, standard library.
"""

import glob
import hashlib
import http.client
import os
import re
import shlex
import shutil
import subprocess
import sys
import time
import urllib.request

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

import check_vpk  # noqa: E402
import install_vita  # noqa: E402
import make_artwork  # noqa: E402
import prepare_game  # noqa: E402
from recettear import Game, GameError  # noqa: E402

OUT = os.path.join(ROOT, "out")

# The test variable lets the Windows branches run on other systems.
WINDOWS = os.name == "nt" or os.environ.get("OPENRECET_TEST_WINDOWS") == "1"
SYSTEM = "windows" if WINDOWS else "macos" if sys.platform == "darwin" else "linux"

SSE2NEON_COMMIT = "92f6de174717aef09033ad21568d5bb9e5470404"    # v1.9.1
SSE2NEON_SHA256 = "78632498a57bf7e080e84cb8d74c47ce93b204cece77eab79de2908eb8bc92ed"
SSE2NEON_URL = "https://raw.githubusercontent.com/DLTcollab/sse2neon/%s/sse2neon.h" % SSE2NEON_COMMIT

VDPM_LIBRARIES = {      # file in the SDK: package
    "libz.a": "zlib", "libbz2.a": "bzip2", "libpng.a": "libpng", "libturbojpeg.a": "libjpeg-turbo",
    "libjpeg.a": "libjpeg-turbo", "libfreetype.a": "freetype", "libSDL2.a": "sdl2", "libvita2d.a": "libvita2d"}

USAGE = """\
Usage:
  {run} {path}
      Everything: install what is missing on this computer (asks first), build
      the program and prepare the game data.
  {run} {install} {path}
      The same, then copy it all to the Vita (VitaShell, SELECT = FTP).
  {run} {vpk}
      Only the program. No game needed, no pictures.
  {run} {data} {path}
      Only the game data. No VitaSDK needed.

{path} is the folder of the installed PC game (GOG or Steam, English),
the one with recettear.exe. It is only read, never changed.

Other options:
  {no_movie:<12} leave out the opening movie
  {jobs:<12} number of compilers at the same time (default: all processor cores)
  {yes:<12} install what is missing without asking
  {help:<12} this text

Result:
  out/Recettear-Vita.vpk     install it on the Vita with VitaShell
  out/data/VSBT00001         copy it to ux0:data/ on the Vita"""


DATA_USAGE = """\
Usage: {run} {path}
  Makes the game data for the Vita from your own copy of the PC game.
  {path} is the folder with recettear.exe. It is only read, never changed.

  {install}
               also copy the data to the Vita (VitaShell, SELECT = FTP)
  {no_movie:<12} leave out the opening movie; then FFmpeg is not needed
  {yes:<12} install what is missing without asking
  {help:<12} this text

Result: out/data/VSBT00001   copy it to ux0:data/ on the Vita"""


# The tested VitaSDK: the day its compiler was built, and libraries in its list of installed packages.
TESTED_SDK_BUILT = "Built at 2026-08-25"
TESTED_SDK_LIBRARIES = ("libvita2d-0.0.0.r188.ga8f15ab-1", "sdl2-2.32.8-1", "freetype-2.15.0-1")
OTHER_SDK = ("Note: this VitaSDK is not exactly the version this port was tested with. It can work. If the build or "
             "the game has problems, rename its folder and run the setup, which installs the tested one.")


class BuildError(Exception):
    pass


def usage(data_only=False):
    if data_only:
        if WINDOWS:
            return DATA_USAGE.format(run="prepare.bat", path='"C:\\path\\to\\Recettear"', install="-Install VITA_IP",
                                     no_movie="-NoMovie", yes="-Yes", help="-Help")
        return DATA_USAGE.format(run="./prepare.sh", path='"/path/to/Recettear"', install="--install VITA_IP",
                                 no_movie="--no-movie", yes="--yes", help="--help")
    if WINDOWS:
        return USAGE.format(run="build.bat", path='"C:\\path\\to\\Recettear"', install="-Install VITA_IP", vpk="-VpkOnly",
                            data="-DataOnly", no_movie="-NoMovie", jobs="-Jobs N", yes="-Yes", help="-Help")
    return USAGE.format(run="./build.sh", path="/path/to/Recettear", install="--install VITA_IP", vpk="--vpk-only",
                        data="--data-only", no_movie="--no-movie", jobs="--jobs N", yes="--yes", help="--help")


def in_this_shell(text):
    """Option names as the person typed them: -VpkOnly on Windows, --vpk-only elsewhere."""
    if not WINDOWS:
        return text
    return re.sub(r"(?<![\w-])--(vpk-only|data-only|no-movie|install|jobs|yes|help)\b",
                  lambda found: "-" + found.group(1).title().replace("-", ""), text)


def say(text):
    print("\n== " + text, flush=True)


# --- options ------------------------------------------------------------------

class Options:
    def __init__(self, arguments):
        self.mode, self.game, self.install, self.jobs, self.movie = "all", None, None, None, True
        self.yes = False
        rest = list(arguments)
        while rest:
            word = rest.pop(0)
            name, equals, value = word.partition("=")
            if name in ("--install", "--jobs"):
                if not equals:
                    if not rest:
                        raise BuildError("%s needs %s" % (name, "a number" if name == "--jobs"
                                                          else "the address of the Vita"))
                    value = rest.pop(0)
                if name == "--install":
                    self.install = value
                elif not value.isdigit() or int(value) == 0:
                    raise BuildError("--jobs needs a number")
                else:
                    self.jobs = int(value)
            elif word == "--vpk-only":
                self.mode = "vpk"
            elif word == "--data-only":
                self.mode = "data"
            elif word == "--no-movie":
                self.movie = False
            elif word == "--yes":
                self.yes = True
            elif word in ("-h", "--help"):
                print(usage(self.mode == "data" or "--data-only" in rest))
                sys.exit(0)
            elif word.startswith("-"):
                raise BuildError("unknown option %s. --help shows all options." % word)
            elif self.game is not None:
                raise BuildError('two game folders given: "%s" and "%s". Put a path with spaces in quotes.'
                                 % (self.game, word))
            else:
                self.game = word
        if self.mode == "vpk" and self.game is not None:
            raise BuildError("--vpk-only does not use a game folder. Leave out --vpk-only to build everything.")
        if self.mode != "vpk" and not self.game:
            self.game = ask_for_game() if sys.stdin.isatty() else None
            if not self.game:
                print(usage(self.mode == "data"), file=sys.stderr)
                raise BuildError("give the folder of your installed PC game")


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


# --- what the computer needs -----------------------------------------------------

def output_of(program, *arguments):
    """What a program prints, or None if it does not work (missing, or only a placeholder)."""
    if not program:
        return None
    try:
        run = subprocess.run([program, *arguments], stdin=subprocess.DEVNULL,
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return run.stdout.decode("utf-8", "replace") if run.returncode == 0 else None


def find_program(name):
    path = shutil.which(name)
    if WINDOWS and not path:        # its installer does not always add it to the PATH
        path = shutil.which(name, path=os.path.join(os.environ.get("ProgramFiles", "C:\\Program Files"), "CMake", "bin"))
    # winget puts links into one folder; CMake must find its own files next to the real program
    return os.path.realpath(path) if path and WINDOWS else path


def sdk_compiler(sdk):
    for name in ("arm-vita-eabi-gcc.exe", "arm-vita-eabi-gcc") if WINDOWS else ("arm-vita-eabi-gcc",):
        path = os.path.join(sdk, "bin", name)
        if os.path.isfile(path):
            return path
    return None


def sdk_places():
    """Folders in which VitaSDK can be, the best guess first."""
    named = os.environ.get("VITASDK")
    if named:
        yield named
        if not WINDOWS:
            return
        drive = re.match(r"^/([a-zA-Z])(/.*)$", named)              # written the MSYS2 way
        if drive:
            yield drive.group(1) + ":" + drive.group(2)
    in_path = shutil.which("arm-vita-eabi-gcc")
    if in_path:
        yield os.path.dirname(os.path.dirname(os.path.abspath(in_path)))
    if not WINDOWS:
        yield os.path.join(os.path.expanduser("~"), "vitasdk")      # where setup.sh puts it
        yield "/usr/local/vitasdk"
        return
    yield "C:\\vitasdk"
    yield os.path.join(os.path.expanduser("~"), "vitasdk")
    for msys in ("C:\\msys64", "C:\\msys32", "C:\\tools\\msys64"):
        if named and named.startswith("/"):
            yield msys + named
        yield msys + "\\usr\\local\\vitasdk"
        yield msys + "\\opt\\vitasdk"
        yield from sorted(glob.glob(msys + "\\home\\*\\vitasdk"))


def find_sdk():
    for folder in sdk_places():
        if output_of(sdk_compiler(folder), "--version") and \
                os.path.isfile(os.path.join(folder, "share", "vita.toolchain.cmake")):
            return folder.replace("\\", "/") if WINDOWS else folder
    return None


def is_tested_sdk(sdk):
    try:
        with open(os.path.join(sdk, "version_info.txt"), encoding="utf-8") as f:
            built = f.read()
    except (OSError, UnicodeError):
        return False
    installed = os.path.join(sdk, "var", "lib", "pacman", "local")
    return TESTED_SDK_BUILT in built and all(os.path.isdir(os.path.join(installed, name)) for name in TESTED_SDK_LIBRARIES)


def sdk_help():
    packages = " ".join(dict.fromkeys(VDPM_LIBRARIES.values()))
    if WINDOWS:
        lines = ["Open PowerShell (Start menu, type PowerShell) and run these lines one after the other:"]
        if not shutil.which("pwsh"):    # the installer uses a function that Windows' own PowerShell 5.1 lacks
            lines.append("  winget install -e --id Microsoft.PowerShell")
        return lines + [
            '  curl.exe -L -o "$env:TEMP\\vitasdk.ps1" '
            "https://raw.githubusercontent.com/vitasdk/vdpm/master/bootstrap-vitasdk.ps1",
            '  pwsh -ExecutionPolicy Bypass -File "$env:TEMP\\vitasdk.ps1" -InstallDirectory C:\\vitasdk',
            "  $env:VITASDK = 'C:\\vitasdk'",
            "  C:\\vitasdk\\bin\\vdpm.exe install " + packages]
    return ["Add these two lines to your shell's start file (~/.zshrc or ~/.bashrc) and open a new terminal:",
            "  export VITASDK=/usr/local/vitasdk",
            "  export PATH=$VITASDK/bin:$PATH",
            "Then run:",
            "  git clone https://github.com/vitasdk/vdpm && cd vdpm && ./bootstrap-vitasdk.sh",
            "  vdpm install " + packages]


class Computer:
    """The programs the build uses; stops with one list of everything that is missing.

    tools/setup.py uses only_look and installs what is in self.missing.
    """

    def __init__(self, options, only_look=False):
        self.cmake = self.ninja = self.sdk = None
        self.generator = "Ninja"
        self.missing = missing = []
        self.missing_libraries = []

        def need(what, macos, linux, windows):
            fix = {"macos": macos, "linux": linux, "windows": windows}[SYSTEM]
            missing.append((what, [fix] if isinstance(fix, str) else fix))

        if options.mode != "data":
            self.cmake = find_program("cmake")
            text = output_of(self.cmake, "--version") or ""
            version = re.search(r"(\d+)\.(\d+)[.\d]*", text)
            if not version or tuple(map(int, version.groups())) < (3, 19):
                need("CMake 3.19 or newer" + (" (found %s)" % version.group(0) if version else ""),
                     "brew install cmake", "sudo apt-get install cmake", "winget install -e --id Kitware.CMake")
            self.ninja = find_program("ninja")
            if not output_of(self.ninja, "--version"):
                self.ninja = None
                if not WINDOWS and output_of(shutil.which("make"), "--version"):
                    self.generator = "Unix Makefiles"
                else:
                    need("Ninja" if WINDOWS else "ninja (or make)",
                         "brew install ninja", "sudo apt-get install ninja-build",
                         "winget install -e --id Ninja-build.Ninja")
            self.sdk = find_sdk()
            if not self.sdk:
                named = os.environ.get("VITASDK")
                what = "VitaSDK, the compiler for the Vita (https://vitasdk.org)"
                if named:
                    what += "; there is no working one in %s" % named
                need(what, sdk_help(), sdk_help(), sdk_help())
            else:
                self._check_libraries(need)

        if only_look:
            return
        if missing:
            lines = ["Something is missing. The easy way: %s, it installs all of it. Then start the build again."
                     % ("double-click setup.bat" if WINDOWS else "run ./setup.sh"),
                     "Or do it by hand. Run what is written below each point:"]
            for what, fix in missing:
                lines += ["", "  - " + what] + ["      " + line for line in fix]
            raise BuildError("\n".join(lines))
        if options.mode != "data":
            print("CMake %s, %s, VitaSDK in %s" % (version.group(0), self.generator, self.sdk))
            if not is_tested_sdk(self.sdk):
                print(OTHER_SDK)
        if options.mode != "vpk" and options.movie and not shutil.which("ffmpeg"):
            print("ffmpeg is not installed: the opening movie will be left out. The game works without it.")

    def _check_libraries(self, need):
        folder = os.path.join(self.sdk, "arm-vita-eabi", "lib")
        packages = list(dict.fromkeys(package for name, package in VDPM_LIBRARIES.items()
                                      if not os.path.isfile(os.path.join(folder, name))))
        if not packages:
            return
        self.missing_libraries = packages
        command = "vdpm install " + " ".join(packages)
        sdk = self.sdk.replace("/", "\\")
        need("VitaSDK libraries: " + " ".join(packages), command, command,
             ["In PowerShell:", "  $env:VITASDK = '%s'" % sdk, "  & '%s\\bin\\%s" % (sdk, command.replace("vdpm", "vdpm.exe'", 1)),
              "If there is no vdpm.exe, this VitaSDK is too old: rename its folder and start the build again."])


# --- program ----------------------------------------------------------------------

def download(url):
    """The bytes behind an address, or None. Connections sometimes break off, so it tries again."""
    for wait in (0, 2, 5, 10):
        time.sleep(wait)
        try:
            with urllib.request.urlopen(url, timeout=60) as answer:
                return answer.read()
        except (OSError, http.client.HTTPException):
            # some Python installations have no certificates; curl is part of macOS and Windows 10
            curl = shutil.which("curl")
            run = curl and subprocess.run([curl, "-sSfL", url], stdout=subprocess.PIPE)
            if run and run.returncode == 0:
                return run.stdout
    return None


def sse2neon_folder():
    folder = os.path.join(ROOT, "third_party", "sse2neon")
    header = os.path.join(folder, "sse2neon.h")
    if not os.path.isfile(header):
        say("Downloading sse2neon 1.9.1 (one time)")
        os.makedirs(folder, exist_ok=True)
        part = header + ".part"
        data = download(SSE2NEON_URL)
        if data is None:
            raise BuildError("Could not download sse2neon. Check the internet connection and try again.\n"
                             "Or put version 1.9.1 of sse2neon.h into %s by hand." % folder)
        with open(part, "wb") as f:
            f.write(data)
        os.replace(part, header)
    with open(header, "rb") as f:
        # a checkout with Windows line ends is the same file
        if hashlib.sha256(f.read().replace(b"\r\n", b"\n")).hexdigest() != SSE2NEON_SHA256:
            raise BuildError("%s is not version 1.9.1. Delete the folder %s and try again." % (header, folder))
    return folder


def make_pictures(game):
    say("Making the icon and start pictures from your game (up to a minute)")
    folder = os.path.join(OUT, "art")
    try:
        make_artwork.write_artwork(game, folder)
        return folder
    except (GameError, OSError) as error:
        print("%s\nThe pictures could not be made. Going on without them; the bubble gets the system's plain icon."
              % error, file=sys.stderr)
        return None


def replace_folder(source, target):
    if os.path.isdir(target):
        shutil.rmtree(target)
    shutil.copytree(source, target)         # keeps the file times, so only changed files compile again


def compile_program(computer, jobs, sse2neon, art):
    say("Building the program (a few minutes)")
    source, work = os.path.join(ROOT, "src"), OUT
    environment = dict(os.environ, VITASDK=computer.sdk)
    environment["PATH"] = os.path.join(computer.sdk, "bin") + os.pathsep + environment.get("PATH", "")
    if WINDOWS:
        # The compiler for the Vita may not open files whose path is long or has letters outside of
        # English. A folder in ProgramData has neither.
        if len(ROOT) > 70 or not ROOT.isascii():
            work = os.path.join(os.environ.get("ProgramData", "C:\\ProgramData"), "recettear-vita-build")
            print("The path of this folder is too long or has special letters for the compiler.\n"
                  "Working in %s instead (you can delete it afterwards)." % work)
            replace_folder(source, os.path.join(work, "src"))
            replace_folder(sse2neon, os.path.join(work, "sse2neon"))
            source, sse2neon = os.path.join(work, "src"), os.path.join(work, "sse2neon")
            if art:
                replace_folder(art, os.path.join(work, "art"))
                art = os.path.join(work, "art")
        # the user's own temporary folder can have such letters too
        temporary = os.path.join(work, "tmp")
        os.makedirs(temporary, exist_ok=True)
        environment.update(TMP=temporary, TEMP=temporary, TMPDIR=temporary)

    build, log = os.path.join(work, "build"), os.path.join(OUT, "build.log")
    # CMake cannot change these in an existing build folder
    marker = " | ".join((computer.generator, ROOT, computer.sdk, computer.ninja or "")) + "\n"
    note = os.path.join(build, "made-with.txt")
    if os.path.isdir(build):
        try:
            with open(note, encoding="utf-8") as f:
                same = f.read() == marker
        except (OSError, UnicodeDecodeError):
            same = False
        if not same:
            shutil.rmtree(build)
    os.makedirs(build, exist_ok=True)
    with open(note, "w", encoding="utf-8", newline="\n") as f:
        f.write(marker)

    def path(name):
        return name.replace("\\", "/") if WINDOWS else name

    configure = [computer.cmake, "-S", path(os.path.join(source, "vita")), "-B", path(build),
                 "-G", computer.generator,
                 "-DCMAKE_TOOLCHAIN_FILE=" + computer.sdk + "/share/vita.toolchain.cmake",
                 "-DSSE2NEON_DIR=" + path(sse2neon), "-DOPENRECET_ART_DIR=" + (path(art) if art else "")]
    if computer.ninja:
        configure.append("-DCMAKE_MAKE_PROGRAM=" + path(computer.ninja))
    compile_all = [computer.cmake, "--build", path(build), "-j", str(jobs or os.cpu_count() or 4)]
    with open(log, "wb") as f:
        for command, failure in ((configure, "Preparing the build failed."), (compile_all, "The build failed.")):
            if subprocess.run(command, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                              env=environment).returncode:
                f.flush()
                with open(log, encoding="utf-8", errors="replace") as text:
                    lines = text.read().splitlines()
                errors = [line for line in lines if re.search(r"[Ee]rror|undefined reference", line)]
                shown = errors[:20] if command is compile_all and errors else lines[-25:]
                raise BuildError("%s\n\n%s The whole text is in %s" % ("\n".join(shown), failure, log))

    package = os.path.join(OUT, "Recettear-Vita.vpk")
    shutil.copyfile(os.path.join(build, "Recettear-Vita.vpk"), package + ".part")
    os.replace(package + ".part", package)
    check_vpk.check(package)


# --- all together ---------------------------------------------------------------------

def main(arguments):
    options = Options(arguments)
    game = None
    if options.mode != "vpk":           # first, so that nothing is installed for a wrong folder
        say("Checking the game folder")
        game = Game(options.game.strip().strip('"'))
        prepare_game.describe(game)
    say("Checking this computer")
    if options.yes or sys.stdin.isatty():
        import setup
        setup.install_missing(options.mode, options.movie, options.yes)
    computer = Computer(options)        # stops here if something is still missing

    os.makedirs(OUT, exist_ok=True)

    if options.mode != "data":
        sse2neon = sse2neon_folder()
        art = make_pictures(game) if game else None
        compile_program(computer, options.jobs, sse2neon, art)
    data = os.path.join(OUT, "data", prepare_game.TITLE_ID)
    if game:
        say("Preparing the game data")
        prepare_game.prepare(game, data, options.movie)
    package = os.path.join(OUT, "Recettear-Vita.vpk")
    if options.install:
        say("Copying to the Vita")
        install_vita.install_to(options.install, package if options.mode != "data" else None, data if game else None)

    say("Done")
    if options.mode != "data":
        if options.install:
            print("On the Vita: open VitaShell, go to ux0:data, press X on Recettear-Vita.vpk and install it.")
        else:
            print("Program:  %s   copy it to the Vita and install it with VitaShell (press X on it)"
                  % os.path.join("out", "Recettear-Vita.vpk"))
    if game and not options.install:
        print("Data:     %s       copy this folder to ux0:data/ on the Vita (needed once)"
              % os.path.join("out", "data", "VSBT00001"))
    print("More: " + os.path.join("docs", "INSTALL.md"))


def start():
    try:
        main(sys.argv[1:])
    except (BuildError, GameError, install_vita.InstallError, check_vpk.PackageError, OSError) as error:
        sys.exit("\nERROR: %s" % in_this_shell(str(error)))
    except (KeyboardInterrupt, EOFError):
        sys.exit("\nStopped. Run the same command again to go on.")


if __name__ == "__main__":
    import build                        # this file again, as the module that tools/setup.py uses too
    build.start()

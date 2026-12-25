"""Installs the programs the build needs. The build starts it when something is missing.

It can also run alone: setup.sh (macOS, Debian, Ubuntu) or setup.bat (Windows).

It uses the same checks as the build and installs only what is missing:
CMake, Ninja and FFmpeg with the package manager of the system, and VitaSDK
with its own official installer. Python 3.9+, standard library.
"""

import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import build  # noqa: E402
from build import BuildError, SYSTEM, WINDOWS, say  # noqa: E402

# VitaSDK is pinned: exactly the compiler and the libraries this port was tested with, not the
# newest ones. All downloads are fixed releases of the VitaSDK project and are checked.
SDK_SERIES = "2026.08"
SDK_ARCHIVE = ("https://github.com/vitasdk/autobuilds/releases/download/sdk-snapshot-20260825.611.1/"
               "vitasdk-bootstrap-%s.tar.bz2")
SDK_ARCHIVE_SHA256 = {
    "arm64-apple-darwin": "f9aeb500a4928703a5ce63d8742da07a368f5de0630720d784a8eee49c392625",
    "x86_64-apple-darwin": "fffc64ba2d6fe727a9a36c1aecfedeb498697afafbc1aef8b301f25e8376cbbe",
    "aarch64-linux-gnu": "e52e3a74a54022f7aa03c65e7f38ad8afb4daef165a6a267df04964766845e3f",
    "x86_64-linux-gnu": "3d5be8ad0fae5de872c13328f3508a59b9e1eec504269eec64e47d06de78b098",
    "x86_64-w64-mingw32": "99c626dc6821cbc87eef3e5ce0a8447b813041e9948adae6d444b6d9b8851174"}
# The list of libraries. It has the checksum of every library in it, and vdpm checks them.
SDK_LIBRARIES = "https://github.com/vitasdk/vitasdk-autobuild/releases/download/packages-2026.08-snapshot-20261118.73.1"
SDK_LIBRARIES_SHA256 = "c17bb22ef55be1c5471026481490003b31d5ca814b3c17437f1b2a36cde4958a"
SDK_INSTALLER = "https://github.com/vitasdk/vdpm/releases/download/v0.1.6/bootstrap-vitasdk"
SDK_SHA256 = {".sh": "d578abb9954962500faae652327c65778da93aecc57179ef62ccc202f495cbc7",
              ".ps1": "2f772cba58534288b33d66fee6eba4d2da6b60c7e8cfaaca39ec89240e43d6a6"}
SDK_SPACE = 1500 * 1000 * 1000

PACKAGES = {        # program: name for the package manager
    "macos": {"CMake": "cmake", "Ninja": "ninja", "FFmpeg": "ffmpeg"},
    "linux": {"CMake": "cmake", "Ninja": "ninja-build", "FFmpeg": "ffmpeg", "curl": "curl", "bzip2": "bzip2"},
    "windows": {"CMake": "Kitware.CMake", "Ninja": "Ninja-build.Ninja", "FFmpeg": "Gyan.FFmpeg",
                "PowerShell 7": "Microsoft.PowerShell"}}[SYSTEM]

MANAGER = {"macos": "brew", "linux": "apt-get", "windows": "winget"}[SYSTEM]

USAGE = """\
Usage: {run} [options]
  Installs what the build needs and what is not on this computer yet:
  CMake, Ninja, FFmpeg (for the opening movie) and VitaSDK.
  It shows a list and asks first.

  {no_movie:<12} do not install FFmpeg
{yes}  {help:<12} this text"""


def usage():
    if WINDOWS:
        return USAGE.format(run="setup.bat", no_movie="-NoMovie", yes="  -Yes         do not ask\n", help="-Help")
    return USAGE.format(run="./setup.sh", no_movie="--no-movie", yes="  --yes        do not ask\n", help="--help")


def look(mode):
    return build.Computer(SimpleNamespace(mode=mode, movie=True), only_look=True)


def find_pwsh():
    """PowerShell 7. The VitaSDK installer does not work with Windows' own PowerShell 5.1."""
    folders = [os.path.join(os.environ.get("ProgramFiles", "C:\\Program Files"), "PowerShell", "7"),
               os.path.join(os.environ.get("LOCALAPPDATA", ""), "Microsoft", "WindowsApps")]
    for path in [shutil.which("pwsh")] + [shutil.which("pwsh", path=folder) for folder in folders]:
        if build.output_of(path, "-NoProfile", "-Command", "1"):
            return path
    return None


def programs_to_install(computer, mode, movie):
    names = []
    if mode == "data":
        return ["FFmpeg"] if movie and not shutil.which("ffmpeg") else []
    if any(what.startswith("CMake") for what, _ in computer.missing):
        names.append("CMake")
    if not computer.ninja:
        names.append("Ninja")
    if movie and mode != "vpk" and not shutil.which("ffmpeg"):
        names.append("FFmpeg")
    if not computer.sdk:
        if WINDOWS and not find_pwsh():
            names.append("PowerShell 7")
        if SYSTEM == "linux":
            names += [name for name in ("curl", "bzip2") if not shutil.which(name)]
    return names


def run(command, **more):
    print("> " + " ".join('"%s"' % word if " " in word else word for word in command), flush=True)
    try:
        return subprocess.run(command, **more).returncode == 0
    except OSError as error:
        raise BuildError("%s could not be started: %s" % (command[0], error))


def run_download(command, environment):
    """Downloads sometimes break off, so try up to six times. vdpm keeps the finished files."""
    for left in range(5, -1, -1):
        if run(command, env=environment):
            return True
        if left:
            print("\nThat did not work. Trying again in 5 seconds.", flush=True)
            time.sleep(5)
    return False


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


def install_programs(names, yes):
    say("Installing " + ", ".join(names))
    packages = [PACKAGES[name] for name in names]
    if not shutil.which(MANAGER):
        raise BuildError("%s is not on this computer. Install these programs yourself, then start again: %s"
                         % (MANAGER, ", ".join(names)))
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


def sdk_folder():
    named = os.environ.get("VITASDK")
    if named:
        return os.path.abspath(named)
    return "C:\\vitasdk" if WINDOWS else os.path.join(os.path.expanduser("~"), "vitasdk")


def check_sdk_folder(folder):
    if os.path.lexists(folder):
        raise BuildError("%s is already there, but it is not a complete VitaSDK. "
                         "Rename or delete that folder, then start again." % folder)
    parent = folder
    while not os.path.isdir(parent):
        parent = os.path.dirname(parent)
    for place in {parent, tempfile.gettempdir()}:
        free = shutil.disk_usage(place).free
        if free < SDK_SPACE:
            raise BuildError("VitaSDK needs about %.1f GB of free space, but %s has only %.1f GB."
                             % (SDK_SPACE / 1e9, place, free / 1e9))


def sdk_host():
    """The name VitaSDK uses for this kind of computer."""
    machine = platform.machine().lower()
    arm = machine in ("arm64", "aarch64")
    if WINDOWS:
        return "x86_64-w64-mingw32"             # Windows on ARM can run it too
    if not arm and machine not in ("x86_64", "amd64"):
        raise BuildError("There is no VitaSDK for this kind of processor (%s)." % machine)
    if SYSTEM == "macos":
        return ("arm64" if arm else "x86_64") + "-apple-darwin"
    return ("aarch64" if arm else "x86_64") + "-linux-gnu"


def download_checked(url, sha256, what):
    data = build.download(url)
    if data is None:
        raise BuildError("Could not download %s. Check the internet connection and try again." % what)
    if hashlib.sha256(data).hexdigest() != sha256:
        raise BuildError("The downloaded file for %s is not the expected one. Nothing was started." % what)
    return data


def pin_libraries(folder, database):
    """Let vdpm take the libraries from the tested release and not from the newest one."""
    settings = os.path.join(folder, "etc", "pacman.conf")
    with open(settings, encoding="utf-8") as f:
        lines = f.read().splitlines()
    kept, repository = [], None
    for line in lines:
        if line.strip().startswith("["):
            repository = line.strip()
        if repository in (None, "[options]"):
            kept.append(line)
    kept += ["", "# the versions Recettear-Vita was tested with", "[vita]", "Server = " + SDK_LIBRARIES, ""]
    with open(settings, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(kept))
    sync = os.path.join(folder, "var", "lib", "pacman", "sync")
    os.makedirs(sync, exist_ok=True)
    with open(os.path.join(sync, "vita.db"), "wb") as f:
        f.write(database)


def install_sdk(folder):
    say("Installing VitaSDK %s into %s (a few minutes)" % (SDK_SERIES, folder))
    ending = ".ps1" if WINDOWS else ".sh"
    host = sdk_host()
    script = download_checked(SDK_INSTALLER + ending, SDK_SHA256[ending], "the VitaSDK installer")
    database = download_checked(SDK_LIBRARIES + "/vita.db", SDK_LIBRARIES_SHA256, "the list of VitaSDK libraries")
    with tempfile.TemporaryDirectory() as temporary:
        path = os.path.join(temporary, "bootstrap-vitasdk" + ending)
        with open(path, "wb") as f:
            f.write(script)
        archive, checksum = SDK_ARCHIVE % host, SDK_ARCHIVE_SHA256[host]
        if WINDOWS:
            command = [find_pwsh() or "pwsh", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", path,
                       "-InstallDirectory", folder, "-Url", archive, "-Sha256", checksum]
        else:
            command = ["bash", path, "--install-dir", folder, "--url", archive, "--sha256", checksum]
        environment = {name: value for name, value in os.environ.items() if not name.startswith("VITASDK")}
        if not run_download(command, environment):
            raise BuildError("The VitaSDK installer stopped. Its message is above. You can start again.")
    pin_libraries(folder, database)


def install_libraries(sdk, packages):
    say("Installing the libraries for VitaSDK")
    program = os.path.join(sdk, "bin", "vdpm.exe" if WINDOWS else "vdpm")
    if not os.path.isfile(program):
        raise BuildError("The VitaSDK in %s is too old. Rename its folder, then start again." % sdk)
    if not run_download([program, "install", *packages], dict(os.environ, VITASDK=sdk, VDPM_NONINTERACTIVE="1")):
        raise BuildError("The libraries could not be installed. The message is above. You can start again.")


def install_missing(mode, movie, yes):
    """Ask, then install what this kind of build needs. True if nothing is missing afterwards."""
    computer = look(mode)
    names = programs_to_install(computer, mode, movie)
    need_sdk = mode != "data" and not computer.sdk
    if not names and not need_sdk and not computer.missing_libraries:
        return True
    folder = sdk_folder()
    if need_sdk:
        check_sdk_folder(folder)

    print("Not on this computer yet:")
    for name in names:
        print("  - " + name + (", only for the opening movie. The game works without it" if name == "FFmpeg" else ""))
    if need_sdk:
        print("  - VitaSDK %s, the compiler for the Vita, into %s" % (SDK_SERIES, folder))
    elif computer.missing_libraries:
        print("  - VitaSDK libraries: " + " ".join(computer.missing_libraries))
    if not yes:
        try:
            answer = input("Install this now? [y/N] ")
        except EOFError:
            answer = ""
        if answer.strip().lower() not in ("y", "yes"):
            print("Nothing was installed.")
            return False
    if mode == "data" and not shutil.which(MANAGER):
        print("%s is not on this computer, so FFmpeg cannot be installed from here." % MANAGER)
        return False

    if names:
        install_programs(names, yes)
        still = [name for name in programs_to_install(look(mode), mode, movie) if name != "FFmpeg"]
        if still:
            raise BuildError("Still missing: %s. Look at the messages above. Sometimes it helps to open a new window "
                             "and start again." % ", ".join(still))
    if need_sdk:
        install_sdk(folder)
        os.environ["VITASDK"] = folder
    computer = look(mode)
    if computer.missing_libraries:
        install_libraries(computer.sdk, computer.missing_libraries)
        computer = look(mode)
    if computer.missing:
        raise BuildError("The setup is not complete. Still missing: " + ", ".join(what for what, _ in computer.missing))
    if "FFmpeg" in names and not shutil.which("ffmpeg"):
        print("FFmpeg could not be installed. The game works without it, but has no opening movie.")
    return True


def main(arguments):
    movie, yes = True, False
    for word in arguments:
        if word == "--no-movie":
            movie = False
        elif word == "--yes":
            yes = True
        elif word in ("-h", "--help"):
            print(usage())
            return
        else:
            raise BuildError("unknown option %s\n%s" % (word, usage()))
    if not install_missing("all", movie, yes):
        sys.exit(1)
    say("Everything is installed")
    sdk = look("all").sdk
    if not build.is_tested_sdk(sdk):
        print(build.OTHER_SDK)
    print("Now build: " + ("double-click build.bat" if WINDOWS else './build.sh "/path/to/Recettear"'))


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except BuildError as error:
        print("\nERROR: %s" % error, file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("\nStopped.", file=sys.stderr)
        sys.exit(130)

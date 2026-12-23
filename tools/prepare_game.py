#!/usr/bin/env python3
"""Make the data folder for the PS Vita from your own copy of Recettear.

    python3 tools/prepare_game.py /path/to/Recettear

The result is out/data/VSBT00001. Copy it to ux0:data/ on the Vita, so that it
becomes ux0:data/VSBT00001. The game folder is only read, never changed.
Running this again is safe: finished work is kept.

Needs Python 3.9+. ffmpeg is needed only for the opening movie; without it
the movie is left out and everything else works.
"""

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from recettear import Game, GameError, files_below  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TITLE_ID = "VSBT00001"

SETTINGS = """\
; Settings of OpenRecet on the PS Vita. Changes count from the next start.
;
; Volumes are not set here. They are in the game's own options and in the save.
; A first start has sound 9, music 5, voice 9.

[setup]
; dispfps: 1 = normal, 0 = show the frame rate
dispfps=1
; quality switches of the PC version, all off = full picture
usetree=0
toorioff=0
sfnouse=0
nolight=0
nolight_s=0

[config]
; kept for the PC version's sake; the port does not read volumes from here
se=9
mu=5
"""

MOVIE_FPS = 25


def size_text(size):
    if size >= 1000 * 1000:
        return "%.1f MB" % (size / 1e6)
    return "%.1f kB" % (size / 1e3)


def folder_size(path):
    return sum(os.path.getsize(os.path.join(path, name)) for name in files_below(path))


def write_file(path, data):
    """Write through a temporary file, so that a stopped run leaves no half file."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return False
    except OSError:
        pass
    with open(path + ".part", "wb") as f:
        f.write(data)
    os.replace(path + ".part", path)
    return True


def copy_file(source, target):
    """Copy unless the same file (size and time) is already there."""
    info = os.stat(source)
    try:
        old = os.stat(target)
        if old.st_size == info.st_size and abs(old.st_mtime - info.st_mtime) < 2:
            return False
    except OSError:
        pass
    os.makedirs(os.path.dirname(target), exist_ok=True)
    shutil.copyfile(source, target + ".part")
    os.utime(target + ".part", (info.st_atime, info.st_mtime))
    os.replace(target + ".part", target)
    return True


# --- sound effects and level list, out of the person's own recettear.exe ---

def sound_pack(exe):
    """se.pack: see src/se_pack.h."""
    entries, sounds = [], []
    offset = 48 + 8 * len(exe.sounds)
    for sound in exe.sounds:
        entries.append(struct.pack("<II", offset if sound else 0, len(sound)))
        sounds.append(sound)
        offset += len(sound)
    header = struct.pack("<8sII32s", b"OPRSEPK1", 1, len(exe.sounds), bytes.fromhex(exe.sha256))
    return header + b"".join(entries) + b"".join(sounds)


def level_list(exe):
    """lvab.dat: see src/level_abilities.c."""
    rows = b"".join(struct.pack("<i32s64s64s64s", level, name, *lines)
                    for level, name, lines in exe.levels)
    return b"LVAB" + struct.pack("<III", 1, len(exe.levels), zlib.crc32(rows)) + rows


# --- opening movie ----------------------------------------------------------

def jpeg_ends(data):
    """End offsets of the JPEG pictures that follow each other in `data`."""
    ends, pos = [], 0
    while pos < len(data):
        if data[pos:pos + 2] != b"\xff\xd8":
            raise ValueError("no picture at %d" % pos)
        pos += 2
        while data[pos + 1] != 0xDA:                        # headers up to the picture data
            if data[pos] != 0xFF:
                raise ValueError("bad header at %d" % pos)
            pos += 2 + struct.unpack_from(">H", data, pos + 2)[0]
        pos += 2 + struct.unpack_from(">H", data, pos + 2)[0]
        while True:
            pos = data.index(b"\xff", pos) + 1
            if data[pos] == 0xD9:
                pos += 1
                break
            if data[pos] and not 0xD0 <= data[pos] <= 0xD7:
                raise ValueError("bad picture data at %d" % pos)
        ends.append(pos)
    return ends


def movie_is_ready(source, video, sound):
    try:
        if min(os.path.getmtime(video), os.path.getmtime(sound)) < os.path.getmtime(source):
            return False
        with open(video, "rb") as f:
            tag, count = struct.unpack("<4sI", f.read(8))
            f.seek(4 * count, 1)
            last, = struct.unpack("<I", f.read(4))
        with wave.open(sound) as f:
            seconds = f.getnframes() / f.getframerate()
        return (tag == b"VJM1" and os.path.getsize(video) == 12 + 4 * count + last
                and abs(count / MOVIE_FPS - seconds) < 0.5)
    except (OSError, struct.error, wave.Error, EOFError):
        return False


def convert_movie(source, folder):
    """recet_op.wmv -> recet_op.vjm (JPEG pictures, see src/vita/movie_stream.h) + recet_op.wav.

    Returns a word for the summary."""
    video = os.path.join(folder, "recet_op.vjm")
    sound = os.path.join(folder, "recet_op.wav")
    if movie_is_ready(source, video, sound):
        return "kept"
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        return "SKIPPED (no ffmpeg)"
    print("  converting the opening movie (up to a few minutes) ...", flush=True)
    with tempfile.TemporaryDirectory(dir=folder, prefix=".movie-") as work:
        pictures, wav = os.path.join(work, "pictures"), os.path.join(work, "sound.wav")
        run = subprocess.run(
            [ffmpeg, "-nostdin", "-v", "error", "-i", source,
             "-an", "-vf", "fps=%d,scale=640:480" % MOVIE_FPS, "-c:v", "mjpeg", "-q:v", "3", "-f", "mjpeg", pictures,
             "-vn", "-ac", "2", "-ar", "44100", "-c:a", "pcm_s16le", wav],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        if run.returncode:
            print(run.stderr.decode("utf-8", "replace").strip()[-600:], file=sys.stderr)
            return "SKIPPED (ffmpeg failed)"
        with open(pictures, "rb") as f:
            data = f.read()
        try:
            offsets = [0] + jpeg_ends(data)
        except (ValueError, IndexError, struct.error) as error:
            return "SKIPPED (unexpected ffmpeg output: %s)" % error
        count = len(offsets) - 1
        # limits of the player in movie_stream.h
        if not 0 < count <= 10000 or max(b - a for a, b in zip(offsets, offsets[1:])) > 1024 * 1024:
            return "SKIPPED (unexpected movie)"
        made = os.path.join(work, "movie")
        with open(made, "wb") as f:
            f.write(struct.pack("<4sI", b"VJM1", count))
            f.write(struct.pack("<%dI" % len(offsets), *offsets))
            f.write(data)
        os.replace(wav, sound)
        os.replace(made, video)
    return "converted, %d:%02d" % divmod(count // MOVIE_FPS, 60)


# --- all together -----------------------------------------------------------

def inside(path, folder):
    path, folder = (os.path.normcase(os.path.realpath(name)) for name in (path, folder))
    return path == folder or path.startswith(folder.rstrip(os.sep) + os.sep)


def prepare(game, target, movie=True):
    if inside(target, game.folder) or inside(game.folder, target):
        raise GameError("The output folder must be outside of the game folder.")
    assets = os.path.join(target, "assets")
    summary = []

    # recettear.exe: the game's own code reads a few hundred bytes of it when a new game starts (src/retail_image.h)
    jobs = [("game archives, exe", ["lnkdatas.bin", "bmpdata.bin", "recettear.exe"], "bin"),
            ("music", [], "bgm"),
            ("3D models", [], "xfile"),
            ("3D models, dungeons", [], "xfile2"),
            ("effects", [], "ef")]
    plan = []
    for title, singles, folder in jobs:
        files = [(game.path(name), name) for name in singles]
        source = game.path(folder)
        files += [(os.path.join(source, name), os.path.join(folder, name)) for name in files_below(source)]
        plan.append((title, files))

    need = sum(os.path.getsize(source) for _, files in plan for source, name in files
               if not os.path.exists(os.path.join(assets, name)))
    if movie and not os.path.exists(os.path.join(assets, "recet_op.vjm")):
        need += 500 * 1000 * 1000       # the result and ffmpeg's temporary files
    os.makedirs(assets, exist_ok=True)
    free = shutil.disk_usage(assets).free
    if free < need:
        raise GameError("Not enough disk space: %s needed, %s free." % (size_text(need), size_text(free)))

    for title, files in plan:
        print("  %s ..." % title, flush=True)
        copied = sum(copy_file(source, os.path.join(assets, name)) for source, name in files)
        size = sum(os.path.getsize(source) for source, _ in files)
        summary.append((title, "%d files" % len(files), size, "copied" if copied else "kept"))

    for title, name, data in (("sound effects", "se.pack", sound_pack(game.exe)),
                              ("level abilities", "lvab.dat", level_list(game.exe))):
        new = write_file(os.path.join(assets, name), data)
        summary.append((title, name, len(data), "made" if new else "kept"))

    # The player may have changed recet.ini: never replace it.
    settings = os.path.join(assets, "recet.ini")
    if os.path.exists(settings):
        state = "kept"
    else:
        write_file(settings, SETTINGS.replace("\n", "\r\n").encode("ascii"))
        state = "made"
    summary.append(("settings", "recet.ini", os.path.getsize(settings), state))

    source = game.path("recet_op.wmv")
    state = ("SKIPPED (--no-movie)" if not movie else
             "SKIPPED (no recet_op.wmv in the game folder)" if not source else convert_movie(source, assets))
    size = sum(os.path.getsize(path) for path in (os.path.join(assets, "recet_op.vjm"),
                                                  os.path.join(assets, "recet_op.wav")) if os.path.exists(path))
    summary.append(("opening movie", "recet_op", size, state))

    print("\nData folder: %s" % target)
    for title, name, size, state in summary:
        print("  %-20s %-12s %10s   %s" % (title, name, size_text(size), state))
    print("  %-20s %-12s %10s" % ("total", "", size_text(folder_size(target))))
    if state.startswith("SKIPPED (no ffmpeg"):
        print("\nThe opening movie was left out because ffmpeg is not installed. The game works without it.\n"
              "To add it: install ffmpeg and run this again.\n"
              "macOS: brew install ffmpeg   Debian/Ubuntu: sudo apt-get install ffmpeg   Windows: winget install -e --id Gyan.FFmpeg")


def describe(game):
    print("Game copy: %s (%s)" % (game.folder, game.release or "unknown version"))
    for warning in game.warnings:
        print("WARNING: " + warning)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", help="folder of the installed PC game (with recettear.exe)")
    parser.add_argument("-o", "--output", default=os.path.join(ROOT, "out", "data", TITLE_ID),
                        help="where to write (default: out/data/%s)" % TITLE_ID)
    parser.add_argument("--no-movie", action="store_true", help="leave out the opening movie")
    parser.add_argument("--check", action="store_true", help="only check the game folder, write nothing")
    options = parser.parse_args()

    game = Game(options.game)
    describe(game)
    if not options.check:
        prepare(game, os.path.abspath(options.output), not options.no_movie)


if __name__ == "__main__":
    if sys.version_info < (3, 9):
        sys.exit("Python 3.9 or newer is needed; this is %s." % sys.version.split()[0])
    try:
        main()
    except GameError as error:
        sys.exit("ERROR: %s" % error)
    except OSError as error:
        sys.exit("ERROR: %s" % error)
    except KeyboardInterrupt:
        sys.exit("\nStopped. Run it again to go on.")

"""Reading a person's own copy of the PC game (used by the other tools here).

Everything is read only.  Python 3.9+, standard library only.

  Game          finds and checks the game folder
  Game.archive  one file out of lnkdatas.bin + bin/data*.bin
  Exe           the parts of recettear.exe that the port needs
"""

import hashlib
import os
import struct
import sys

# A Windows console or a redirected output may not know all letters of a path.
for _stream in (sys.stdout, sys.stderr):
    if hasattr(_stream, "reconfigure"):
        _stream.reconfigure(errors="backslashreplace", line_buffering=True)


class GameError(Exception):
    """Something is wrong with the game copy; the text is meant for people."""


# recettear.exe of the releases we know, by SHA-256.
KNOWN_EXES = {
    "19691ebc5f05bee4bf40417f64214e99e0cb8d8d4aa6b3bbafff98824ab3ac50":
        "GOG release",
    "079b5b679f1d363ea3dcfe4ec931ceb6d9e4b4a288926ffc8abb5814e80392b4":
        "Steam release",
    "ab7d1d952150f3a5a5f1acf0c230d438a6882e5f5be88bb79972d4100ca7c27d":
        "Steam release, unpacked",
}

# Checksums the engine itself tests at start (storage.c).
INDEX_CHECKSUMS = {"lnkdatas.bin": 0x8BAA, "bmpdata.bin": 0x21DC}

VOLUME_SIZE = 10 * 1024 * 1024      # bin/data000.bin, data001.bin, ...
JUNK = ("thumbs.db", "desktop.ini", ".ds_store")


# --- folder ----------------------------------------------------------------

def child(folder, name):
    """Path of `name` in `folder`, upper and lower case ignored, or None."""
    exact = os.path.join(folder, name)
    if os.path.exists(exact):
        return exact
    try:
        for entry in os.listdir(folder):
            if entry.lower() == name.lower():
                return os.path.join(folder, entry)
    except OSError:
        pass
    return None


def files_below(folder):
    """Relative paths of all files, sorted, without Windows' own junk files."""
    found = []
    for root, folders, names in os.walk(folder):
        folders.sort()
        for name in sorted(names):
            if name.lower() not in JUNK and not name.startswith("._"):
                found.append(os.path.relpath(os.path.join(root, name), folder))
    return found


def _looks_like_game(folder):
    return child(folder, "recettear.exe") and (
        child(folder, "lnkdatas.bin") or child(folder, "lnkdata.bin"))


def find_game_folder(path):
    """The folder with recettear.exe: `path` itself or one level below it."""
    path = os.path.abspath(os.path.expanduser(path))
    if os.path.isfile(path):
        if os.path.basename(path).lower() == "recettear.exe":
            path = os.path.dirname(path)
        else:
            raise GameError(
                "%s is a file. Give the folder of the installed game.\n"
                "If this is the GOG installer (setup_recettear...exe), install it on Windows,\n"
                "or unpack it with innoextract and give the unpacked folder." % path)
    if not os.path.isdir(path):
        raise GameError("There is no folder %s" % path)
    if _looks_like_game(path):
        return path
    try:
        below = sorted(os.listdir(path))
    except OSError as error:
        raise GameError("Cannot read %s (%s)" % (path, error.strerror))
    for name in below:
        inner = os.path.join(path, name)
        if os.path.isdir(inner) and _looks_like_game(inner):
            return inner
    if child(path, "recettear.exe"):
        raise GameError("%s has recettear.exe, but no lnkdatas.bin. The copy is not complete." % path)
    raise GameError(
        "%s is not the Recettear folder.\n"
        "It must be the installed PC game: the folder with recettear.exe, lnkdatas.bin, bin, bgm and xfile." % path)


# --- checksum of the two index files ---------------------------------------

_crc_table = None


def index_checksum(data):
    """Same 16-bit sum as lnkdatas_hash.c (it subtracts, so it is no normal CRC)."""
    global _crc_table
    if _crc_table is None:
        table = []
        for crc in range(0x10000):
            for _ in range(8):
                crc = ((crc << 1) - 0x1021 if crc & 0x8000 else crc << 1) & 0xFFFF
            table.append(crc)
        _crc_table = table
    table = _crc_table
    crc = 0xFFFF
    for byte in data:
        crc = table[crc ^ (byte << 8)]
    return crc ^ 0xFFFF


# --- archive ---------------------------------------------------------------

def unpack_lzss(src):
    """The game's own LZSS variant; see lnk_lzss.c."""
    out = bytearray()
    pos = 0
    while True:
        control = src[pos]
        pos += 1
        for bit in (128, 64, 32, 16, 8, 4, 2, 1):
            if not control & bit:
                out.append(src[pos])
                pos += 1
                continue
            first = src[pos]
            back = (first & 0xF0) << 4 | src[pos + 1]
            pos += 2
            if back == 0:
                return bytes(out)
            count = first & 0x0F
            if count == 0:
                count = src[pos] + 16
                pos += 1
            count += 1
            start = len(out) - back
            if start < 0:
                raise ValueError("bad distance")
            if back >= count:
                out += out[start:start + count]
            else:
                out += (out[start:] * (count // back + 1))[:count]


class Game:
    def __init__(self, path):
        self.folder = find_game_folder(path)
        self.warnings = []
        self._index = None

        if not child(self.folder, "lnkdatas.bin"):
            raise GameError(
                "This is the Japanese version (lnkdata.bin). The port needs the English version\n"
                "(\"Recettear: An Item Shop's Tale\", GOG or Steam).")
        missing = [name for name in ("bmpdata.bin", "bin", "bgm", "xfile", "xfile2", "ef")
                   if not child(self.folder, name)]
        if missing:
            raise GameError("The game copy in %s is not complete. Missing: %s.\n"
                            "Install the game again and give the new folder."
                            % (self.folder, ", ".join(missing)))
        for name, expected in INDEX_CHECKSUMS.items():
            if index_checksum(self.read(name)) != expected:
                raise GameError(
                    "%s is damaged or was changed by a mod; the game would not start with it.\n"
                    "Repair the installation (GOG Galaxy: Verify / Repair, Steam: Verify integrity\n"
                    "of game files) and try again." % name)
        self._check_volumes()
        self.exe = Exe(child(self.folder, "recettear.exe"))
        self.release = KNOWN_EXES.get(self.exe.sha256)
        if not self.release:
            self.warnings.append(
                "This recettear.exe is not one of the versions we know. Its tables look right,\n"
                "so it is used, but nobody has tested it.")

    def path(self, name):
        return child(self.folder, name)

    def read(self, name):
        with open(child(self.folder, name), "rb") as f:
            return f.read()

    def index(self):
        """{name: (unpacked size, offset, packed size)} of lnkdatas.bin."""
        if self._index is None:
            data = self.read("lnkdatas.bin")
            count, = struct.unpack_from(">I", data)
            self._index = {}
            for i in range(count):
                name, size, offset, packed = struct.unpack_from(">128sIII", data, 4 + 140 * i)
                self._index[name.split(b"\0")[0].decode("latin-1")] = size, offset, packed
        return self._index

    def _volume(self, number):
        return child(child(self.folder, "bin"), "data%03d.bin" % number)

    def _check_volumes(self):
        end = max(offset + packed for _, offset, packed in self.index().values())
        for number in range((end + VOLUME_SIZE - 1) // VOLUME_SIZE):
            path = self._volume(number)
            need = min(VOLUME_SIZE, end - number * VOLUME_SIZE)
            if not path or os.path.getsize(path) < need:
                raise GameError("bin/data%03d.bin is missing or too short. Install the game again." % number)

    def archive(self, name):
        """The unpacked bytes of one archive file, such as bmp/title01.tga."""
        if name not in self.index():
            raise GameError("%s is not in the game's archive" % name)
        size, offset, packed = self.index()[name]
        parts = []
        while packed:
            number, start = divmod(offset, VOLUME_SIZE)
            take = min(packed, VOLUME_SIZE - start)
            with open(self._volume(number), "rb") as f:
                f.seek(start)
                parts.append(f.read(take))
            offset += take
            packed -= take
        try:
            data = unpack_lzss(b"".join(parts))
        except (IndexError, ValueError):
            data = b""
        if len(data) != size:
            raise GameError("%s in the game's archive is damaged. Install the game again." % name)
        return data


# --- recettear.exe ---------------------------------------------------------

SOUND_COUNT = 110
SOUND_IDS = 0x005D1584              # 110 x { u32 resource id, u32 }
LEVEL_COUNT = 30
LEVEL_NAMES = 0x005291C0            # 30 x { i32 level, char name[32] }
LEVEL_TEXTS = 0x00529768            # 30 x 3 pointers to text lines


class Exe:
    """A 32-bit Windows program: sections, resources, two tables.

    The Steam release encrypts only the program code. Tables and sounds are
    outside of it, so the file works as it is.
    """

    def __init__(self, path):
        with open(path, "rb") as f:
            self.data = data = f.read()
        self.sha256 = hashlib.sha256(data).hexdigest()
        self.sections = []
        try:
            pe, = struct.unpack_from("<I", data, 0x3C)
            if data[:2] != b"MZ" or data[pe:pe + 4] != b"PE\0\0":
                raise ValueError
            count, = struct.unpack_from("<H", data, pe + 6)
            optional, = struct.unpack_from("<H", data, pe + 20)
            if struct.unpack_from("<H", data, pe + 24)[0] != 0x10B:
                raise ValueError
            self.base, = struct.unpack_from("<I", data, pe + 24 + 28)
            self.resources, = struct.unpack_from("<I", data, pe + 24 + 112)
            for i in range(count):
                _, address, size, offset = struct.unpack_from("<IIII", data, pe + 24 + optional + 40 * i + 8)
                self.sections.append((address, size, offset))
            self.levels = self._read_levels()
            self.sounds = self._read_sounds()
        except (struct.error, ValueError, IndexError):
            raise GameError(
                "%s is not a recettear.exe this port can use: the sounds and the level list are not\n"
                "where they are in the English GOG and Steam releases. Patched or translated versions,\n"
                "and the Japanese version, do not work." % path) from None

    def offset(self, address):
        """File offset of a memory address."""
        address -= self.base
        for start, size, offset in self.sections:
            if start <= address < start + size:
                return offset + address - start
        raise ValueError

    def _text(self, address, limit):
        start = self.offset(address)
        end = self.data.index(b"\0", start, start + limit)
        return self.data[start:end]

    def _read_levels(self):
        levels = []
        for i in range(LEVEL_COUNT):
            row = LEVEL_NAMES + 36 * i
            level, = struct.unpack_from("<i", self.data, self.offset(row))
            if level <= 0 or levels and level < levels[-1][0]:
                raise ValueError
            name = self._text(row + 4, 32)
            if not name and i != LEVEL_COUNT - 1:   # the last row is the end mark
                raise ValueError
            lines = [self._text(p, 64) if p else b"" for p in
                     struct.unpack_from("<3I", self.data, self.offset(LEVEL_TEXTS + 12 * i))]
            levels.append((level, name, lines))
        return levels

    def _directory(self, root, at):
        """Entries of one resource directory: [(name or number, is folder, offset)]."""
        named, numbered = struct.unpack_from("<HH", self.data, root + at + 12)
        entries = []
        for i in range(named + numbered):
            key, target = struct.unpack_from("<II", self.data, root + at + 16 + 8 * i)
            if key & 0x80000000:
                start = root + (key & 0x7FFFFFFF)
                size, = struct.unpack_from("<H", self.data, start)
                key = self.data[start + 2:start + 2 + 2 * size].decode("utf-16-le")
            entries.append((key, bool(target & 0x80000000), target & 0x7FFFFFFF))
        return entries

    def _read_sounds(self):
        """The 110 sound effects in the game's order; a slot without a sound is b""."""
        table = struct.unpack_from("<%dI" % (2 * SOUND_COUNT), self.data, self.offset(SOUND_IDS))
        root = self.offset(self.base + self.resources)
        waves = {}
        for kind, is_folder, at in self._directory(root, 0):
            if kind != "WAVE" or not is_folder:
                continue
            for number, is_folder, target in self._directory(root, at):
                while is_folder:                    # language level
                    _, is_folder, target = self._directory(root, target)[0]
                address, size = struct.unpack_from("<II", self.data, root + target)
                start = self.offset(self.base + address)
                waves[number] = self.data[start:start + size]
                if len(waves[number]) != size or waves[number][:4] != b"RIFF":
                    raise ValueError
        sounds = [waves.get(number, b"") for number in table[::2]]
        if sum(map(bool, sounds)) < SOUND_COUNT - 1:    # slot 2 is empty in the original
            raise ValueError
        return sounds

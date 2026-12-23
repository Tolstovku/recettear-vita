#!/usr/bin/env python3
"""Check a finished package: name, title id and the format of the pictures.

    python3 tools/check_vpk.py out/Recettear-Vita.vpk

The Vita refuses to install a package with a wrong picture,
so this is better found on the computer.
"""

import struct
import sys
import zipfile

SIZES = {"sce_sys/icon0.png": (128, 128), "sce_sys/pic0.png": (960, 544),
         "sce_sys/livearea/contents/bg.png": (840, 500), "sce_sys/livearea/contents/startup.png": (280, 158)}


class PackageError(Exception):
    pass


def read_sfo(data):
    magic, _, keys, values, count = struct.unpack_from("<4sIIII", data)
    if magic != b"\0PSF":
        raise ValueError("param.sfo is damaged")
    result = {}
    for i in range(count):
        key, kind, size, _, at = struct.unpack_from("<HHIII", data, 20 + 16 * i)
        name = data[keys + key:data.index(b"\0", keys + key)].decode()
        value = data[values + at:values + at + size]
        result[name] = struct.unpack("<I", value)[0] if kind == 0x404 else value.rstrip(b"\0").decode()
    return result


def png_problem(data, size):
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return "is not a PNG file"
    width, height, bits, colour, _, _, interlaced = struct.unpack_from(">IIBBBBB", data, 16)
    if (width, height) != size:
        return "is %dx%d, must be %dx%d" % (width, height, *size)
    if bits != 8 or colour != 3 or interlaced:
        return "must have an 8-bit palette and no interlacing"
    pos = 8
    while pos < len(data):
        length, = struct.unpack_from(">I", data, pos)
        if data[pos + 4:pos + 8] == b"tRNS":
            return "must not have a transparency table"
        pos += 12 + length
    return None


def check(path):
    problems = []
    with zipfile.ZipFile(path) as package:
        names = package.namelist()
        if package.testzip():
            problems.append("the file is damaged")
        for name in ("eboot.bin", "sce_sys/param.sfo"):
            if name not in names:
                problems.append("%s is missing" % name)
        info = read_sfo(package.read("sce_sys/param.sfo")) if "sce_sys/param.sfo" in names else {}
        for name in names:
            if name.endswith(".png"):
                problem = png_problem(package.read(name), SIZES.get(name)) if name in SIZES else "is not expected"
                if problem:
                    problems.append("%s %s" % (name, problem))
        size = sum(item.compress_size for item in package.infolist())
    if problems:
        raise PackageError("%s: %s" % (path, "; ".join(problems)))
    pictures = sum(name.endswith(".png") for name in names)
    print("Package is fine: \"%s\" (%s), %d pictures, %.1f MB"
          % (info.get("TITLE"), info.get("TITLE_ID"), pictures, size / 1e6))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    try:
        check(sys.argv[1])
    except (PackageError, OSError, zipfile.BadZipFile) as error:
        sys.exit("ERROR: %s" % error)

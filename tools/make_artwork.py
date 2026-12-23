#!/usr/bin/env python3
"""Make the LiveArea pictures (icon, splash, start page) from your own copy of Recettear.

    python3 tools/make_artwork.py /path/to/Recettear out/art

Writes out/art/sce_sys/... for `cmake -DOPENRECET_ART_DIR=out/art`. All pictures
are put together from the game's own files, nothing is drawn or stored here.
Standard library only, so it takes some seconds.

The Vita accepts only PNG files with an 8-bit palette, without a transparency
table and not interlaced, in exactly these sizes. Otherwise the installation of
the package fails.
"""

import argparse
import math
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from recettear import Game, GameError  # noqa: E402

TEMPLATE = """\
<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="1">
  <livearea-background>
    <image>bg.png</image>
  </livearea-background>
  <gate>
    <startup-image>startup.png</startup-image>
  </gate>
</livearea>
"""


# --- pictures ---------------------------------------------------------------
# A picture is (width, height, [red, green, blue, alpha]); each plane is a list
# of rows, each row a list of numbers 0..255. Colours are already multiplied by
# alpha, which makes scaling and laying over simple. alpha None = solid.

def read_tga(data):
    """32-bit uncompressed TGA."""
    if data[2] != 2 or data[16] != 32:
        raise GameError("unexpected TGA picture format")
    width, height = struct.unpack_from("<HH", data, 12)
    start = 18 + data[0]
    planes = [[], [], [], []]
    for y in range(height):
        line = y if data[17] & 0x20 else height - 1 - y         # normally stored from the bottom up
        row = data[start + line * width * 4:start + (line + 1) * width * 4]
        alpha = row[3::4]
        for plane, channel in zip(planes, (2, 1, 0)):
            plane.append([c * a / 255 for c, a in zip(row[channel::4], alpha)])
        planes[3].append(list(alpha))
    return width, height, planes


def read_bmp(data):
    """24-bit uncompressed BMP."""
    start, = struct.unpack_from("<I", data, 10)
    width, height, _, bits, packing = struct.unpack_from("<iiHHI", data, 18)
    if data[:2] != b"BM" or bits != 24 or packing or height < 0:
        raise GameError("unexpected BMP picture format")
    stride = (width * 3 + 3) & ~3
    planes = [[], [], []]
    for y in range(height - 1, -1, -1):
        row = data[start + y * stride:start + y * stride + width * 3]
        for plane, channel in zip(planes, (2, 1, 0)):
            plane.append(list(row[channel::3]))
    return width, height, planes + [None]


def crop(picture, x, y, width, height):
    _, _, planes = picture
    return width, height, [plane and [row[x:x + width] for row in plane[y:y + height]] for plane in planes]


def _taps(source, size, start, count):
    """Lanczos weights for `count` output pixels from `start`: [(first input, weights)]."""
    step = source / size
    reach = 3 * max(step, 1.0)
    taps = []
    for i in range(start, start + count):
        centre = (i + 0.5) * step - 0.5
        first, last = math.ceil(centre - reach), math.floor(centre + reach)
        weights = {}
        for j in range(first, last + 1):
            t = (j - centre) / max(step, 1.0)
            w = 1.0 if t == 0 else (3 * math.sin(math.pi * t) * math.sin(math.pi * t / 3) / (math.pi * t) ** 2
                                    if abs(t) < 3 else 0.0)
            at = min(max(j, 0), source - 1)
            weights[at] = weights.get(at, 0.0) + w
        total = sum(weights.values())
        low = min(weights)
        taps.append((low, [weights.get(k, 0.0) / total for k in range(low, max(weights) + 1)]))
    return taps


def scale(picture, factor, window=None):
    """Scale smoothly. `window` (x, y, width, height) = only this part of the result."""
    width, height, planes = picture
    new_width, new_height = round(width * factor), round(height * factor)
    x, y, w, h = window or (0, 0, new_width, new_height)
    across, down = _taps(width, new_width, x, w), _taps(height, new_height, y, h)
    top = min(first for first, _ in down)
    bottom = max(first + len(weights) for first, weights in down)
    result = []
    for plane in planes:
        if plane is None:
            result.append(None)
            continue
        middle = [[sum(map(float.__mul__, weights, map(float, row[first:first + len(weights)])))
                   for first, weights in across] for row in plane[top:bottom]]
        out = []
        for first, weights in down:
            rows = middle[first - top:first - top + len(weights)]
            out.append([min(max(sum(map(float.__mul__, weights, column)), 0.0), 255.0) for column in zip(*rows)])
        result.append(out)
    return w, h, result


def lay_over(below, above, x, y):
    """Draw `above` on the solid picture `below` with its corner at (x, y)."""
    width, height, planes = below
    w, h, top = above
    x, y = round(x), round(y)
    left, right = max(x, 0), min(x + w, width)
    for line in range(max(y, 0), min(y + h, height)):
        alpha = top[3][line - y][left - x:right - x]
        for channel in range(3):
            row = planes[channel][line]
            row[left:right] = [c + d * (255 - a) / 255 for c, d, a in
                               zip(top[channel][line - y][left - x:right - x], row[left:right], alpha)]
    return below


def haze(picture, amount):
    """Mix with white."""
    width, height, planes = picture
    add, keep = 255 * amount, 1 - amount
    return width, height, [plane and [[c * keep + add for c in row] for row in plane] for plane in planes[:3]] + [None]


def frame(picture):
    """A thin frame, two dark pixels and a light one."""
    width, height, planes = picture
    for i, colour in enumerate(((92, 54, 20), (92, 54, 20), (250, 232, 180))):
        right, bottom = width - 1 - i, height - 1 - i
        for plane, value in zip(planes, colour):
            plane[i][i:right + 1] = plane[bottom][i:right + 1] = [value] * (right + 1 - i)
            for y in range(i, bottom + 1):
                plane[y][i] = plane[y][right] = value
    return picture


# --- palette and PNG --------------------------------------------------------

def make_palette(rows, limit=256):
    """At most `limit` colours that fit the picture: split the most varied box again and again."""
    counts = {}
    for row in rows:
        for colour in row:
            counts[colour] = counts.get(colour, 0) + 1

    def box(points):
        total = sum(n for _, n in points)
        best = (-1.0, 0, 0.0)
        for axis in range(3):
            mean = sum(c[axis] * n for c, n in points) / total
            spread = sum((c[axis] - mean) ** 2 * n for c, n in points)
            best = max(best, (spread, axis, mean))
        return best + (points,)

    boxes = [box(list(counts.items()))]
    while len(boxes) < limit:
        at = max(range(len(boxes)), key=lambda i: boxes[i][0])
        spread, axis, mean, points = boxes[at]
        if spread <= 0:
            break
        boxes[at] = box([p for p in points if p[0][axis] <= mean])
        boxes.append(box([p for p in points if p[0][axis] > mean]))
    palette = []
    for _, _, _, points in boxes:
        total = sum(n for _, n in points)
        palette.append(tuple(round(sum(c[k] * n for c, n in points) / total) for k in range(3)))
    return sorted(set(palette))


class Nearest:
    """Index of the closest palette colour. Colours are grouped in cells of 8x8x8."""

    def __init__(self, palette):
        self.palette = palette
        self.cells = {}
        self.known = {}
        # for each channel, cell and palette colour: smallest and largest squared distance
        self.near, self.far = [], []
        for values in zip(*palette):
            self.near.append([[max(low - v, v - low - 7, 0) ** 2 for v in values] for low in range(0, 256, 8)])
            self.far.append([[max(v - low, low + 7 - v) ** 2 for v in values] for low in range(0, 256, 8)])

    def _candidates(self, cell):
        """Only these colours can be the closest one for a colour in this cell."""
        limit = min(map(sum, zip(*(table[c] for table, c in zip(self.far, cell)))))
        near = map(sum, zip(*(table[c] for table, c in zip(self.near, cell))))
        return [(i, *self.palette[i]) for i, d in enumerate(near) if d <= limit]

    def __call__(self, r, g, b):
        key = r << 16 | g << 8 | b
        found = self.known.get(key)
        if found is None:
            cell = (r >> 3, g >> 3, b >> 3)
            candidates = self.cells.get(cell)
            if candidates is None:
                candidates = self.cells[cell] = self._candidates(cell)
            found = min(((r - pr) ** 2 + (g - pg) ** 2 + (b - pb) ** 2, i) for i, pr, pg, pb in candidates)[1]
            self.known[key] = found
        return found


def reduce_colours(picture):
    """(palette, rows of palette numbers), with error spreading (Sierra Lite)."""
    width, _, planes = picture
    rows = [[tuple(int(c + 0.5) for c in pixel) for pixel in zip(*lines)] for lines in zip(*planes[:3])]
    palette = make_palette(rows)
    nearest = Nearest(palette)
    result = []
    below = [[0.0] * (width + 2) for _ in range(3)]
    for row in rows:
        er, eg, eb = below
        below = nr, ng, nb = [[0.0] * (width + 2) for _ in range(3)]
        numbers = bytearray(width)
        for x, (r, g, b) in enumerate(row, 1):          # errors are stored one to the right
            r += er[x]
            g += eg[x]
            b += eb[x]
            r = 0 if r < 0 else 255 if r > 255 else int(r + 0.5)
            g = 0 if g < 0 else 255 if g > 255 else int(g + 0.5)
            b = 0 if b < 0 else 255 if b > 255 else int(b + 0.5)
            number = nearest(r, g, b)
            numbers[x - 1] = number
            pr, pg, pb = palette[number]
            r = (r - pr) / 4
            g = (g - pg) / 4
            b = (b - pb) / 4
            er[x + 1] += 2 * r
            eg[x + 1] += 2 * g
            eb[x + 1] += 2 * b
            nr[x - 1] += r
            ng[x - 1] += g
            nb[x - 1] += b
            nr[x] += r
            ng[x] += g
            nb[x] += b
        result.append(bytes(numbers))
    return palette, result


def png_bytes(picture):
    width, height, _ = picture
    palette, rows = reduce_colours(picture)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0))
            + chunk(b"PLTE", b"".join(map(bytes, palette)))
            + chunk(b"IDAT", zlib.compress(b"".join(b"\0" + row for row in rows), 9))
            + chunk(b"IEND", b""))


# --- the four pictures --------------------------------------------------------

def compose(game):
    """Yield (file name, picture)."""
    def tga(name):
        return read_tga(game.archive("bmp/%s.tga" % name))

    def bmp(name):
        return read_bmp(game.archive("bmp/%s.bmp" % name))

    town = crop(bmp("ivent/bg_world"), 0, 0, 800, 600)
    terrace = bmp("ivent/bg_misesoto")
    logo = crop(tga("title01"), 6, 20, 501, 218)
    recette = tga("ivent/01recette_01")

    # bubble; the Vita cuts a circle out of it
    icon = haze(scale(town, 0.5, (150, 40, 128, 128)), 0.35)
    yield "icon0.png", lay_over(icon, scale(recette, 0.55), -86, -44)

    # shown while the program starts
    splash = scale(terrace, 1.0625, (0, 0, 960, 544))
    lay_over(splash, tga("pause_bg_rete"), -14, 32)
    yield "pic0.png", lay_over(splash, scale(logo, 0.85), 524, 60)

    # LiveArea: background and start button
    page = crop(terrace, 60, 12, 840, 500)
    lay_over(page, tga("ivent/02tear_00"), -125, -12)
    lay_over(page, recette, 446, -12)
    yield "livearea/contents/bg.png", lay_over(page, scale(logo, 0.7), 244.5, 8)

    button = haze(scale(town, 0.75, (150, 70, 280, 158)), 0.7)
    yield "livearea/contents/startup.png", frame(lay_over(button, tga("ivent/dot_recet01"), 76, 12))


def write_artwork(game, folder):
    base = os.path.join(folder, "sce_sys")
    os.makedirs(os.path.join(base, "livearea", "contents"), exist_ok=True)

    def write(name, data):
        path = os.path.join(base, *name.split("/"))
        with open(path + ".part", "wb") as f:
            f.write(data)
        os.replace(path + ".part", path)

    for name, picture in compose(game):
        data = png_bytes(picture)
        write(name, data)
        print("  %-30s %dx%d, %d kB" % (name, picture[0], picture[1], len(data) // 1000), flush=True)
    write("livearea/contents/template.xml", TEMPLATE.encode())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", help="folder of the installed PC game (with recettear.exe)")
    parser.add_argument("output", help="folder to write sce_sys/ into")
    options = parser.parse_args()
    write_artwork(Game(options.game), options.output)


if __name__ == "__main__":
    if sys.version_info < (3, 9):
        sys.exit("Python 3.9 or newer is needed; this is %s." % sys.version.split()[0])
    try:
        main()
    except (GameError, OSError) as error:
        sys.exit("ERROR: %s" % error)

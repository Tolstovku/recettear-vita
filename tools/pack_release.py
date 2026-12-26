"""For developers: makes the ZIP for players, out/Recettear-Vita-VERSION.zip.

    python3 tools/pack_release.py 1.0

It contains prepare and nothing that builds the program.
"""

import os
import sys
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FILES = {       # in the ZIP: in the repository
    "README.txt": "docs/prepare.txt", "LICENSE.txt": "LICENSE",
    "prepare.bat": "prepare.bat", "prepare.sh": "prepare.sh",
    **{name: name for name in ("tools/prepare.ps1", "tools/python.ps1", "tools/prepare.py", "tools/prepare_game.py",
                               "tools/recettear.py", "tools/install_vita.py")}}


def main(version):
    os.makedirs(os.path.join(ROOT, "out"), exist_ok=True)
    target = os.path.join(ROOT, "out", "Recettear-Vita-%s.zip" % version)
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as package:
        for name, source in FILES.items():
            with open(os.path.join(ROOT, *source.split("/")), "rb") as f:
                data = f.read().replace(b"\r\n", b"\n")
            if name.endswith((".bat", ".ps1", ".txt")):         # the line ends Windows needs
                data = data.replace(b"\n", b"\r\n")
            entry = zipfile.ZipInfo("Recettear-Vita/" + name, time.localtime()[:6])
            entry.compress_type, entry.create_system = zipfile.ZIP_DEFLATED, 3
            entry.external_attr = (0o100755 if name.endswith(".sh") else 0o100644) << 16
            package.writestr(entry, data)
    print(target)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])

#!/usr/bin/env python3
"""Copy the package and the data folder to the Vita over Wi-Fi.

    python3 tools/install_vita.py VITA_IP

On the Vita open VitaShell and press SELECT; it shows the address to use here
(for example ftp://192.168.1.20:1337. Type it with or without ftp:// and :1337).

- Files that are already there with the same size are skipped, so a stopped
  copy goes on where it was when you run this again.
- Saves are never touched, and a recet.ini that is already on the Vita stays.
- Nothing is ever deleted on the Vita.
- The package is only copied. Install it on the Vita: VitaShell, ux0:data,
  Recettear-Vita.vpk, press X.
"""

import argparse
import ftplib
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from recettear import files_below  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TITLE_ID = "VSBT00001"
CARD = "/ux0:/data"
TRIES = 5


class InstallError(Exception):
    pass


def is_save(name):
    return "save.dat" in name.lower()


class Vita:
    """FTP connection that comes back by itself after a dropped connection."""

    def __init__(self, address):
        host, _, port = address.partition(":")
        if not host or port and not port.isdigit():
            raise InstallError("%r is not an address like 192.168.1.20" % address)
        self.host, self.port = host, int(port or 1337)
        self.ftp = None
        self.folders = {}

    def close(self):
        if self.ftp:
            self.ftp.close()
            self.ftp = None

    def run(self, action):
        """action(ftp), with new attempts when the connection breaks."""
        for attempt in range(1, TRIES + 1):
            try:
                if self.ftp is None:
                    ftp = ftplib.FTP(timeout=20)
                    self.ftp = ftp
                    ftp.connect(self.host, self.port)
                    ftp.login()
                    ftp.voidcmd("TYPE I")
                return action(self.ftp)
            except ftplib.error_perm:
                raise
            except (OSError, EOFError, ftplib.Error) as error:
                self.close()
                if attempt == TRIES:
                    raise InstallError(
                        "No connection to the Vita at %s, port %d (%s).\n"
                        "Is VitaShell open with its FTP screen (SELECT), is the Vita awake, and are both\n"
                        "in the same network? Run the same command again to go on." % (self.host, self.port, error))
                time.sleep(attempt)

    def list(self, folder):
        """{lower-case name: size, or None for a folder}; None if there is no such folder."""
        if folder not in self.folders:
            def action(ftp):
                # CWD first, so that a missing folder is an error and not an empty list
                ftp.cwd(folder)
                lines = []
                ftp.retrlines("LIST", lines.append)
                return lines
            try:
                lines = self.run(action)
            except ftplib.error_perm:
                self.folders[folder] = None
                return None
            entries = {}
            for line in lines:
                fields = line.split(None, 8)            # as `ls -l` prints it
                if len(fields) == 9 and fields[8] not in (".", ".."):
                    entries[fields[8].lower()] = None if line[0] == "d" else int(fields[4])
            self.folders[folder] = entries
        return self.folders[folder]

    def make_folder(self, folder):
        if self.list(folder) is not None:
            return
        parent = folder.rsplit("/", 1)[0]
        if parent.count("/") >= 2:
            self.make_folder(parent)

        def action(ftp):
            try:
                ftp.mkd(folder)
            except ftplib.error_perm:
                pass                                    # checked below
        self.run(action)
        self.folders.pop(folder, None)
        if self.list(folder) is None:
            raise InstallError("Cannot create %s on the Vita." % folder)

    def send(self, source, target, progress):
        def action(ftp):
            progress.restart()
            with open(source, "rb") as f:
                ftp.storbinary("STOR " + target, f, 256 * 1024, lambda block: progress.add(len(block)))
        try:
            self.run(action)
        except ftplib.error_perm as error:
            raise InstallError("The Vita refused %s (%s). Is the memory card full?" % (target, error))


class Progress:
    def __init__(self, total):
        self.total, self.done, self.now = total, 0, 0
        self.start = self.shown = time.time()

    def restart(self):
        self.now = 0

    def add(self, count):
        self.now += count
        if time.time() - self.shown >= 5:
            self.shown = time.time()
            sent = self.done + self.now
            speed = sent / (self.shown - self.start)
            print("  %d of %d MB, %.1f MB/s, about %d min left"
                  % (sent / 1e6, self.total / 1e6, speed / 1e6, (self.total - sent) / speed / 60 + 1), flush=True)

    def finish_file(self):
        self.done += self.now
        self.now = 0


def install(vita, package, data):
    jobs, skipped, notes = [], 0, []
    if vita.list(CARD) is None:
        raise InstallError("The Vita has no ux0:data folder. Is this VitaShell's FTP server?")
    if data:
        base = CARD + "/" + TITLE_ID
        for name in files_below(data):
            remote = base + "/" + name.replace(os.sep, "/")
            folder, file_name = remote.rsplit("/", 1)
            if is_save(file_name) or file_name.endswith(".part"):
                continue
            size = os.path.getsize(os.path.join(data, name))
            there = (vita.list(folder) or {}).get(file_name.lower(), -1)
            if file_name.lower() == "recet.ini" and there != -1:
                notes.append("recet.ini on the Vita was kept.")
                skipped += 1
            elif there == size and file_name.lower() != "lvab.dat":     # tiny, always the same size
                skipped += 1
            else:
                jobs.append((os.path.join(data, name), remote, size))
    if package:
        jobs.append((package, CARD + "/Recettear-Vita.vpk", os.path.getsize(package)))

    total = sum(size for _, _, size in jobs)
    print("To copy: %d files, %.1f MB. Already there: %d files." % (len(jobs), total / 1e6, skipped), flush=True)
    progress = Progress(total)
    for source, remote, _ in jobs:
        vita.make_folder(remote.rsplit("/", 1)[0])
        vita.send(source, remote, progress)
        progress.finish_file()

    vita.folders.clear()
    wrong = [remote for _, remote, size in jobs
             if (vita.list(remote.rsplit("/", 1)[0]) or {}).get(remote.rsplit("/", 1)[1].lower()) != size]
    if wrong:
        raise InstallError("%d files did not arrive complete, for example %s.\n"
                           "Is there enough free space on the Vita? Run the same command again." % (len(wrong), wrong[0]))
    for note in notes:
        print(note)
    print("All files are on the Vita.")


def install_to(address, package, data):
    """Copy the package and the data folder; either may be None."""
    vita = Vita(address.replace("ftp://", "").rstrip("/"))
    try:
        install(vita, package, data)
    finally:
        vita.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("address", help="the Vita's address, as VitaShell shows it")
    parser.add_argument("--vpk", default=os.path.join(ROOT, "out", "Recettear-Vita.vpk"))
    parser.add_argument("--data", default=os.path.join(ROOT, "out", "data", TITLE_ID))
    parser.add_argument("--only", choices=("vpk", "data"), help="copy only one of the two")
    options = parser.parse_args()

    package = None if options.only == "data" else options.vpk
    data = None if options.only == "vpk" else options.data
    if package and not os.path.isfile(package):
        raise InstallError("%s is missing. Download the VPK or build it first." % package)
    if data and not os.path.isdir(os.path.join(data, "assets")):
        raise InstallError("%s is missing. Run prepare first." % data)
    install_to(options.address, package, data)


if __name__ == "__main__":
    if sys.version_info < (3, 9):
        sys.exit("Python 3.9 or newer is needed; this is %s." % sys.version.split()[0])
    try:
        main()
    except (InstallError, OSError) as error:
        sys.exit("ERROR: %s" % error)
    except KeyboardInterrupt:
        sys.exit("\nStopped. Run the same command again to go on.")

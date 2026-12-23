#!/usr/bin/env python3
"""Unpack the few files that some tests read from your own game copy.

    game_files.py GAME_FOLDER BUILD_FOLDER

Writes below BUILD_FOLDER only: extract/ (unpacked tables) and
vendor/original (a link to the game folder).  Nothing here is part of the
repository.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
from recettear import Game, GameError  # noqa: E402

FILES = ["data/item.txt", "data/enemylist.txt", "data/enemy.txt", "data/gousei.txt", "idx/stage.idx"]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    try:
        game = Game(sys.argv[1])
        for name in FILES:
            path = os.path.join(sys.argv[2], "extract", *name.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as out:
                out.write(game.archive(name))
    except GameError as error:
        sys.exit(str(error))
    link = os.path.join(sys.argv[2], "vendor", "original")
    os.makedirs(os.path.dirname(link), exist_ok=True)
    if os.path.lexists(link):
        os.remove(link)
    os.symlink(os.path.abspath(game.folder), link)


main()

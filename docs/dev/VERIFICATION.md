# Verification

How the game rules were compared with the original, what was covered, and what
was not.

## Method

The reference is the original English program. Its machine code was executed in
a CPU emulator, one function family at a time, on the same computer as this
port's C code.

1. Both sides get the same starting state: game tables, a save, a dungeon
   floor or the shop, enemies, the random number state.
2. Both sides get the same button presses.
3. Both run one game step (1/60 second).
4. The complete game state is compared: actors, attack records, effects, map
   objects, menus, the save record, counters, sounds that were started, and the
   number of random draws.
5. Repeat. The first difference stops the search at the function that caused
   it.

Starting states were mostly random, also unusual ones: worn-down enemies, full
bags, menus left open, a stage start in the middle of something else. Every
found difference was explained: a bug here (fixed), a mistake in the test
setup (fixed, run again), or a difference kept on purpose (listed below).

The port ran twice: with the plain code, and with all speedups of the player
build. Array limits were checked during the runs.

Rounding differences up to 0.00001 in positions were counted separately. They do not
influence a decision of the game in any run.

Independent of this, upstream OpenRecet compares whole recorded games with the
original. See its README.

## Numbers

| Area | Compared |
|---|---|
| Story scripts | 215 scripts, 2,840 plays (read normally, fast, very fast, random buttons), 2.83 million steps |
| Shop, walking and menus | shelves, Tear's menu, counter menu, moving tables, decorating, news, vending machine |
| Shop, sales | more than 1.3 million steps, with window sales, requests, orders and story events |
| Counter lessons | 144 lessons, 1,296,000 steps |
| Dungeon floors | 115 floors of all dungeons, 450 steps each; in an earlier round all 231 normal floors, 71 boss floors and 29 Boss Rush floors |
| Weapon hits | 3.9 million hits: every weapon, wearer and enemy |
| Growth, level-ups, equipment sums, food | 172,120 values |
| Guilds and market | 550 visits, 724,242 steps |
| Day end, debts | 120 day ends, 28,800 debts |
| Boss floors with events | 48 floors, 3,000 steps each |
| Bosses | 81 runs, 202,500 steps, random phase and health |
| Enemies | all 80 types with variants |
| Crowded fights | 64 fights |
| Adventurers | all 8, weapon types, skills, charms, held attacks; more than 124,000 steps |
| Attack and particle kinds | every kind the original can create |
| Title screen | more than 72,000 steps |
| Pause menu | 312,000 steps |
| Save files | 3,418 operations: load, save, damaged and missing files, old layouts |
| Music choice | 370,000 steps, all songs started |
| Map collision | all 91 files, 70,740 triangles, identical tables |
| News and price trends | 2,240 days, 2.56 million trends |

Result: no difference in the game rules is left, except those listed below.

## Coverage

The original has 31,103 code pieces (basic blocks). 21,150 of them were
executed in these runs. By function, 554 of 957 ran.

The rest was not ignored. All 957 functions have a written result. Every function
that contains game rules and had pieces that never ran was read by hand against the
original machine code, down to functions with a single such piece. What is left over
is code the game never calls, Windows and DirectX code, and built-in debug editors.

## Numbers and tables

Numbers were also checked on their own, by searching instead of reading:

- Every number table in the C code was looked up in the original program. 130 are there
  byte for byte, row by row or as part of a larger table. The original builds the
  others in code; they are drawing rectangles or were compared by hand.
- The other direction: 4,069 whole numbers and all decimal numbers in the original
  functions were looked up in the C code. Those not found were read one by one. They are
  memory sizes, Windows error codes, unused code, or the same value written another way.

This found one boss floor list with two floors too many. The game has no enemies on
those floors, so it could not be seen in play. It is fixed.

## On the console

These things were done by hand on a real Vita and looked at: new game, title
menus, loading and saving, New Game+, a Survival start, the shop in all four
sizes, selling, the guilds, the town map, the end of the day, the pause pages,
the encyclopedia, the opening movie, and the attacks and skills of all eight adventurers.

## Unit tests

```sh
make -C tests
```

They run on the computer and need no Vita. Without a game copy, 3,190 tests pass
and 243 are skipped; with one (`OPENRECET_GAME_DIR`), 3,205 pass and 228 are
skipped. None fails. 227 of the skipped tests need memory addresses below 4 GB,
which macOS does not give to a program. On Linux the tests compile, but nobody
has run them there yet.

## Not covered

- **Drawing, partly.** All drawing functions of the original were read against the
  C code. The large ones for effects and flying shots were also run on both sides
  with the same input, and their triangles compared, and so were the colours that show
  the player's state (20,000 random states, no difference). Finished pictures were compared
  by eye, not pixel by pixel with the original.
- **Sound** by ear, and only partly. That the right sound starts at the right
  step was compared; how it sounds was not.
- **Most dungeon floors** have not been looked at on the console one by one.
- **Things around the engine.** The comparison ran on a computer. A file that is
  missing only on the console does not show there. One such case was found by
  reading and is fixed.
- **One complete play-through** from the first day to the ending, on the console,
  is not part of this record.
- The side-by-side tools are not in this repository, because they need the
  original program.

## Differences kept on purpose

None of these changes the rules for a fight, a price or a reward.

| Where | Original | Here |
|---|---|---|
| Shop camera | the height comes from a value in the save | Triangle also switches between two heights while the hint is shown; this is not saved |
| START on the title screen | ESC closes the game | does nothing |
| Picture | 4:3 | wide in the shop and in dungeons |
| Title, row "Clear Save Data", left or right | changes "Unread Text Skip", the row above | ignored |
| Pause menu closed while the save list is still sliding | the next save list jumps one row | starts clean |
| Selling with an empty bag, press right | reads a value in front of the list | "nothing selected" |
| Story script iv17_23, last line | does not wait | waits for a button |
| Story script iv17_31, one line | broken line, shows random memory | shows the text |
| Shaking text and faces in scenes | new random numbers for each drawn picture | the same; if a picture is late, later random results come in another order, with the same chances |
| A customer line whose list is empty | division by zero, the game crashes | uses the first line |
| Title, a button in the last second before the opening movie | music goes silent | the title music starts again |
| Second visit to Lapis Ruins 100F | exit is filed under a wrong number and works by luck | filed under the right number |

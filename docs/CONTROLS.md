# Controls

The game shows the right button names in its own texts. This page collects them
in one place. The left stick always does the same as the D-pad.

## Title and all menus

| Button | |
|---|---|
| D-pad | move the cursor; hold to repeat |
| Cross | confirm |
| Circle | back |
| Cross, during the opening movie | stop the movie |

Choose **Exit** in the title menu to close the game, or use the PS button as in
every Vita program. START does nothing on the title screen, so that you cannot
close the game by accident.

## Story scenes

| Button | |
|---|---|
| Cross | show the whole line, then go to the next one |
| Circle, hold | double speed |
| Square, hold | very fast. Works in scenes you have seen before, or always if **Unread Text Skip** is on in the options |
| START or SELECT | skip the whole scene. The game asks first |

## The shop

| Button | |
|---|---|
| D-pad | walk |
| Cross at the door | go out |
| Cross at the counter | the counter menu: open the shop, move tables, decorate and more |
| Cross next to Tear | Tear's menu |
| Cross at a shelf | put an item on it or take it away |
| Cross at the vending machine | fill it |
| Square at a shelf | details of the item on it |
| Triangle | change the camera |
| START or SELECT | pause menu |

**Moving tables:** D-pad moves the raised table, Cross changes to the next
table, Circle finishes. A table that blocks something cannot be put down there.

### Item lists

| Button | |
|---|---|
| Up, down | choose an item |
| Left, right | change the page or the category |
| Cross | take it |
| Square | item details; Cross, Circle or Square closes them |
| Circle | back |

### Selling and buying from customers

| Button | |
|---|---|
| Left, right | choose a digit of the price |
| Up, down | change the digit |
| Cross | make the offer |
| Square | item details |
| Up, down, then Cross | answer Yes or No |
| Circle | back |

## The town

| Button | |
|---|---|
| D-pad | choose a place |
| Cross | go there |
| Square, in the guilds and in item fusion | item details |
| Circle | back |

## Dungeons

| Button | |
|---|---|
| D-pad | walk |
| A direction twice, quickly | dash (Charme, Elan, Nagi and Griff) |
| Cross | attack, pick up, open a chest, use the exit |
| Square | choose the next skill |
| Circle | use the chosen skill |
| L | skill 1 |
| R | skill 2 |
| Right stick left | skill 3 |
| Right stick up | skill 4 |
| Right stick right | skill 5 |
| START or SELECT | pause menu: status, items and more |

The camera cannot be turned in dungeons. It is the same in the original.

**After the dungeon**, when you choose what to keep: up and down choose, Cross
takes or puts back, Square shows details.

## Encyclopedia

| Button | |
|---|---|
| D-pad | choose; going past the left or right edge changes the category |
| Cross | previous category |
| Triangle | next category |
| Square | open and close the details |
| Circle | back |

## Changing the buttons

Open `ux0:data/VSBT00001/assets/recet.ini` with a text editor (VitaShell has
one). Add the section `[option]` at the end. These are the standard values. You
only need the lines you want to change:

```ini
[option]
pad10=40
pad11=41
pad12=42
pad13=43
pad14=44
pad15=45
pad16=46
pad17=47
pad18=48
skill10=49
skill11=50
skill12=51
skill13=52
skill14=53
```

| Line | Action | | Number | Button |
|---|---|---|---|---|
| `pad10` | up | | 40 | D-pad up, left stick up |
| `pad11` | right | | 41 | D-pad right, left stick right |
| `pad12` | down | | 42 | D-pad down, left stick down |
| `pad13` | left | | 43 | D-pad left, left stick left |
| `pad14` | confirm, attack | | 44 | Cross |
| `pad15` | back, use skill | | 45 | Circle |
| `pad16` | details, change skill | | 46 | Square |
| `pad17` | camera, next category | | 47 | Triangle |
| `pad18` | pause | | 48 | SELECT |
| `skill10` | skill 1 | | 49 | L |
| `skill11` | skill 2 | | 50 | R |
| `skill12` | skill 3 | | 51 | right stick left |
| `skill13` | skill 4 | | 52 | right stick up |
| `skill14` | skill 5 | | 53 | right stick right |

- To exchange Cross and Circle, write `pad14=45` and `pad15=44`.
- If you write one `skill` line, write all five. The standard skill buttons are
  used only when none is set.
- START is always the pause button and cannot be changed.
- The new buttons work, and appear in the texts, after you start the game again.

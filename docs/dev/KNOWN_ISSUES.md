# Known issues

## Picture

- **4:3 with black bars** on the title, the town map, in the guilds and the
  market, in the pause menu, at the end of the day, in story scenes with a painted
  background, in story scenes in dungeons, and while a new place is loaded.
- The change between wide and 4:3 is a hard cut.
- The drawing code was compared with the original, but the finished picture only by
  eye. Small differences in transparency, order or colour are possible.

## Speed

- Three normal floors stay slightly under 59.5 pictures per second: Lapis Ruins 28F
  (58.7), Jade Way 12F (59.1) and Lapis Ruins 75F (59.3).
- Little room is left on Lapis Ruins 34F with 60 enemies, on Jade Way 13F and on
  Lapis Ruins 75F: about 60 to 63 pictures per second without the display limit.
- Amber Garden 20F: the boss's group attack brings the average down to 57.5
  pictures per second.
- The "Save" page of the pause menu runs at 45 to 53 pictures per second. Large
  half-transparent pictures lie over each other there. The game stands still at
  that moment, so nothing is lost.
- Short pauses can happen when a place is loaded, or when the next customer
  comes in.

## Data

- The Steam version is accepted, but a full build with a Steam folder has not
  been tried.
- Without FFmpeg on the computer there is no opening movie.
- PlayStation TV has not been tested.

## Code

- Comments with the word `PORT-DEBT` come from upstream and mark simplified
  places. Each was checked against the original. What remains concerns
  drawing, freeing memory, or table entries that do not exist in the real data.
- Some pictures of a scene stay in graphics memory after you leave it. This is known
  and leaves less fast memory for the next scene. The portraits have their own
  reserved place for this reason.

Differences that are kept on purpose are listed in
[Verification](VERIFICATION.md#differences-kept-on-purpose).

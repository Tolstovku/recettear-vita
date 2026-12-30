# Changes from upstream

This repository starts from OpenRecet, commit `900bfee`
(<https://github.com/Francesco149/openrecet>). `src/vita/` and a few helper
files are new. The engine files were changed only to fix differences from the
original program and to make things faster with the same result.

Addresses such as `0x46c5dc` are in the unpacked original program that upstream
documents. If you work on OpenRecet, the fixes below may be useful there too.

## New files in `src/`

| File | |
|---|---|
| `vita/` | the Vita layer, see [Architecture](ARCHITECTURE.md) |
| `button_hint.c` | names of the Vita buttons in texts and pictures |
| `customer_hearts.c` | the option "Customer Hearts" (default OFF): heart and "xN" while a customer is at the counter; not in the original game |
| `story_pictures.c` | the figures of a story scene: a picture that is named twice is loaded once, a failed one is tried again |
| `level_abilities.c` | loads the text of the "Level Abilities" page from `lvab.dat` |
| `tear_pages.c` | two of Tear's information pages (news, advance orders) |
| `sprite_asset.c`, `sprite_image.c`, `vita_sprite.c` | loading pictures without Direct3D |

## Fixes in game rules

- `customer_service.c`: a sales lesson during a sale clears the sell flag in the
  save too, not only in a copy (`0x45ef99`).
- `customer_service.c`: the list of lesson customers is read before the start of the
  table, as in the original.
- `customer_service.c`: the message about a crowd counts game steps, not drawn
  pictures.
- `title_continue_picker.c`: New Game+ no longer asks for a friend card. Only
  the Survival mode does (`0x49ab2a`).
- `scene.c`, `scene_adv_guild.c`: a new game started after a loaded one no
  longer keeps the old shop's stage and the old dungeon bag (`0x49a695`,
  `0x49a9a4`).
- `scene.c`: loading from the title clears an open shelf menu. Before, the game
  could be stuck in an invisible menu (`0x49a6b7`).
- `scene.c`, `scene1_postload.c`: the shown shop experience is set at each load and
  stage start. Before, a second loaded save could raise the shop level by itself
  (`0x435d65`, `0x49a877`).
- `record_hit.c`: shots and blasts no longer hit anyone while a story scene
  plays (`0x4386a3`).
- `sim.c`: a story scene waits while a stage is loaded.
- `scene_adv_guild.c`: the clock of a dungeon run starts at zero for each run.
- `retail_image.c`: at a new game, the original reads a little past the end of
  its item table, into its own program file. The engine reads the same bytes
  from `assets/recettear.exe`. Without the file, the random numbers after that
  point were different.
- `save_io.c`: two older PC save layouts are converted, not copied unchanged
  (`0x4903b4`, `0x490472`).
- `vita/main.c`: random numbers start from the clock, as in the original
  (`0x47bfed`).
- `party_move.c`, `record_hit.c`: the table of stage objects has its last row
  (an object that the game never places).
- `map_collision.c`: a place outside of the map has no triangles. Before, one
  entry in front of a table was read.
- `enemy_place.c`: a missing boss on the last floor of the third Boss Rush
  (`0x431b1c`).
- `dungeon_party.c`: the spray of one of Elan's skills leans the right way
  (`0x4489a9`).
- `dungeon_flow.c`: the reaction after a hit works right after a floor change
  (`0x437086`).
- `stage_post_load.c`: drop weights are rounded once, not twice (`0x436008`).
- `customer_service.c`: news in the shop brings customers who want the goods
  that were announced (`0x45f079`). An open item card is closed when the shop
  opens (`0x45edd5`).
- `sim.c`, `scene1_effects.c`: camera, attack points of large bosses, weapon
  trails and new drops move once per game step, not once per drawn picture
  (`0x404870`, `0x417710`, `0x459e61`).

## Fixes in story scenes and texts

- `scene1_dialogue_run.c`: fast forward shows a line at once only in scenes you
  have seen, or with "Unread Text Skip" (`0x46c5dc`).
- `scene1_dialogue_run.c`: moving backgrounds move (`0x46c580`); the colour
  command writes all its fields (`0x46daf8`).
- `scene1_dialogue_run.c`: a voice stops when its line is skipped (`0x46c450`).
- `scene1_dialogue.c`: one line of script iv17_31 with a missing colon is shown.
- `vita/main.c`, `main.c`: the town map draws story scenes. The way home after
  the last dungeon was invisible before (`0x454ae6`).
- `level_abilities.c`: the page shows its list. It is read from your own copy.

## Fixes in music and sound

- `music.c`: boss music, the music of the deepest floors, the jingle for a
  cleared floor, the theme for a defeat and for the lost game, and music that
  scripts ask for (`0x4998ca`, `0x49982f`, `0x499560`).
- `music.c`, `scene_day_end.c`: the fanfare when the coins are counted.
- `music.c`, `customer_service.c`: the music for a crowd in the shop.
- `music.c`: the title volume is held back while the scene of a lost fight plays.
- `scene_title.c`: the voice slider plays Recette's sample (`0x49af81`).
- `vita/main.c`: the first start uses sound 9, music 5, voice 9.

## Fixes in drawing

- `scene1_fx_overlays.c`: "Survival Mode" and "Endless Mode" on the day card
  (`0x40c2b4`).
- `scene_title.c`: the options panel slides out.
- `scene1_postload.c` and others: speech bubble, item notice, banner and tips are all
  cleared at the three places where the original does it (`0x4060ff`).
- `scene1_postload.c`: the marked shelf is cleared at a stage start
  (`0x4370aa`).
- `scene1_particles_tick.c`: size of chained sparks (`0x4105d0`, `0x411a7e`).
- `scene1_overlay.c`: the rotation of some effects is a number with a fraction,
  not an integer.
- `scene1_spawn.c`: two particle kinds that the game never uses.
- `scene1_camera.c`: camera offsets of the last room are cleared at a stage
  start (`0x437001`).
- `scene_map_meshes.c`: an enlarged shop shows the right room.
- Title cards of 30 bosses in dungeons 2 to 4.
- `storage.c`, `sprite_asset.c`, `scene_buy.c`: a picture that could not be read is read
  again. Before, one failed read could hide a talk portrait until the game was restarted.
- `encyclopedia.c`: the description and price under the list belong to the marked
  item in every category, not only in the first (`0x49fe55`).
- `scene_guild.c`: the menu stays visible during talks without a background
  (`0x494c75`); the chosen Yes or No flashes (`0x491ebe`).
- `scene1_dialogue_draw.c`: text without a speech bubble is at the right place
  (`0x46d300`).
- `scene1_hud.c`: colour of a counter (`0x40ac80`); the marker on the "Level
  Abilities" page is not drawn above the list (`0x40c048`).
- `scene1_shop_walker.c`, `vita/room.c`: the player's colour shows the state: red pulse
  (Berserk), dark tint (Dark Soul), flashes for recovery and level up (`0x456278`).
- `scene1_overlay_helpers.c`: some streaks of light start at the right moment
  (`0x4153b8`).
- `scene1_wide_followup_helpers.c`: five kinds of flying shots point forwards. Before, they
  flew back to front (`0x416f73`, `0x416fe6`, `0x417012`).
- `scene1_effects.c`, `scene1_wide_followup_helpers.c`: a shot that has landed leaves no light
  behind (`0x418f42`, `0x415f94`).
- `scene1_overlay_helpers.c`: the streaks of the black hole and of some lightning run inwards,
  not outwards (`0x40dbc3`); sparks that stand still are not drawn (`0x4154c7`).
- `scene_guild.c`: the market has its own name tag. Before, it showed the one of
  the Merchant's Guild (`0x49485e`).
- `encyclopedia.c`: the item card names the effect of all items that raise the maximum HP,
  not only of the first four (`0x48486f`).
- `xfile.c`: the mesh reader skips the animation blocks before it reads the file. Before, a big
  boss model needed one 25 MB block of memory for them, the Vita often had no such block, and
  the boss was invisible (first seen with the mouse on Jade Way 10F). The meshes are the same.
- `enemy_place.c`: the list of floors without normal enemy placement is the original one
  (`0x431b1c`). No visible effect.
- `scene1_records_b_spawn.c`, `scene1_maplight.c`: two rules that the game never uses now
  match the original (`0x44376a`, `0x437050`).

## Same result, faster

These engine files contain faster versions of functions: `map_collision.c`,
`model_anchor.c`, `xfile.c`, `scene1_overlay.c`, `scene1_particles_tick.c`,
`party_move.c`. Each is behind a `VITA_...` option in
`src/vita/CMakeLists.txt` and was compared with the original in the same way as
the plain version. See [Performance notes](PERFORMANCE.md) and
[Verification](VERIFICATION.md).

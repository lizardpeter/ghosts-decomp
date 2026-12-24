# The menus' and the HUD's pictures as shapes (P0122)

The game's menu and HUD pictures are 8 to 256 texels, made for about 1080 lines, and are stretched to the screen (B0183). The enhanced
Vulkan build draws the **plain shapes** among them from vectors at twice the screen's size with mips, as black-ops-2-decomp does (its P0122).

- **The rule:** plain shapes (arrows, dots, rings, frames, bars, buttons, sights) are redrawn as vectors. Painted art (weapons, dogs, skulls,
  hands, equipment, emblems, cards) stays the game's. Text comes from the typeface's file, never from drawings (docs/fonts.md), so
  a picture's words are `<text>` in one of those typefaces, which `pack.py` takes from `assets/fonts`, and pictures whose
  typeface isn't known wait.
- **`art/hud/`** has one SVG for each of the game's images, named after it, with its size as the viewBox. To change one, edit it and run
  `python3 tools/art/pack.py`, which writes `enhanced/gfx_d3d/hud_art_data.cpp` and refuses what of SVG it doesn't understand. The test
  fails if that is out of date.
- **In the game:** `Load_Texture` (`enhanced/gfx_vk/r_image.cpp`) asks `R_MakeHudArt` (`enhanced/gfx_d3d/hud_art.cpp`) first. The texture
  coordinates and the size the game knows stay, so nothing that places a picture changes. A change of resolution counts from the
  next start. The Direct3D package isn't changed.

## So far: 152 pictures

| Group | Pictures |
|---|---|
| Minimap | the players' arrows (you, teammates, party, firing, the broadcaster's), enemy dots with above and below, juggernauts, an enemy's target, the portable radar's ring, the objective rings; air strike, transport plane, sentry guns, ground drone, quadcopter and other drones, care packages, boxes of supplies and ammunition, a team-mate shouting |
| Objective markers | `waypoint_*`: CAPTURE, CONTESTED, DEFEND, LOSING, TAKING with A, B or C, and ESCORT; their words and letters are Eurostile Bold, from its file |
| In a match | the hit marker, the ammunition bar with its line and background, the crosshair, the charge's and the mine's sights, the scroll arrows, the grenade pointer, the D-pad arrow, the enemy counters |
| Menus | buttons (`btn_00a`, `btn_00d`, `btn_cas`), name boxes, title bars, pop-up bars, scoreboard end, slanted ends, clan hexagon, arrows, the lists' and scroll bars' arrows, dots, corner triangles, the scoreboard's speakers and the sides' frames |

## How they were made, and how close they are

Each picture's structure was set by hand and its numbers (corners, widths, colours, glows) fitted to the game's picture: drawn, averaged
down to the game's size and compared, until the difference stopped falling. The difference is the root mean square over the picture
of colour times coverage and of coverage. The middle one is 2.3%, the worst 7.3% (`cb_compassping_ugv_enemy`: hard, unsmoothed
pixels in the game's picture). Pieces that lie side by side
(a button's left end, middle and right end, the magazine's end and bar) are made from one drawing so that no seam shows.

## Not yet

- `blitz_time_*`, whose digits are the HUD's unidentified seven-segment ones.
- The hit markers with a yellow sign under them, whose signs are painted.
- The controllers' buttons, the scoreboard's scroll keys, the pop-ups' round icons, the sliders, the lobby's film icons, Extinction's menus.
- Extinction's D-pad arrows (16x8): too small to tell their shape from; they stay the game's.

# Sharp text (P0120, P0121)

The game has its fourteen text fonts at one size, for about 1080 lines, in one texture (`fonts/gamefonts_pc`, 1024 x 1404), and
stretches them to the screen (B0182). The enhanced Vulkan build makes that texture again when the fonts load and when the
resolution changes, at twice the screen's size with mips. Every letter keeps its texture coordinates, size and spacing, so
nothing that measures or places text changes. The way is black-ops-2-decomp's (its P0120 and P0121).

Each letter is drawn from the best outline there is, measured with the letter put where the game's is:

| Game fonts | Typeface | File in `assets/fonts` | Middle difference |
|---|---|---|---|
| smallFont, the letters of hudDigitalFont20 to 40 | Eurostile, regular (squeezed in smallFont) | `eurostile-regular.ttf` | 6%; 10 to 14% |
| boldFont, objectiveFont, hudNormalFont, hudSmallFont | Eurostile Demi (the same drawings are also sold as Bold) | `eurostile-bold.ttf` | 5 to 6% |
| extraBigFont (the menus' titles) | Eurostile Extended #2, regular | `eurostile-extended.ttf` | 11% |
| bigFont, normalFont, hudBigFont (menus, most of the HUD) | Eurostile T Medium, between the two | `eurostile-medium.ttf` | 4 to 5% |
| the digits of hudDigitalFont40, 30, 25, 20 (ammunition, score, time) | seven-segment, not identified | `hud-digits-40.ttf`, `-30`, `-25`, `-20`: ours, measured from the game's (below) | 3%, 6%, 9%, 3% |
| consoleFont | a typewriter face with strokes a texel wide | only enlarged | |

- A file is used for a font only if its letters are the font's: the middle difference (root mean square of the coverage) over
  letters is under 14%; the digits are looked for by themselves. A letter the file doesn't have, Cyrillic for one, is traced.
- **The digits' typeface:** none of 834 font files in dafont's LCD category (December 2026) is it, nor DSEG7: the closest is 24% away, where
  the right files are 5 to 13%. Capacitor, which players name, has other joints and a slanted seven. The gaps between the segments
  are finer than the texels, so tracing them gives lumps: the digits are measured instead.
- Tracing recovers an outline from a glyph's texels: each says how much of it the letter covers. bigFont's letters are about as
  large as the menus' on a 2160-line screen.
- The files go in `fonts` next to the exe in the Vulkan package. Without them all text is traced.
- `eurostile-extended.ttf` is the OpenType original with its curves turned into TrueType's, which the reader takes.
- The controllers' buttons are glyphs too, and pictures: they keep the game's colours, enlarged.
- The texture is BC3, 31 MB with its mips at 2160 lines. Making it takes about two seconds on two threads.
- **Not yet:** the Direct3D package, which leaves the texture alone (`Load_Texture` keeps the texels only in `enhanced/gfx_vk/`);
  the menus' and the HUD's pictures.

## Finding the typefaces

The game holds no font file: none in the exe, its DLLs or 415 multiplayer fast files (searched for TrueType and OpenType tables), only
the texture. What each font is was found by measuring files against it. A letter from the file is put on the extent of the game's, and
the difference is the root mean square of the coverage, the middle one over all letters. The right file is 5 to 13% away, a wrong
weight 15 to 20%, another face 25% and more.

| File measured | Result |
|---|---|
| Eurostile (URW 1992, version 1.10) | **used**: smallFont 6%, the digital fonts' letters 10 to 13% |
| EuroStyle Normal (Alex Bokov) | a near copy of it, not needed |
| Eurostile-Bold | **used**: the four bold fonts, 5 to 6%; the words and letters of the objective markers (docs/hud-art.md) |
| Eurostile-Demi | the same letters and weight as Eurostile-Bold (stem to capital height 0.192 in both), not needed |
| Eurostile Extended #2 | **used**: extraBigFont 11% |
| Eurostile T Medium (URW 1993, `EurostileT-Medi`, version 001.005) | **used**: bigFont 3.9%, normalFont 4.3%, hudBigFont 5.2%, letters and digits. Stem to capital height 0.153, the game's 0.151. It has no Cyrillic: that is traced |
| Eurostile Medium (Adobe 1992, `Eurostile-Medium`, version 1.00; the same as Linotype's Eurostile LT W01 Medium) | not the menus' weight: "Medium" is Adobe's name for the ordinary one. Stem to capital height 0.113, as the regular; 24% from bigFont, 20% from normalFont, 18% from hudBigFont. Not needed |
| the regular thickened by a constant all round (0.0125 em) | 10% from bigFont, but w, k and a 17 to 20%: the menus' weight is a drawing of its own |
| Eurostile Extended Black, the Obliques | no font of the game |

## The HUD's digits

Their typeface's file is still wanted; it may have been made for the game. Until then `tools/art/hud_digits.py` makes four files, one for each
size, from measurements. If the real one turns up it takes their place in `assets/fonts` and in `FILES`. Players' copies on FontStruct
(Ghosts7seg, CoD: Ghosts Hud Display) are redrawings.

**Looked for by picture:** MyFonts' WhatTheFont (December 2026) offered 90 fonts for them; the ones looked at, by their previews of 6, 8, 9 and 5:

| Font | Why not |
|---|---|
| Radiac (the nearest) | dots under the ends of 6, 9 and 5, no corner pieces, no arrowheads |
| FF ThreeSix 01 Mono 108 Bold | round-ended segments |
| MBF Reanimatic | the corners are joined to the bars |
| C-Nation | thin strokes, hairline cuts elsewhere |
| Recon | diagonals through 6, 8 and 9 |
| Klaxon One | wide, several upright cuts through each digit |

The rest of the 90, WhatFontIs and Font Squirrel's Matcherator have not been gone through.

**What the digits are, measured** (hudDigitalFont40, in its texels; one set of numbers for all ten digits, 2 to 3% from the game's):

- 20 wide, 22 high, the same left and right. Thirteen pieces at most: three bars, and on each side two corners, two uprights and an arrowhead.
- Uprights 4 wide, bars 4 high and 10.4 to 10.5 long, 0.75 between a bar and an upright.
- Arrowhead at half height, its point outwards at 10.8 from the top and its base 4.5 to 5 high on the inner side; cuts of 0.3 to 0.4 above and below it.
  In 2 and 5 it is the end of the upright. 0, 1 and 7 have it too.
- Corners taken off by 1.4 if straight, or by a radius of 2.2 if round: the texels fit both (3% and 2% off there), so they don't say which.
- They are drawn round.
- The three smaller fonts are the same design fitted to their own texels: 40's scaled down is 14 to 20% from them, so each has its own
  numbers (`SIZES`). 30 and 20 also have a gap between a corner and its upright, which 40 and 25 lost. A gap that a size has on one side only
  is shared between the two.

Rule: text comes from the typeface's own file, or stays the game's own. Letters and digits are not redrawn by eye; the HUD's digits are the one
exception to the first half, and are measured.

**To add a file:** put it in `assets/fonts` under one of the names in `FILES` (`enhanced/gfx_d3d/r_font.cpp`). It must have TrueType outlines
(an `.otf` has to be converted, as Extended #2 was with fontTools' cu2qu) and a Unicode character map of format 4.

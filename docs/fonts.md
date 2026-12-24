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
| bigFont, normalFont, hudBigFont (menus, most of the HUD) | a weight between the two, which we have no file of | traced from bigFont; `eurostile-medium.ttf` is used if it is there | |
| the digits of hudDigitalFont20 to 40 (ammunition, score, time) | seven-segment, not identified | `hud-digits.ttf` is used if it is there and matches; until then the game's own digits, enlarged | |
| consoleFont | a typewriter face with strokes a texel wide | only enlarged | |

- A file is used for a font only if its letters are the font's: the middle difference (root mean square of the coverage) over
  letters is under 14%; the digits are looked for by themselves. A letter the file doesn't have, Cyrillic for one, is traced.
- **The digits' typeface:** none of 834 font files in dafont's LCD category (December 2026) is it, nor DSEG7: the closest is 24% away, where
  the right files are 5 to 13%. Capacitor, which players name, has other joints and a slanted seven. The gaps between the segments
  are finer than the texels, so tracing them gives lumps; no drawing of ours stands in for them.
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
| Eurostile Medium (Adobe 1992, `Eurostile-Medium`, version 1.00) | not the menus' weight: "Medium" is Adobe's name for the ordinary one. Stem to capital height 0.113, as the regular; 24% from bigFont, 20% from normalFont, 18% from hudBigFont. Not needed |
| the regular thickened by a constant all round (0.0125 em) | 10% from bigFont, but w, k and a 17 to 20%: the menus' weight is a drawing of its own |
| Eurostile Extended Black, the Obliques | no font of the game |

**Still wanted:**

1. **bigFont, normalFont, hudBigFont** (the menus, most of the HUD): Eurostile in a weight between regular (stem to capital height
   0.113) and Demi (0.192); the game's is about 0.15. The likely one is URW's *Eurostile T Medium* (PostScript name `EurostileT-Medi`),
   whose family has a Regular below it; not measured yet. Adobe's *Eurostile-Medium* is not it. It goes to
   `assets/fonts/eurostile-medium.ttf`; the game takes it if it matches. Until then these letters are traced.
2. **The digits of the digital fonts.** See above for what they are not. To recognise them: rectangular strokes, corners that are
   pieces of their own with a gap beside them, an arrowhead between the two uprights at half height, a seven with a corner at its left.
   Players' copies on FontStruct (Ghosts7seg, CoD: Ghosts Hud Display) are redrawings. It may have been made for the game.
   It goes to `assets/fonts/hud-digits.ttf`.

Rule: text comes from the typeface's own file, or stays the game's own. Letters and digits are not redrawn by hand.

**To add a file:** put it in `assets/fonts` under one of the names in `FILES` (`enhanced/gfx_d3d/r_font.cpp`). It must have TrueType outlines
(an `.otf` has to be converted, as Extended #2 was with fontTools' cu2qu) and a Unicode character map of format 4.

# Front-end redesign: chosen direction "B+C" (zine layout, kinetic selection)

Chosen by the user on 2026-10-25 from the mock-ups at claude.ai/artifact/C8v9KXxf4YtJ64YpRGniKD (private canvas).
These files are the mock-ups' source (Design Component HTML: markup + a small JS class). Reference for the in-game build:

- HMain.dc.html, HLevels.dc.html - THE CHOSEN STYLE (main menu, level select).
- BMain / BLevels - the zine base it comes from; C2Levels - the kinetic ideas (per-game colours, selected card tilt).
- Career, Create, Online, Options, Pause - first-pass (direction A) screens: their CONTENT and structure (options = the
  ini keys) carry over; restyle them in the B+C look.

Style: ground #0A0A0A, paper text #F2EFE8, muted #B9B5AC / #8E8A82, rules #3A3A38, house accent safety yellow #F2E205;
per-game colours THUG2 #A48BFF, THUG #2FD38A, THPS4 #FF6B3D, THPS3 #3DB7FF, THPS2 #FF4F9A, THAW #F2C230, P8 #5FE0D0,
Misc #C9CBD0. Type: Anton (big condensed names), IBM Plex Mono (labels, numbers, hints), IBM Plex Sans (body). Layout:
left column of items in huge type (no numbers - the user, 2026-12-13), right side full-bleed art (loading screens) with the big name and a mono
kicker. Kinetic selection: only the selected line moves - translateX(24px) rotate(-3deg) with a slanted colour cut
(parallelogram) behind it, text turns black. Motion (not in the mock-ups): selection snaps in ~120 ms; screen changes
are one diagonal wipe in the game's colour; confirming a level slices the big name along the cut and the loading
screen comes up through the gap; art pans 2-3% over 10 s.

## The style system: skins (round GAMEUI, 2026-12-14)

The user found the B+C look "kind of professional" and asked for a skate game's attitude. Every screen now draws with
one set of tokens - a **skin** (src/frontend/new_frontend_style.h) - and the shared parts read them; no screen has a
look of its own.

- **Tokens per skin:** accent and the ink on it, sticker paper and ink, neon (the kicker), ground, halftone ink; the
  surfaces' strengths (grip-tape grain, halftone wash, film noise, the display face's wear); motion (the slam distance,
  the rows' stagger, the entrance's length, the overshoot of every snap, the selected row's tilt and growth, the idle
  drift's period, how often the neon stutters); the menu voice (which sound stands for each of the game's menu cues)
  and the open sound.
- **Skins:** `thug2` (the house: safety yellow on black, the most grit), `thps3` (its blue, pale paper, less grit, a
  softer snap), `thps4` (its orange, heavier grit, the hardest slam). A ported career's overlay entry names its skin
  (`skin=<game>`, thug2-content-pipeline ported_careers.ts) and the front end uses it while that career runs; anything
  else is the house's. An id the engine doesn't know is logged once and drawn in the house's.
- **Display face with attitude:** Anton, worn - specks and a rough edge baked into its big sizes (36 px and up) in the
  atlas from noise in each glyph's own em units (the same marks at every size, each letter its own). The small type
  (Plex Mono / Sans) stays clean. No new font file: nothing was downloaded (the repo's OFL set only).
- **Textures:** three tiles made into the fonts' atlas at build time - grip-tape grain, a staggered halftone dot, film
  noise. The list column is grip tape (dark grains and light glints drifting slowly) with a halftone wash in the
  skin's ink toward its edge; dialog bands the same; the whole window a faint noise stepping 12 times a second.
- **Stickers and tape:** a screen's title (the header) and the list's section dividers (EXTRAS) are stickers - the
  display face on torn paper with a shadow, slapped on at -1 to -3 degrees (from the words: the same each frame);
  the dialog's kicker too. The selected row is a strip of tape in the accent - torn ends, grit showing through, a
  sheen along its top - in place of the slanted cut.
- **Motion:** a screen's parts slam in from the left with the skin's overshoot (a back-out curve), the header first
  and each row a stagger after the one above; the big name on the right comes the other way a beat later. The
  selection snaps out over 0.18 s with the same bounce, tilts by the skin's degrees and grows a touch (6 %).
- **Idle life:** the art drifts across its pan range over the skin's period (26 s); the kicker in the neon colour
  stutters - three quick dips over a quarter second - every few seconds.
- **Level-flavoured pause:** the pause column is printed faintly over the level's own picture (its level-select art,
  levels.json), its edge washed and ruled in the level's game colour - from the level's data, no list.
- **Sounds:** the game's menu sounds are cues; the skin voices them (engine/sound/menu_voice.h, read by PlaySound):
  a choice is a board's clack (SK6_BoardGrab01), Back a short scrape (SK6_BoardScrapeLong02_11 pitched up), the
  selection moving the game's own tick; a screen coming up plays the menus' fly-in quietly. Only sounds the game keeps
  loaded in every mode. A ported career's menus sound like its own game (round UISKATER): make_menu_level
  (thug2-content-pipeline menu_level/career_skin.ts) reads the source install's front end - THPS3's menusounds.qb
  (the select / accept / back scripts its exe calls by name), THPS4's gamemenu.qb (generic_menu_* sounds) and its
  dialog box's animate-in - converts those files into the overlay (sounds\<game>\menu) and lists them in the career's
  entry (`menu_sounds={up= down= choose= back= sideways= open=}`, each with the source's volume and pitch). The style
  plays them for the game's cues at the source's own volume; a role the source game has no sound for keeps the house's
  (THPS3 has no sideways or open sound); THPS4's open sound is its dialog box's animate-in.
- **The careers' own fonts (round UISKATER):** the same entry's `skin_fonts={display= body=}` names the source game's
  menu fonts converted to the game's .fnt.xbx (THPS3's title / large, THPS4's menu title and item fonts). The front
  end bakes each bitmap glyph into its atlas over the display / body face at every size (scaled to the face's line,
  resampled), so a ported career's menus are lettered in its game's own fonts, drawn in the skin's ink (not the
  glyphs' own colours); a character the bitmap font lacks falls back to the face.
- **The skater beside the pause menus (round UISKATER):** over a level, the pause menu and the plain lists and menus
  under it show the player's skater standing right of the list, off the board, idling as the main menu's skater does
  (src/frontend/new_frontend_skater.cpp: an Element3d cloning the skater's model on the human skeleton with the
  `default` idle, as THUG2's own pause deck is made). It is fitted to its spot (design x 900-1180, y 80-520: its feet above the big name) from
  where the camera sees its box, then faded in; the pause dim is cut away round it with a feathered edge. A ported
  career's pause menus show him too; the front end's own lists (not over a level: their ground is opaque) don't.
- **Copy:** the game's pause items said shorter (RETRY, RETRY LAST, GOALS, END RUN, END GOAL, START RUN, CHANGE
  SKATER); dialog kickers HOLD UP / HEADS UP / HANG TIGHT.

Before / after captures of the main screens were taken in a workspace at 1280 x 720 (kept with the round's record, not in the repo).

## The start-up's animation (round FASTBOOT, 2026-12-17)

From the window being made until the first menu (`src/platform/boot_splash.cpp`, the scene in `boot_tape.cpp`; round
TAPESPLASH 2026-12-17, before it a board flipping under the wordmark): a stack of hand-labelled video tapes, one for every
game; THUG2 & EXTRAS comes off the top, the camera follows it into the recorder and goes on into the television, and the
name - on a worn tape, its colours apart - fills the window from 1.65 s on. A start-up over 3.5 s cuts to clips of a
skater in silhouette behind the name. Marker labels (Permanent Marker), the display face, no words about loading but the
recorder's own. It is a
click-through window of its own over the game's, painted by GDI+ and moved by its own sampler on its own thread: it needs no renderer, the boot scripts'
loading doesn't hold it up and nothing waits for it. It fades out (0.22 s) over whatever comes first: the level, a
loading picture of the game's own, or the intro movies. Not shown where Direct3D 9 takes the display (full screen).

## The ported careers' level list (round CAREERLAYOUT, 2026-12-11)

The level list of THPS4's career and THPS3's (the CAREER menu's THPS4 / THPS3 items, the pause menu's change-level
item) had grown into one tall text list: the career's totals as two rows of the list (PRO PTS TO SPEND, CASH), each
level a single line of words ("SAN FRANCISCO LOCKED - 8 POINTS", cut off at the panel's edge), a "UNLOCK WITH CASH"
row in the middle of the same list. Nothing lined up and nothing could be read at a glance.

What was surveyed (captures: docs/design/frontend/careerlayout/):
- the level list - totals rows, one line per level with goals / lock words, the cash group;
- the RESUME CAREER / NEW CAREER menu (two items, unchanged), its NEW CAREER warning (a dialog, unchanged);
- the buy dialogs - "buy this level for $n?" (Yes / No), "Not enough cash" (OK) - unchanged;
- GAME PROGRESS (YOUR OPTIONS: the goals screen's look, unchanged - it already had the clean layout).

The design is the goals screen's look - the screen the user already knows from GAME PROGRESS and VIEW GOALS - with a
selectable list. The list is for levels only; totals go where the big numbers go.

```
 <- BACK   LEVELS                                  27/190          |  THPS4 CAREER
 ------------------------------------------------------------      |
 01  [#]  College                              3/21                |  PRO PTS        CASH
 02  [#]  San Francisco                       8 PRO PTS            |  3              $1250
 03  [ ]  Alcatraz                            8 PRO PTS            |
 04  [ ]  Kona                                 LOCKED              |  27 /190 done
 05  [ ]  Shipyard                             LOCKED              |  =====-----------
 06  [ ]  London                               LOCKED              |  THPS4 CAREER   (big)
 07  [ ]  Zoo                                  LOCKED              |
 UNLOCK WITH CASH                                                  |
 ------------------------------------------------------------      |
 08  [ ]  Carnival                             $15000              |
 09  [ ]  Chicago                              $15000              |
 A UNLOCK                                                  B BACK  |
```

- Left: one line per level - number, a mark (yellow when every goal is done, outlined when open, dark when closed), the
  name, and one right-hand column: the goals won / listed for an open level, or what a closed level costs (the career
  points - yellow while the player has them -, the cash for the cash group), LOCKED when goals or other levels decide.
  Names are fitted to their column; nothing is run together with status words.
- The levels bought with cash are their own short group under a heading and a rule, after the others; once bought a
  level moves up into the main list in the career's order.
- Right: the career's name big, the goals done over their bar, and above the name the career's figures - PRO PTS and
  CASH (THPS4's), STAT PTS while there are stat points to spend. THPS3 has no money and no career points: its screen
  shows only the goals and, when it has them, its stat points.
- Hints at the foot say what the selected level does: A PLAY, A UNLOCK (career points), A BUY (cash); a closed level that
  cannot be had has none.
- Moved out of the list: the totals (to the right), GAME PROGRESS and RESET LEVEL GOALS stay in YOUR OPTIONS where they
  were put by round CAREERMENU / CAREERRESET.

How it is built: the overlay's newfe_ported_career_menu now makes one item per level, named by the level alone, in the
list's order (levels that can be played or are still ahead, then the closed cash levels); the new front end reads the
career's own data (ported_career::read_progress: goals won / listed, open, the points or cash price) and draws it as
the goals screen with a selection (Kind::Goals, `goals_career_`; src/frontend career_list_view). The items keep the
keys, the mouse and every flow (play, unlock with points, buy with cash). THUG2's story and classic are untouched.

## The CAREER menu (round CAREERMENU, 2026-12-12)

THUG2's own modes first - Classic, then THUG2 Story - then a divider, EXTRAS (a mono label over a rule: not a choice, no number, skipped by keys, pad and mouse), then the ported careers in the release order of their source games (THPS3, THPS4, THUG1...; the year is a fact of the game, GAME_RELEASE_YEAR in the pipeline's ported_careers.ts). THUG Story, coming soon, stands in THUG1's place until its career is ported.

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

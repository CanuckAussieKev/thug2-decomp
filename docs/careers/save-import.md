# Importing a THPS3 / THPS4 career save

A ported career can start from the player's own save of the source game: its start menu (CAREER > the career) shows
**IMPORT THPS3 SAVE** / **IMPORT THPS4 SAVE** when the save is where the converter found the game. The import makes the
career new and gives it what the save holds; with progress already saved it asks first. A save that can't be read
changes nothing and says so.

What is read, and from where, is data: the converter writes it into the career's json as `save_import` (thps3_save.ts /
thps4_save.ts in the converters; the save format and the mapping in the converter core, level_port/save_buffer.ts and
career_save.ts); the content pipeline puts it in the career's
`ported_careers` entry; the engine reads it (src/game/skate/career_import.h, the commands PortedCareer_CanImportSave /
PortedCareer_ImportSave in ported_career.cpp). Nothing in the engine names a game.

Addresses are THPS3's and THPS4's reference builds'.

## The format both games share

Both saves are one script structure in the struct-buffer format THUG2 inherited (engine/script/struct_buffer.h):

| bytes | meaning |
| --- | --- |
| type byte | low 6 bits the value's type; `0x80`: the name is a 1-byte index into the short-name list; `0x40`: a 2-byte index into the medium list; neither: the name's 4-byte checksum |
| name | as the type byte says |
| value | 1 int (4), 2 float (4), 3 string / 4 local string (C string), 5 pair (2 floats), 6 vector (3 floats), 10 structure (nested, ends with 0), 12 array (element type byte, u16 count, the elements: ints, names and floats as 4 bytes), 13 name (4), 14 s8, 15 s16, 16 u8, 17 u16, 18 int 0, 19 float 0 |
| `0` | ends a structure |

The short-name list is the game's `compress.qb` `WriteToBuffer_CompressionLookupTable_8`: 166 names (appearance
parts, the profile's info fields, the stats, the key combos), the same in THPS3 and THPS4 and not THUG2's; the medium
list is empty. The engine reads the save with the list from `save_import.names` (struct_buffer.h `NameLists`), not with
THUG2's.

## THPS3: `Data\Settings\OptionsAndPros\main.opt`

Path builder 0x004147E0 ("/OptionsAndPros/main.opt"), written by 0x00414D50, read by 0x00415710. No checksum.

| offset | field |
| --- | --- |
| 0 | the title, a C string ("Options and Pros") |
| after it | the structure (written by 0x00414FA0): `GlobalOptions`, `GameRecords`, `DefaultInitials`, one structure per skater (hawk ... the secret skaters; the custom skater's looks are not here), `CurrentSkater` (name), `DisplayName`, `FileName` (the skater list: 0x004BE570 writes, 0x004BE6E0 reads) |

A skater (0x004BC950 writes, 0x004BCAB0 reads): `version_number`, `appearance`, `info` (display_name, name, stance, the
stats - `air`, `ollie`, `speed`, `spin`, `switch`, `rail_balance`, `lip_balance`, `manual_balance`, `hangtime` -,
`points_available`, `trick_mapping`, `default_trick_mapping`, `specials`, `max_specials`), `Career`, `DeckFlags`.

`Career` (0x004BB370 writes, 0x004BB570 reads; in memory at the profile's +0x558):

| field | in memory | meaning |
| --- | --- | --- |
| `GoalFlags` [32] | +0x04 | 16 levels x 2 words: bit `GOAL_<kind>` of level `LevelNum_<level>` is the goal done - SetGoal 0x004BAF60 / GetGoal 0x004BAFF0 (word `(goal >> 5) + level * 2`). A competition's medals are bits `GOAL_BRONZE` 0, `GOAL_SILVER` 1, `GOAL_GOLD` 2 |
| `LevelFlags` [32] | +0x84 | the same shape: `GOAL_STAT_POINT1..5` (55..51), the letters (57..61), `GOAL_DECK` 56 - SetFlag 0x004BB260 |
| `GlobalFlags` [8] | +0x114 | 256 flags - SetGlobalFlag 0x004BB1D0 / GetGlobalFlag 0x004BB230 |
| (not saved) | +0x138 | the current level |

The career is the current skater's, except global flags from `FIRST_SHARED_GLOBAL_FLAG` (100) on: those are the first
skater's (0x00420FE0, the script commands' global-flag reader - so level unlocks such as the Warehouse are shared).

## THPS4: `Save\<name>.CAR`

Path builder 0x00513FF0 ("Save/%s.CAR"), written by 0x00512EE0; the save list 0x00515270 reads each file's header and
summary. The file is padded with 0x69 to a fixed size.

| offset | field |
| --- | --- |
| 0x00 | the CRC (0xEDB88320, from 0xFFFFFFFF, no final xor) of the bytes used, with this word as 0 |
| 0x04 | the summary's CRC |
| 0x08 | the summary's size (the list refuses one over 100) |
| 0x0C | the bytes used (the header, the summary, the contents) |
| 0x10 | the version: `VERSION_OPTIONSANDPROS` (memcard.qb, 24); another is "BadVersion" in the list |
| 0x14 | the summary structure: `cash`, `NumGoalsBeaten`, `filename` |
| after it | the contents |

A wrong summary CRC lists the save as damaged (0x00515270).

The contents: `GlobalOptions`, `GameRecords`, `DefaultInitials`, one structure per pro (`Hawk` ... `jenna`: version,
`Appearance`, `info` with its own stats - THPS4's pros each have theirs, `flip_speed` among them -, `trick_mapping`,
`specials`), `CurrentSkater`, `DisplayName`, `CASFileName`, `FileNamePad`, `career`, `GoalManagerParams`.

`career` (0x004DCBC0 writes, 0x004DD6A0 reads): `GoalFlags` [128] (+0x04) and `LevelFlags` [128] (+0x204) - 16 levels x
8 words, all 0: THPS4's goals are the goal manager's -, `GlobalFlags` [16] (+0x444, 512 flags: global_flags.qb),
`GapChecklists`, `VisitedLevels`.

`GoalManagerParams` (0x004EB9C0 writes, 0x004EBD40 reads):

| field | meaning |
| --- | --- |
| `GoalManager_Params` | `goalPoints` (unspent), `totalGoalPointsEarned`, `cash`, `total_cash`, `NumGoalsBeaten`, `proChallengesUnlocked`, `isPro`, `proSpecificChallenges` {pro = done} |
| `<goal id>` | one record per goal of the levels played (0x004E8CE0 writes): `levelNum`, `isLocked`, `hasSeen`, `hasBeaten`, `isProSpecificChallenge`, `win_record`, `timesLost`, `timesWon`, `timesStarted`; a competition adds `gotBronze` (int), `gotSilver` / `gotGold` (names: 1 when got), `reward_given`; a minigame `minigame_record`, `cash_limit` |

Restoring a record (0x004E8B30): `hasBeaten` marks the goal won; `isLocked` 0 opens it - except an unwon
`pro_specific_challenge`, which opens only when the current skater is its pro (`goal_pro_last_name_checksums`);
`hasSeen`, `win_record`. Then (0x004EBD40) `isPro` opens every `pro_goal` (Master) goal, and `proChallengesUnlocked`
turns the pro challenges on.

## What imports

| from the save | into the career |
| --- | --- |
| THPS3: a `GoalFlags` bit of a level the career has | the goal `<level>_classic_goal_<Kind>` won (`GOAL_HIGHSCORE` -> HighScore ... `GOAL_TAPE` -> SecretTape); a competition's medal bits -> its goal won with its best place (gold 1, silver 2, bronze 3) |
| THPS3: `LevelFlags` `GOAL_STAT_POINT<n>` | the career's flag `<level>_stat_point_<n>` (the stat point stays collected) |
| THPS4: a goal record of a goal the career has | won (`hasBeaten`), with its medal (`gotGold` / `gotSilver` / `gotBronze`) and record; an unwon main goal the save had open stays open. A pro challenge or Master goal (the career's goal tiers) is imported only when won - the tiers open the others as THPS4 did (below) |
| global flags | each flag the game's scripts pass to SetGlobalFlag / GetGlobalFlag, and each level's own unlock flag, by its name - a converted level's `LEVEL_UNLOCKED_<x>` as the level's open flag `ported_career_open_<level>`. A flag the scripts also clear (UnSetGlobalFlag) is state, not progress - a notice waiting to be shown, a cheat switched on, an option - and is left out. Cheats and movies unlocked come over as flags |
| THPS4: `goalPoints`, `totalGoalPointsEarned`, `cash` | the career's goal points, points earned and cash (THPS3: one point per goal won, as the career counts them) |
| THPS4: `proChallengesUnlocked`, `isPro` | the career's flags PRO_CHALLENGES_UNLOCKED, TURNED_PRO - its pro challenges and Master goals open as THPS4 had them (0x004EBD40) |
| the current skater's `info` stats and `points_available` | the career's stats (its own stat names); a stat below the career's floor (5) is raised to it - the career can't hold one lower |
| every other skater's `info` stats and `points_available` | that skater's own stats in the career (a career that keeps stats per skater - both), the same floor |
| THPS3: every other skater's `Career` | that skater's own career - its goals won, medals, stat points and its own global flags (under 100); the shared ones (100 on) are the first skater's, as for the current skater |
| every skater's `trick_mapping` (its named key combos) and `specials` | the THUG2 skater of the same name's bindings, over the career's defaults; a trick the career's game hasn't is given the default back. The unnamed entries (THPS3's key-map groups, `- = HawkLip`) are the defaults the career already has |
| `CurrentSkater` | the skater chosen, when THUG2 has a skater of that name |
| goals won | counted as rewarded (no reward paid again: the save's cash already holds what they paid), goals beaten |

Each skater's part is kept per skater as the source game kept it (docs/careers/differences.md "Progress per skater"):
the current skater's is the one in play, the others' come into play when their skater is chosen.

Not imported: appearances and the custom skater's looks (THUG2's CAS parts differ), gap checklists, visited levels,
records and options, THPS4's `proSpecificChallenges` (which pros won their challenge: the goals won say it), THPS3's deck and letter
flags (`GOAL_DECK` is a deck unlock THUG2 has no counterpart of; the letters are the SKATE goal's).

## Exporting back to the vanilla game (design - not built)

What a vanilla game does with a save that records each of the ported career's differences, from the code that reads it.
"Harmless": loads and plays; "breaks": loads into a state the game can't reach or undo; "refuses": the save isn't loaded.

| difference | what the vanilla game does with it |
| --- | --- |
| THPS4's container | refuses a wrong summary CRC ("damaged") or version ("BadVersion" - 0x00515270): an export must write both CRCs and version 24, and the summary (cash, NumGoalsBeaten, filename) |
| pro challenges and Master goals | opened by THPS4's own steps (the career's goal tiers, round PERSKATER): the career's flags PRO_CHALLENGES_UNLOCKED / TURNED_PRO are `proChallengesUnlocked` / `isPro`, its skater marks `proSpecificChallenges` - written as they are, nothing vanilla couldn't reach. (Careers saved while rounds PROGOALS / GOALOUTRO opened them level by level may hold pro challenges or Master goals won without those steps: a won goal stays won in vanilla for anyone - 0x004E8B30 restores `hasBeaten` with no pro check -, harmless) |
| per-skater stats | THPS4 kept each skater's `info`: written to each skater's own |
| CAREER RULES switches | no field of the save holds them; a component the reader doesn't know is passed over (0x004EBD40's records: a name with no goal finds none). What the rules changed does reach the save: under THUG2 PHYSICS the career's stats are THUG2's ten - an export writes the career's own stats (its game's set), not the rule's |
| stat floor 5 | the save's stats are read back as they are (the skater's `info`, 0x004BCAB0 / THPS4's pro structure) and 5 is within what the games' stats screens hold (THPS4's gamemenu.qb stats_menu_change_stat lowers a stat to 0 at the least; THPS3's stats element 0x004D3640): harmless. It records stats a vanilla skater might never have had (THPS4's Hawk starts with Ollie 3; here it is 5) |

THPS3 has no checksum, no tiers and no pro challenges: the differences there are the stat floor and the rules (as
above). Its careers are per skater as in THPS3: an export writes each skater's own `Career` (the shared flags, from 100
on, into the first skater's, as 0x00420FE0 reads them).

Options for each difference:
1. **Write as is**: every goal, flag, point and stat as the career has them. THPS4 loads it; pro challenges open to
   another pro are locked again, Master goals open without being pro stay open.
2. **Write only what vanilla could reach**: won goals always (vanilla keeps a won goal for anyone); an open pro challenge
   or Master goal written locked unless vanilla's own step to it holds (90 goal points for the current pro's challenge;
   that challenge won - then `isPro` 1 - for the Master goals); `proChallengesUnlocked` only at 90 points; stats as
   they are (in range).
3. **Mark it**: write as is, plus a component of our own (e.g. `ported_from = thug2_decomp`) that the vanilla reader
   passes over and our import recognises - for a round trip without loss. Vanilla still sees option 1's state.

Recommended: option 2 for what a vanilla game plays (no state it can't reach), with option 3's mark so that importing
the export back restores the career's own open tiers.

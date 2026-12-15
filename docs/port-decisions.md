# Port decisions

Where a ported career or level does something other than its source game did, the user decides it; each such decision
is a row here. Code that carries one names its row (`// port decision D-n`). A row marked "undecided" is an open
question, not a licence.

| Row | What the port does differently | Where | How many | Why | Decided |
| --- | --- | --- | --- | --- | --- |
| D-1 | THPS3's replays (the pause menu's and the run's end's replay items) are not there | the THPS3 career's pause lists (tools/pipeline menu_level/career_pause.ts) | every THPS3 career level | an engine limit: THUG2 has no replay system to play them | user, 2026-12-15 |
| D-2 | THPS3's cheat flags CHEAT_ON_1-12 (global flags 185-196) are shared by every skater of the career, as THPS3's flags from FIRST_SHARED_GLOBAL_FLAG (100) on were | thug2-thps3-level-converter thps3_save.ts flagsByParameter / perSkater | 11 flags (CHEAT_ON_12 is never used) | as THPS3 | user, 2026-12-15 |
| D-3 | THPS3's first-person cheat leaves its chase camera alone in its camera mode 0xE; the port has no such mode and always puts the camera at the skater's head while the cheat is on | src/game/rider/skater_camera_update.cpp RiderChaseView::tick_frame | 1 | THPS3's mode 0xE is not identified yet | undecided |
| D-4 | THPS3's movies screen (Options' movies: 28 rows locked by the movie flags, Play Unlocked Movies) is not in the port yet: THPS3's movies are MPEG-1 program streams, which the game's FFmpeg build can't read (it is built for Bink, MOV, H.264 and MPEG-4 only) | the THPS3 career menu; tools/ffmpeg/build_ffmpeg.ts | 1 screen, 25 movies | needs an FFmpeg build with the MPEG-PS demuxer and the MPEG-1 video / MP2 audio decoders | undecided |
| D-5 | THPS3's Create-a-Skater name check (casmenu.qb check_for_neversoft_skaters, which the weeatdirt code turns on: a Neversoft name typed gives that skater's look and a fresh career) is not in the port yet | the THPS3 career's Create-a-Skater (tools/pipeline menu_level/career_cas_thps3_general.ts) | 61 names (teamcheat.qb master_neversoft_skater_list) | not ported yet | undecided |

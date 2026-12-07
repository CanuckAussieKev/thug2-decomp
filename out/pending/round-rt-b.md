# Round RT-B - red team: the network handlers and the data formats they process

Branch `round-rt-b` (worktree .claude/worktrees/round-rt-b). Read-only audit plus one offline check program
(`thug2_rtb_check`, src/tests/rtb_check.cpp). Nothing fixed (no finding is a proven Critical by the brief's scale).
No game run, nothing online.

Method: every handler NETIN's table lists was followed past the rule check into what it does with the values -
object updates -> RiderRemoteSync playback; skater messages (0x29-0x41, 0x76-0x78, 0x8C) -> the state history ->
anim channel / timeline / model spin; face texture 0x7E -> FaceSkin -> replace_face_texture -> texture loader ->
Gpu lock -> image edits; graffiti 0x96-0x9A; park map 0x6C / rails 0x88 -> ParkLayout / RailAuthoring;
decompressors (net_expand.cpp, re-read). A handler-level harness with a live session was not built (too much game
state); instead the dangerous inner functions are driven directly with the game's own code (fake Gpu with guard
bytes, the real ModelSpin / AnimTimeline / load_texture_memory).

## Findings (by severity)

### RT-B-01 - Face texture (0x7E) image header: heap overflow with peer-chosen length and content - HIGH (proven)
- Surface: 0x7E face texture, server and client handlers (SkateNet::handle_face_texture, skate_net_relay.cpp:824).
- Attacker: any client (the host's server handler parses it, then streams it to every other player, whose client
  handler parses it again); or a hostile host directly. Precondition: in a net game with a skater (rule
  kNeedsSenderSkater on the server side; nothing on the content).
- Chain:
  1. handle_face_texture -> FaceSkin::read_from copies the first 0x4420 bytes - the peer's - into image_
     (face_texture.cpp:355).
  2. RenderModel::replace_face_texture (model_geoms.cpp:656) -> TextureSet::read_texture_buffer(image_, 0x4420) ->
     PcTexDict::load_texture_data -> PcTexture::load_memory -> render::load_texture_memory (texture_file.cpp:216).
  3. The 32-byte image header is the peer's. image_format::decode_format (formats/image_format.cpp:28): any format
     not 0 / 2 / 0x13 gives `bits = format`, palettised only below 0x10 - so format 0x80 is "128 bits a texel".
  4. fits_its_texture (texture_file.cpp:122) compares only texel COUNTS (image_width*image_height <= width*height),
     never bytes per texel.
  5. The texture is created A8R8G8B8 width x height; the Vulkan Gpu's lock_level returns a std::vector of exactly
     width*height*4 bytes (vulkan_gpu.cpp:262-279).
  6. copy_texels memcpy's texel_size = (bits/8)*image_w*image_h bytes (up to the 0x4400 the peer sent, then memset
     zeros to the full size) into it (texture_file.cpp:278-287) - a CRT-heap overflow. The swizzled path
     (power-of-two sizes) overflows the same level through os_layer::unswizzle (texture_file.cpp:295-296).
- Proof: thug2_rtb_check section 1 runs the real load_texture_memory on a fake Gpu whose levels carry 64 KiB of
  guard bytes: format 0x80, 3x1 -> 36 peer bytes past the 12-byte level; format 0x2000, 7x3 -> ~21 KiB past an
  84-byte level (17 KiB of them the peer's); 4x4 swizzled -> past too; a normal 32-bit image stays inside. RESULTS
  below.
- Impact: write of arbitrary length (bits up to 2^32: up to GBs, i.e. also a guaranteed crash) with ~17 KiB of
  attacker bytes after a small heap block, on every player's machine, from one client message. Memory corruption
  with a controlled payload; no exploit path shown (CFG / ASLR / /GS in our exe) -> High by the brief's scale; for
  THUGPRO (THUGPro.exe without ASLR / DEP) a credible code-execution path -> treat as Critical there.
- Status in our build: OPEN. Vanilla: affected and worse (the original had no fits check at all; D3D9 managed
  surface overrun). THUGPRO: affected - its proxy registers the original's face handler (thugpro_proxy
  Code/SkPro/Modules/Skate/SkateNet.cpp:170 / :242, Skate::handle_face_data), no content check.
- Fix idea (for the lead): load_texture_memory / read_texture_file accept only bits in {8 (palette), 16, 32} (and
  palettised 4/8), and fits_its_texture compares bytes: texel_size <= level bytes. Also consider validating the face
  image header in the rule table (0x7E: width/height <= 128, format 0 only - THUG2 sends a fixed format).

### RT-B-02 - Spin model (0x76) sine power: a 2^31-iteration loop every draw (freeze) - MEDIUM (proven)
- Attacker: any client (host relays 0x76, skate_net.cpp:255-259) or the host. Target: any skater id (see RT-B-07).
- Chain: handle_skater_messages kSpinModel (skate_net_relay.cpp:1107) stores sent.power (i32, unchecked) ->
  RiderRemoteSync::play_event (nonlocal_playback.cpp:616) -> append_one -> each draw
  MeshInstanceModule::get_draw_matrix -> bearing(axis) -> bearing(spin) (model_component.cpp:109-140):
  `for (int i = power - 1; i > 0; --i) sine *= sine;` With power = INT_MAX and period = INT_MAX ms (24 days), each
  spin costs ~2^31 dependent multiplies per evaluation; up to 6 spins x 3 axes per skater, every draw.
- Proof: thug2_rtb_check section 3 times bearing() at 2^22 and 2^25 and extrapolates to INT_MAX (RESULTS below).
- Impact: every receiver's game stalls for seconds per frame for 24 days (effectively hung) - forced quit.
- Status: OPEN. Vanilla / THUGPRO: affected (original code; THUGPRO relays 0x76 with the original handler).
- Fix idea: clamp power (THUG2's scripts use small SinePower values) and period at receive (rule-table field ranges),
  or bound the loop.

### RT-B-03 - Face texture (0x7E): a damaged image or a missing overlay -> null TextureRef dereference - MEDIUM
(precondition proven, crash by reading)
- Attacker: any client (relayed) or the host.
- Chain A (image): load_texture_memory returns nullptr for an all-zero header (create_texture(0,0) fails), for an
  image larger than its texture, a short palette, or a GPU refusal; PcTexDict::load_texture_data still returns the
  PcTexture with image_ = null; replace_face_texture -> massage_face_texture -> begin_edit -> PcTexture::begin_edit
  (pc_texture.cpp:380) reads `texture->width` through null -> access violation.
- Chain B (overlay): the overlay name (peer text, up to the field) -> ingest_skin -> load_by_name -> ingest_file ->
  read_texture_file("data\images\<name>.img.xbx"); a missing file gives a PcTexture with null image_;
  set_face_overlay(it) -> massage -> draw_over -> PcTexture::get_overlay (pc_texture.cpp:880) calls
  `over->get_texture()->get_lock()` -> TextureRef::get_lock reads `texture` through null -> crash.
- Proof: thug2_rtb_check section 2 shows load_texture_memory returns null for both damaged images (the
  precondition); the null reads are by line reading (cannot run in-process without crashing it).
- Impact: crash of every receiver (and the host) from one message. Status: OPEN. Vanilla / THUGPRO: affected (same
  code; the original had the same null paths).
- Side note (Low): the overlay name is a path: "../" strips the images\ prefix (engine_texture.cpp:25-29), so a peer
  makes us open any `data\..\..\<x>.img.xbx` on the game's drive (read only, nothing sent back; ".img.xbx" always
  appended, `data\` always prefixed - no UNC / absolute paths, so no NTLM leak). Also each face loads the overlay
  again as a permanent texture (insert_texture permanent) - a texture per message.

### RT-B-04 - Animation speed (0x41) float: infinite loop in AnimTimeline::next_time (hang) - MEDIUM (proven)
- Attacker: any client (host relays 0x41) or the host.
- Chain: handle_skater_messages kAnimSpeed stores the raw float bits (skate_net_relay.cpp:1088) -> play_event ->
  BlendChannel::set_speed(speed) (anim_channel.cpp:760: the "same speed" test is false for inf / huge) ->
  track speed = speed/60 -> AnimTimeline::next_time (anim_timeline.cpp:110): stepped = ongoing + frame*60*speed
  (1e20 or inf), then `while (time > finish_) time = time - finish_ + outset_;` - subtracting a range of ~1 from
  1e18+ (or inf) changes nothing: the loop never ends. Every cycling / ping-pong / once animation with a non-zero
  range (all but kHold).
- Proof: thug2_rtb_check --hang runs the real next_time with speed 1e20 on a thread: still looping after 3 s.
- Impact: every receiver's game hangs for good. Status: OPEN. Vanilla / THUGPRO: affected (original loop; THUGPRO
  relays 0x41 to the original handler - thugpro_proxy SkateNet.cpp:185 / :225).
- Fix idea: rule-table range for 0x41's float (finite, |speed| <= e.g. 16, as 0x29's own encoding allows), and/or a
  bounded wrap (fmod).

### RT-B-05 - Park map (0x6C) and rails (0x88) accepted by the HOST from any connection - MEDIUM (by reading)
- Attacker: any client of our host (no FCFS / sender / level check; NETIN rated 0x6C "safe" by size only).
- Chain: kServerHandlers registers handle_park_map and handle_rails_data (gamenet_join.cpp:318-319). handle_park_map
  (gamenet_handlers.cpp:290) overwrites the host's packed park (ParkLayout::set_packed_park_bytes, marks it
  "not saved locally"); handle_rails_data (gamenet_game_handlers.cpp:272) replaces and immediately unpacks the
  host's rail editor rails. The host then serves that map / rails to every joiner (handle_request_game_data,
  gamenet_server_handlers.cpp:131-136; gamenet_newplayers.cpp:342) and builds it when the created park loads.
- In the map: piece name indexes -> Ed_Save_Map fetch_part (checked: abort), piece x / z (u8) / y -> cell arrays
  through core::at (park_lists.cpp:204, :384 - checked: abort), build area, shell size, theme, max players - all
  the peer's. So a hostile map is a terminate() of the host and of every joiner that builds it (Medium; in vanilla /
  THUGPRO these writes are unchecked -> memory corruption, High there). The gap names were already bounded.
- Also: a client replacing the host's park / rails in memory is persistent damage if the host then saves the park
  (suspected, not traced through the save menus).
- Status: OPEN. Vanilla: same registrations (the original's table). THUGPRO: not checked.
- Fix idea: the server accepts 0x6C / 0x88 only from the FCFS player, only right before its 0x62 for the created
  park; validate the map (piece indexes, positions inside the build area, counts) once, at receive, for both sides.

### RT-B-06 - Object updates: equal time stamps -> 0/0 in the playback -> NaN / inf skater on every receiver - LOW
(arithmetic proven by reading; consequences suspected)
- Attacker: any client (host relays object updates) or the host.
- Chain: handle_client_object_update accepts a time equal to the previous one (skate_net.cpp:1196: only `<` is
  dropped). With a constant time every history entry has the same stamp; RiderRemoteSync::interpolate
  (nonlocal_playback.cpp:183-187) takes from = newest, to = oldest -> span 0 -> fraction = elapsed/0 = -inf or NaN
  -> slerp and `from + move * fraction` give NaN / inf matrices and positions for that skater on every receiver;
  its velocity too (get_extrapolate's wall probe then runs with NaN ends: the collision grid's truncate/confine
  makes that safe - coll_grid.cpp:422-430).
- Impact: the attacker's own skater (or, via the host, any) shows at NaN; suspected follow-ons: camera / observer
  view of it, the ray-traced scene's instance transforms (TLAS with NaN - driver behaviour unknown), sound
  positions. Status: OPEN. Vanilla / THUGPRO: affected (original arithmetic).
- Fix idea: drop updates whose time isn't strictly newer; guard span <= 0.

### RT-B-07 - Relayed skater messages aren't tied to the sender's skater - LOW (by reading)
- handle_relay (skate_net_relay.cpp:433) relays 0x29 / 0x2A-0x2C / 0x3C-0x3E / 0x41 / 0x76-0x78 / 0x8C as sent; the
  receivers (handle_skater_messages) act on the object id IN the message (relayed_skater). Any client can play
  animations, hide geometry, spin, flip, create / destroy special items on ANY other player's skater on everyone's
  screen - and aim RT-B-02 / RT-B-04 at someone else's skater. Griefing; Status: OPEN; vanilla / THUGPRO affected.
- Fix idea: the host rewrites / checks the object id against skater_of(sender) before relaying.

## Reviewed and found sound (no finding)
- Decompressors (net_expand.cpp): RLE pre-walk and decoder bounded on input and output; LZSS walked for exact size
  first; LZHAM capped; unknown method dropped. Matches NETIN's ASan fuzz.
- Object update bit streams: positions / angles are int16 -> finite floats; state masked to 4 bits; the 0x400
  window has the slack NETIN added. (Only the timing issue RT-B-06.)
- Graffiti 0x97 / 0x98: on PC the texture load is the engine's no-op stub - nothing parsed (skate_net_relay.cpp:724).
- Rails 0x88 content: read_rail_buffer bounds counts / records (rail_editor.cpp:831-874) - only the sender problem
  (RT-B-05).
- 0x29 play anim times / speed: u16 / 4096, finite and <= 16; the wrap loop at most ~1100 rounds.
- Wobble details: picked from a table by bits. Projectile relay: NaN-safe comparison.
- Keyframe search with any time (boned_anim_frame_data_pose.cpp find_keys): bounded.

## Not examined / residual
- The face points (FaceAnchors from the peer: eyes / nose / mouth ints, HSV floats) drive fit_face_texture's image
  edits (get_offset / get_stretch / squash, pc_texture.cpp:777-1150). They use std::span::subspan, which is NOT
  checked in our Release builds (no _MSVC_STL_HARDENING / _CONTAINER_DEBUG_LEVEL): e.g. a nose x past the image with
  a tiny image makes read_rect over-read the edit pixels before copy_into's check stops the game; a write past the
  end through subspan's wrapped size looks possible but was not shown. Suspected Medium-High; worth a harness on the
  same fake Gpu (begin_edit + fit_face_texture) and turning on the STL's hardening for Release.
- Created goals 0x87 contents (left to RT-A: structures by name), scores 0x40 / trick objects 0x3B beyond NETIN's
  rules, the LAN server info 0x10 list growth (NETIN residual), and log injection (no peer text found in our logs
  except names in debug prints - not traced).
- No handler-level session harness (fake roster / skaters / level); the chains above are by line reading plus the
  inner functions run in thug2_rtb_check.

## Check program: thug2_rtb_check (src/tests/rtb_check.cpp, src/tests/CMakeLists.txt)
Each case expects the CURRENT (open) behaviour and prints `OPEN: ...`; it exits 0 while the findings stand, so a fix
turns its case red and the case is then reversed. `--hang` adds RT-B-04 (leaves a looping thread; the program
_Exits).

RESULTS (x64 RelWithDebInfo, out/build/rtb-x64, offline configure, THUG2_GAME_DIR=NONE):
```
OPEN: RT-B-01 face image format 0x80, 3x1: level 12 bytes, 36 bytes written past it (peer bytes 0x41)
OPEN: RT-B-01 face image format 0x2000, 7x3: level 84 bytes, 21420 bytes written past it
OPEN: RT-B-01 face image format 0x80, 4x4 swizzled: level 64 bytes, 192 bytes written past it
OPEN: RT-B-03 a zero / oversized face image gives no texture (null TextureRef to begin_edit)
OPEN: RT-B-02 spin power 2^22: 0.002 s, 2^25: 0.019 s -> INT_MAX: about 1.2 s per spin per draw (3 axes x 6 spins a skater)
rtb check: 8 checks, 0 failed            (--hang adds:)
OPEN: RT-B-04 AnimTimeline::next_time with speed 1e20 still looping after 3 s (hang)
```
RT-B-02 in numbers: ~1.2 s per spin evaluation; six 0x76 messages fill all 18 slots -> ~22 s per draw of that skater.
Other checks: tools/layers, no_nolint, cmake_layers, vulkan_headers tests pass; npm run typecheck / lint clean. Full
`npm test` not run (no TS changed).

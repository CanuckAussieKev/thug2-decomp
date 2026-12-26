#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "editor/level_editor.h"

// NOT ORIGINAL - the level editor's rules for making and sharing levels and for placing (ours, round EDMAKE; see
// level_editor_levels.h and level_editor.h) that need no game, kept apart so the editor's check program
// (src/editor/check/make_checks.cpp) proves them:
//   - edited copies: a level may have several (Save As, Duplicate, New Level); each is a key - the level's own scene
//     checksum for its first copy (the files every earlier build wrote), a fresh one for the rest - and every file of
//     a copy is named by its key;
//   - the share file: one file that carries a whole edited copy (its layout and every file beside it) to another
//     player - parts by kind, so a new kind needs no change of the format;
//   - array and radial duplicates: where each copy goes and how it is turned;
//   - mirroring: a scale that turns the piece inside out, and the strip that draws it the right way round;
//   - edge and face snapping, the grid's height, the held piece's turn and raise;
//   - the play options.
namespace frontend::level_editor::make_rules {

// --- edited copies -------------------------------------------------------------------------------------------------

// A copy's key as its files spell it: 8 hex digits, upper case.
std::string key_text(uint32_t key);
// The key of a new copy of the level with scene `scene`: the first of a run of candidates (an FNV-1a hash of
// "<scene's 8 hex digits> copy <n>", n from 2) that is neither 0, nor the scene itself, nor `taken` (a file of that
// key there, or another level's scene). 0 when the first 9999 are all taken.
uint32_t fresh_copy_key(uint32_t scene, const std::function<bool(uint32_t)>& taken);
// Whether the rest of a file name after "<key>." is the layout's own (the layout, its backup, the autosaves, a file
// kept aside as unreadable, a write under way) - every other file named "<key>.<rest>" is the copy's too (cameras,
// trails, the view, snapshots, the card picture, and whatever a later build keeps beside the layout) and goes with it
// when the copy is copied or shared.
bool layout_own_rest(const std::string& rest);
// A file of copy `from` renamed for copy `to` ("<FROM>.cameras.txt" -> "<TO>.cameras.txt"); none when the file isn't
// one of `from`'s or is the layout's own (layout_own_rest).
std::optional<std::string> sidecar_for(const std::string& file_name, uint32_t from, uint32_t to);
// A name typed for a level: spaces at the ends taken off, runs of spaces made one, control characters dropped, at
// most kNameMost characters (cut at a whole UTF-8 letter). Empty: no name.
constexpr std::size_t kNameMost = 40;
std::string tidy_name(const std::string& typed);
// A name not among `taken` (letter case aside): `name`, else "<name> 2", "<name> 3"... (kept within kNameMost).
std::string free_name(const std::string& name, const std::vector<std::string>& taken);

// The level structure of a load asked for (`asked_load`: its load script's checksum) holds the edited copy's level
// properties when that load brings the copy up: the copy picked (`request`: its load script, kept while it is the
// level loaded) and no network session or career-type mode (`refused`). Decided when the load is asked for, never at
// the pick: the same level picked again may load again (outside CD builds, in a custom park, through a
// chose_same_level_script) or not (then switched in place).
bool props_for_load(uint32_t request, uint32_t asked_load, bool refused);

// (round EDMAKE2) The level card picture's steps, a frame each (level_editor_levels.h take_card_picture): the camera
// put at the bookmark and every overlay hidden (the editor's UI, its lines, the game's HUD - so the game's frame goes
// to the window, not the Scene panel's picture), kCardSettleFrames frames for the picture to settle (the renderer's
// accumulation), the screenshot asked for, kCardHoldFrames more frames kept clean (the shot reads the frame it was
// asked in), the camera put back and the UI shown, then the file waited for (the screenshot's worker writes it) - up to
// kCardWaitFrames frames, then given up.
enum class CardStage : uint8_t { kIdle, kJump, kSettle, kHold, kWaiting };
struct CardShot {
    CardStage stage = CardStage::kIdle;
    int frames = 0;
};
constexpr int kCardSettleFrames = 8;
constexpr int kCardHoldFrames = 3;
constexpr int kCardWaitFrames = 600;
// What this frame does, and the state after it when it goes as asked (a shot that couldn't be asked - the screenshot
// busy - keeps `shot`'s stage: asked again next frame; a file not there yet keeps waiting).
struct CardStep {
    CardShot next;
    bool jump = false;    // (the camera to the bookmark; the selection dropped)
    bool clean = false;   // (overlays hidden this frame)
    bool shoot = false;   // (the screenshot asked for)
    bool restore = false; // (the camera put back)
    bool poll = false;    // (the file looked for)
    bool give_up = false; // (waited too long: no picture)
};
CardStep card_step(CardShot shot);

// --- the share file ------------------------------------------------------------------------------------------------
//
// Text, a line each:
//   thug2-decomp shared level 1              the format and its version (a later version: refused, said)
//   base <load script> <scene>               the level it is a copy of: its load script's name and its scene (8 hex)
//   name <text>                              the copy's name, to the end of the line
//   part <kind> [<name>]                     a part: its kind (one word) and, for some kinds, a name - its lines
//   | <line>                                 follow, each after "| " (any text: no line of a part ends it early)
//   end                                      the part's end
// '#' lines and blank lines between parts are skipped. Kinds this build writes: `layout` (the layout's text), `file
// <rest>` (a file of the copy, "<key>.<rest>" - cameras, trails, view, snapshots, the card's picture as base64),
// `prefab <id>` (a prefab made in that level), `layers` / `parents` (its layers and parents - split_layout), `pack <id> <level> <piece>` (a prop pack it uses: the receiver's content
// tools cut it from its own game - never shipped). A kind this build doesn't know is kept as read and reported
// (a newer editor's): nothing of the format changes for it.
constexpr const char* kShareHeader = "thug2-decomp shared level";
constexpr int kShareVersion = 1;
constexpr const char* kShareExtension = ".thug2level";
struct SharePart {
    std::string kind;
    std::string name; // (the rest of the part line after the kind; "" none)
    std::vector<std::string> lines;
};
struct Share {
    int version = kShareVersion;
    std::string base_load; // "Load_BO"
    uint32_t base_scene = 0;
    std::string name;
    std::vector<SharePart> parts;
};
std::string share_text(const Share& share);
// False: not a share file, or a part not ended, or a later version (`line`: the line at fault, 0 none; `why` says).
bool read_share(const std::string& text, Share* share, int* line, std::string* why);
// A file name for a level's name: its letters and digits (others '_'), at most 40, ".thug2level" after; "level" when
// nothing is left.
std::string share_file_name(const std::string& name);
// Bytes as base64 (RFC 4648, no line breaks) and back (false: not base64).
std::string to_base64(std::span<const uint8_t> bytes);
bool from_base64(const std::string& text, std::vector<uint8_t>* bytes);
// (EDSETS2) Layers and parenting travel as parts of their own - `layers` (the layout's `layer` lines) and `parents`
// (its `parent` lines) - not inside the layout part: the layout's lines split into the three (the other lines in their
// order), and put back together on import (the layout's lines, then the layers', then the parents' - as a save writes
// them). A layers / parents part's line that isn't one of its kind is left out.
struct LayoutParts {
    std::vector<std::string> layout;
    std::vector<std::string> layers;
    std::vector<std::string> parents;
};
LayoutParts split_layout(const std::vector<std::string>& lines);
std::vector<std::string> join_layout(const LayoutParts& parts);
// A pack's id as the content tools name it ("pp_<level>_<piece>", level_editor_props.h) from its level and piece.
std::string pack_id(const std::string& level, const std::string& piece);

// --- array and radial duplicates ----------------------------------------------------------------------------------

// Where copy i (1..count) goes from the source at `pos` (turned `turn` radians about up from the source, positive +z
// towards +x as turn_about_up): an array - `offset` again each copy; a radial - round the vertical line through
// `centre`, `total_degrees` shared out (a whole turn: count + 1 places round it, the source one of them; less: count
// steps from the source to the end).
struct CopyPlace {
    V3 pos{};
    float turn = 0.0F;
};
constexpr int kMostCopies = 64;
std::vector<CopyPlace> array_places(V3 pos, V3 offset, int count);
std::vector<CopyPlace> radial_places(V3 pos, V3 centre, int count, float total_degrees);
// The repeat step that puts a copy of a source at `pos` at `place` (the duplicate's repeat_target turns its offset by
// the turn: the offset is given unturned).
V3 unturned_offset(V3 pos, const CopyPlace& place);

// --- mirroring ---------------------------------------------------------------------------------------------------

// A place reflected across the vertical plane through `middle` facing `axis` (0 X, 2 Z), and a heading (radians, as
// the editor's: 0 along +z, positive towards +x - turn_about_up) mirrored with it, in -pi..pi.
V3 mirror_place(V3 pos, V3 middle, int axis);
float mirror_heading(float heading, int axis);

// A scale turns a piece inside out when an odd number of its axes are negative: its faces then wind the other way.
bool turns_inside_out(V3 scale);
// A scale mirrored along one of the piece's axes (0 x, 1 y, 2 z): that axis's sign turned over.
V3 mirrored(V3 scale, int axis);
// A triangle strip drawn the other way round: its first index once more at its front (a degenerate triangle - every
// triangle after it then winds the other way). An empty strip stays empty.
std::vector<uint16_t> flipped_strip(std::span<const uint16_t> strip);
// A collision face's corners in the other order (its normal then points the other way): corners 1 and 2 swapped.
void flip_face_corners(std::span<uint32_t, 3> corners);
// (round EDMAKE2 - the true mirror) The shortest strip that draws `strip`'s triangles the other way round, so that it
// fits the mesh's own index buffer where it can: an odd strip reversed (as long); an even one that starts or ends with
// a degenerate triangle losing it (one index fewer); else flipped_strip (one more). Rewound again it draws as `strip`.
std::vector<uint16_t> rewound_strip(std::span<const uint16_t> strip);
// A triangle list wound the other way: each triangle's second and third index swapped (a trailing part left).
void rewind_list(std::span<uint16_t> list);
// A turn mirrored: the reflection F across the plane facing the world's `axis` (0 x, 1 y, 2 z) after `turn`, with the
// piece's own x axis turned over to keep it a turn - F R = R' D, D = diag(-1, 1, 1): R' = F R D (each column's `axis`
// component negated, then the first column). A piece mirrored is then turned by R', its scale's x negated
// (mirrored(scale, 0)) and its place reflected (mirror_place): exactly the reflection of the piece, any turn or tilt.
Orientation mirror_turn(const Orientation& turn, int axis);

// --- placing and snapping ---------------------------------------------------------------------------------------

// The nearest point to `point` on the segment a - b, and on a triangle's three edges.
V3 nearest_on_segment(V3 a, V3 b, V3 point);
V3 nearest_on_edges(std::span<const V3, 3> triangle, V3 point);
// Face snapping: the selection (at `pos`, its box's corners `corners`) moved so that its box's face toward a surface
// (the plane through `point` with unit `normal`) lies on it, over the point: the selection's place on the line through
// the point along the normal, as far out as its corners reach behind its place.
V3 flush_on_face(V3 pos, std::span<const V3> corners, V3 point, V3 normal);
// The ground grid's lines for the Grid Size (the toolbar's: 1 - 100): every `grid` units (none set: 100), over a square
// of kGridLines lines each way round its centre (at most kGridRadiusMost units out) - the grid shown is the grid
// snapped to.
constexpr float kGridLines = 30.0F;
constexpr float kGridRadiusMost = 3000.0F;
struct GridView {
    float spacing = 0.0F;
    float radius = 0.0F;
};
GridView grid_view(float grid);
// A turn about the vertical line through `at` by `radians` (as turn_about_up), as a matrix in the renderer's row-vector
// order (level_editor_ghost.h's Matrix: rows where x, y, z go, the fourth the move) - the held piece's ghost turned.
std::array<float, 16> turn_matrix_about(V3 at, float radians);
// A height on the grid that starts at `base` (the grid's height) with steps of `grid` (0: `y` as it is).
float snap_height(float y, float base, float grid);
// Where a ray meets the grid's plane at height `y` (false: parallel, or behind the start).
bool on_grid_plane(Ray ray, float y, V3* point);
// The held piece (the Content Browser's drag - park-editor placing): its quarter turns (R) and its raise (the wheel,
// a grid step a notch; never below the surface it is held over).
struct Held {
    int quarters = 0;
    float raise = 0.0F;
};
void turn_held(Held* held, int quarters);
void raise_held(Held* held, float notches, float grid);
// The held piece's spot: the point under the cursor on the grid (x / z on the grid's lines when snapping), raised.
V3 held_spot(V3 point, const Held& held, float grid, bool snapped);

// --- play options ---------------------------------------------------------------------------------------------------

// How Play from Here plays: the stats (-1 as the skater has them, else every stat at 1..10 - the game's own stat
// override, SetStatOverride, where 0 means none). Kept in the ini's [editor] as play_stats=.
struct PlayOptions {
    int stats = -1;
};
constexpr int kMostStat = 10;
PlayOptions confined(const PlayOptions& options);

// --- Play's two players and skater (round EDMAKE3) ------------------------------------------------------------------

// Why the editor doesn't open with `players` skaters in the game mode (its initial_players): two players on one screen
// play the level - the editor opens again once Play's two players are over (nullptr: it may open).
const char* editor_players_refusal(int players);

// Play > Two Players, step by step (the editor mode's shell, once a frame): the level loaded in the game's two-player
// mode (change_gamemode_freeskate_2p - read_in_load with two players), played, then left as the game's QUIT leaves a
// level (level_select_change_level_quit to the main menu: the session made one player again) and the editor opened
// there again on the same copy, one player.
struct TwoPlayerNow {
    bool level_up = false;   // a level and its skater up
    bool split = false;      // the game mode's two players (and a level up)
    bool loaded = false;     // (round EDMAKE4) a level loaded since the two players were asked for
    bool menu_up = false;    // the front end's menu up, no level
    bool seen_split = false; // the two-player level came up since it was asked for
    bool back_asked = false; // Stop Playing, the play key
    bool quit_sent = false;  // the quit to the main menu asked for
    int frames = 0;          // since the two players were asked for
};
enum class TwoPlayerStep : uint8_t {
    kWait,
    kSendQuit,   // ask the game's quit to the main menu (once)
    kOpenEditor, // back at the main menu after the two players: open the level in the editor, one player
    kGiveUp,     // the two-player level never came up
};
constexpr int kTwoPlayerMostFrames = 60 * 120; // (as the shell's level opening: two minutes)
TwoPlayerStep two_player_step(const TwoPlayerNow& now);
// (round EDMAKE4) An automation command's name argument: `words` from `first` on, one space between (the channel's
// timeout taken off already) - "fe editor newlevel My Lot 900" makes "My Lot".
std::string words_from(const std::vector<std::string>& words, std::size_t first);
// (round EDMAKE4) Whether the two-player level is up now: two players in the mode, a level up and loaded since they
// were asked for - the mode turns two-player before its level loads, the editor's level still up then.
bool two_players_seen(const TwoPlayerNow& now);

// The skaters Play > Skater offers: master_skater_list's entries the select-skater menu shows - not not_in_frontend, a
// secret one (is_secret) only once its unlock_flag is set (select_skater_menu_add_hmenu_items).
struct SkaterEntry {
    bool not_in_frontend = false;
    bool secret = false;
    bool unlocked = false;
};
bool skater_offered(const SkaterEntry& entry);
// Why a skater can't be chosen now (nullptr: it can - load_pro_skater, as the pause menu's skater select runs it in a
// level): no level or skater; a skater not in a session (between games: commands::skater_takes_profile); two players.
const char* skater_choice_refusal(bool in_level, bool takes_profile, int players);

// --- an edited copy in a LAN session (round EDMAKE3) ----------------------------------------------------------------

// A layout's play hash: what decides whether two machines have the same copy, whatever each calls it. FNV-1a over its
// lines (line ends and trailing spaces left out, so CR LF and LF agree), the `level` record's level-card fields (name=
// author= desc= loading= music= - a copy's name changes on import, the card plays no part) left out of that line.
uint32_t play_hash(std::string_view layout_text);
// Whether an edited copy may be picked / put in place now. A network session: LAN only (never online), and in it only
// the copy the session agreed on (the host's pick, a client's copy whose play hash is the host's) - in any of the
// session's network modes; otherwise the mode's own refusal (mode_refusal).
struct CopyAsk {
    bool network = false;            // a network session (layout::network_active)
    bool lan = false;                // a LAN one (not online)
    bool agreed = false;             // the session's copy is this level's
    const char* mode_refused = nullptr; // the game mode's refusal (layout::mode_refusal; nullptr: none)
    bool net_mode = false;           // the mode is a network one (is_net)
};
const char* copy_refusal(const CopyAsk& ask);
// A client's answer to the host's copy (its play hash): one of its own copies of that level with that hash (the
// first; its index in `local`), else missing (no copy of the level at all) or different (copies, none the host's).
enum class CopyMatch : uint8_t { kHave, kMissing, kDifferent };
struct CopyAnswer {
    CopyMatch match = CopyMatch::kMissing;
    int index = -1;
};
CopyAnswer match_copy(uint32_t hash, std::span<const uint32_t> local_hashes);

// --- a run played back ----------------------------------------------------------------------------------------------

// A run's path point (level_editor_playtest.h's Sample: `jump` - reached by a jump, no line to it).
struct PathPoint {
    V3 pos;
    bool jump = false;
};
// Where a run played back is `fraction` (0..1) of the way along its path - by distance, a jump taking none.
V3 along_path(const std::vector<PathPoint>& points, float fraction);

// --- a layout put in place ----------------------------------------------------------------------------------------

// (round EDPROOF5) The kinds of a layout's records that make objects or name one as their source, in the order a
// layout puts them in place (level_editor_layout.cpp get_apply). An object copy names its source: an object of the
// level, or a new thing from the Game Library (level_editor_library.h) - so the new things are made before the copies
// are; else a copy of one finds no source and isn't made (a reopened level lost its copies of new things).
enum class ObjectRecords : uint8_t { kLevelObjects, kNewThings, kObjectCopies };
std::span<const ObjectRecords> object_records_order();
// The kinds whose objects a kind's records may name as their source (none: its records name no other object).
std::span<const ObjectRecords> sources_of(ObjectRecords kind);
// Whether every kind of `order` comes after each kind its records may name as their source.
bool sources_first(std::span<const ObjectRecords> order);

} // namespace frontend::level_editor::make_rules

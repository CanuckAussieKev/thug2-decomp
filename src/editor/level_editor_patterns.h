#pragma once

#include <string>
#include <vector>

#include "editor/level_editor.h"

namespace frontend::level_editor::ux3 {
struct Fonts;
}

// NOT ORIGINAL - the level editor's pattern duplicates (ours, round EDMAKE - the audit's F10): rows, rings and
// mirrored halves of a park from one selection.
//   - Array (Edit > Array...): `count` copies of the selection, each `offset` further on (Blender's Array, 3ds Max's
//     Array) - made as Ctrl+D makes its copies (objects, scenery pieces, an added node), one undo step "Array", the
//     copies selected.
//   - Radial (Edit > Radial...): `count` copies round the vertical line through a centre (the cursor's point when the
//     window opens), over `degrees` (360: evenly round, the source one of them), each turned as far as it went round.
//   - Mirror (Edit > Mirror X / Mirror Z): the selection's copy mirrored across the vertical plane through its middle
//     (Mirror X: the plane facing X, so X turns over) - each piece's place reflected and its heading turned to its
//     mirror image (a piece facing 30 degrees left of the plane faces 30 degrees right), as a symmetric park's other half
//     is laid out. (Round EDMAKE2: a true mirror image.) Scenery copies are reflected themselves: each a negative
//     scale along its own X with the turn mirrored (make_rules::mirror_turn - a proper turn, so the copy's matrix is
//     a reflection), its mesh's strips and lists wound the other way (make_rules::rewound_strip / rewind_list - the
//     index buffer grown when a strip needs an index more) and its collision reflected with every face's corners
//     swapped (level_editor_scale.h), so it draws its front faces and its collision faces out. A piece that can't be
//     (a mesh shared with other copies, not 16-bit strips or lists, collision without faces) and the objects (one
//     model shared by every instance) are laid out mirrored as before: place reflected, heading turned.
// Done in the editor's next Update (the window and menu ask; tick runs it).
namespace frontend::level_editor::patterns {

// (the mirrored places and headings: make_rules::mirror_place / mirror_heading)

// Once a frame from the editor's Update: what was asked done.
void tick();
// The Edit menu's items; the window (from the shell's dialogs).
void menu_items();
void window(const ux3::Fonts& fonts);
// The automation channel's `fe editor pattern array <count> <dx> <dy> <dz> | radial <count> <degrees> <cx> <cz> |
// mirror x|z`: done now (the editor running). "ok ..." or "error: ...".
std::string automation(const std::vector<std::string>& words);

} // namespace frontend::level_editor::patterns

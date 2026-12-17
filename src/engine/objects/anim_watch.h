#pragma once

namespace objects {
class AnimBlenderComponent;
} // namespace objects

// NOT ORIGINAL - [debug] anim_watch=1 (default 0): animations that went missing, seen while the game runs. Logs an
// "anim-watch:" line, once per object, animation and cause, for
// - an object that slides: it moves along in the world while the animation it plays stands still (a person on a path
//   whose walk was lost);
// - an object standing in its set's Default, the skeleton's bind pose (a person in a T-pose). A still prop on such a
//   skeleton, with no animation in the source game either, is listed too: its set says which.
// The player's skater is left out: it holds its poses in the air. The data's own check is the level converters'
// anim_audit; this one sees what only happens at run time (a set not loaded yet, a script that never started).
namespace objects::anim_watch {

// `blender`, each frame it is updated.
void observe(AnimBlenderComponent& blender);

} // namespace objects::anim_watch

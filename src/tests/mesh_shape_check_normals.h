#pragma once

#include <filesystem>
#include <span>

// NOT ORIGINAL - (round RAMP1) thug2_mesh_shape_check's part for the shading normals of meshes without normals (engine/gfx/
// shade_normals.h): shapes whose answer is known, and `--normals <a level's folder>...` - the audit over the levels' own
// scene files (offline; nothing written).
namespace tests {

// The shapes; the number of checks that failed.
int check_shade_normals();
// The audit of each level folder (its <name>.scn.xbx), then the total. False: one couldn't be read. `most_gap`: the
// curves' bound to try (0: the rule's own).
bool audit_shade_normals(std::span<const std::filesystem::path> folders, float most_gap);

} // namespace tests

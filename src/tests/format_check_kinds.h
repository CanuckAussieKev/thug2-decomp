#pragma once

// NOT ORIGINAL - thug2_format_check's checks of the material-kinds files (formats/material_kind_format.h;
// format_check_kinds.cpp).
namespace format_check_kinds {

// The content hash against FNV-1a's published values, a file written and read back, the same bytes the TypeScript
// writer makes (tools/material_kinds/kinds_file.test.ts holds the same sample), broken files refused. Returns the
// failures.
int run();

} // namespace format_check_kinds

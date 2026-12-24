# The level editor's check program (src/editor/checks): thug2_editor_checks.exe, the editor's rules that need no game
# (src/editor/level_editor_rules.cpp - built in here as well as in the plugin) checked offline. No layer of the game
# (tools/layers.json editor_checks): it links nothing, so it moves with the editor when the editor gets a repository of
# its own.
add_executable(thug2_editor_checks editor_checks.cpp "${PROJECT_SOURCE_DIR}/src/editor/level_editor_rules.cpp")
target_include_directories(thug2_editor_checks PRIVATE "${PROJECT_SOURCE_DIR}/src")

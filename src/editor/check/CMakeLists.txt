# NOT ORIGINAL - thug2_editor_check.exe (src/editor/check): the level editor's rules that need no game
# (editor/level_editor_rules.h, the chains' graph rules) checked on their own - scale about the centre, chain loops
# and links, fresh names, thumbnails, Content Browser drops, mesh signatures, names, the clipboard's anchor, turns as
# axis and angle, gap ends, the undo history and the view kept between sessions, and the shell's (ui_checks.cpp: the
# Log's lines, a long list's "more" line, the string table, the import's progress figure; make_checks.cpp: copies, the share file, arrays, mirroring, snapping; content_checks.cpp: shared collision in parts, surfaces, new things). A program of its own (tools/layers.json editor_check): it compiles the editor's pure
# sources and the few base ones they use, and links nothing of the game.
add_executable(thug2_editor_check
    editor_check.cpp
    work_checks.cpp
    ui_checks.cpp
    make_checks.cpp
    script_checks.cpp
    script_text_checks.cpp
    typing_checks.cpp
    q_checks.cpp
    content_checks.cpp
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_work_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_layer_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_set_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_ui_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_chain_graph.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_geometry.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_make_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_script_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_script_text.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_script_editor.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_script_assist.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_node_script_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/editor/level_editor_content_rules.cpp"
    "${PROJECT_SOURCE_DIR}/src/base/core/checksums.cpp"
    "${PROJECT_SOURCE_DIR}/src/base/core/checked_index.cpp"
    "${PROJECT_SOURCE_DIR}/src/base/core/format.cpp"
)
target_link_libraries(thug2_editor_check PRIVATE thug2_options imgui_text_edit_check) # (C++20, GSL, the warnings; src on the include path)
# (round EDTYPING) the Script panel's typing (typing_checks.cpp) driven headless through the panel's own widget code
# (Dear ImGui and the text widget compiled for this program: imgui_text_edit_check, the root CMakeLists.txt); its
# corpus beside this file, read when the program runs.
target_compile_definitions(thug2_editor_check PRIVATE "THUG2_EDITOR_CHECK_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\"")

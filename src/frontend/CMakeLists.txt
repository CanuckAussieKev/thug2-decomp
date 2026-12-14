# The new front end (src/frontend): the game's own menus restyled, drawn with Dear ImGui, and the mouse control of
# the menus - an extension the app registers (ext::Extension). It includes the game and below - the headers
# tools/layers.json's "api" lists for it (tools/layers.ts checks it) - and never the editor or the dev tools.
add_library(thug2_frontend STATIC
    mouse_menus.cpp
    new_frontend.cpp
    new_frontend_automation.cpp
    new_frontend_input.cpp
    new_frontend_widgets.cpp
    new_frontend_data.cpp
    new_frontend_extension.cpp
    new_frontend_draw.cpp
    new_frontend_draw_menus.cpp
    new_frontend_draw_panels.cpp
    new_frontend_draw_levels.cpp
    new_frontend_draw_parts.cpp
    new_frontend_draw_shapes.cpp
    new_frontend_draw_surfaces.cpp
    new_frontend_style.cpp
    new_frontend_skater.cpp
    new_frontend_draw_text.cpp
    new_frontend_draw_goals.cpp
    new_frontend_game.cpp
    new_frontend_mirror.cpp
    new_frontend_model.cpp
    new_frontend_options.cpp
)
target_link_libraries(thug2_frontend PUBLIC thug2_game PRIVATE imgui)

# The checks (src/tests): offline programs that compare the project's own formats, parsing, formatting and maths
# with references. Each links only the libraries it checks, and none ever waits on an error dialog (no_error_dialogs.h).
# Each is built when the libraries it links are (on x64 only the x64-ready ones: THUG2_X64_READY in the root).
# NOT ORIGINAL - thug2_format_check.exe: offline checks of the file, save and network format readers / writers
# (src/tests/format_check.cpp; give it save files or folders: `thug2_format_check <game>/Save`).
if(TARGET thug2_wire)
    add_executable(thug2_format_check
        format_check.cpp
        format_check_net.cpp
        format_check_files.cpp
        format_check_demo.cpp
        format_check_surface.cpp
        format_check_gate.cpp
        format_check_outbound.cpp
        format_check_text.cpp)
    target_link_libraries(thug2_format_check PRIVATE thug2_wire)
endif()

# NOT ORIGINAL - thug2_netin_check.exe: the received network messages' checks fuzzed offline - every message id through
# the rules the game checks them with (wire/inbound_rules.h), the decompressors (engine/net/net_expand.cpp, built in
# here: they use no heap or connection) and the structure checker; no sockets (src/tests/netin_check.cpp). Under
# AddressSanitizer: configure a build of its own with /fsanitize=address in CMAKE_C_FLAGS / CMAKE_CXX_FLAGS (MSVC x64,
# not Debug: /RTC can't go with it) and build just this target.
if(TARGET thug2_wire AND TARGET lzham)
    add_executable(thug2_netin_check netin_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/net/net_expand.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/net/net_lzham.cpp")
    target_link_libraries(thug2_netin_check PRIVATE thug2_wire lzham)
endif()

# NOT ORIGINAL - thug2_video_check.exe: a video the game wrote (a demo saved as a video, -encode-video) read back with
# the game's own FFmpeg DLLs - codec, size, frame rate, frame count - and frames saved as PNG (src/tests/video_check.cpp).
if(TARGET thug2_platform)
    add_executable(thug2_video_check video_check.cpp "${PROJECT_SOURCE_DIR}/src/media_ffmpeg/ffmpeg_api.cpp"
                                     "${PROJECT_SOURCE_DIR}/src/media_ffmpeg/ffmpeg_video_read.cpp")
    target_link_libraries(thug2_video_check PRIVATE thug2_platform ffmpeg_headers)
    if(THUG2_FFMPEG_DLLS)
        add_custom_command(TARGET thug2_video_check POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${THUG2_FFMPEG_DLLS} "$<TARGET_FILE_DIR:thug2_video_check>")
    endif()
endif()

# NOT ORIGINAL - thug2_maths_check.exe: the plain C++ that replaced the x87 inline assembly compared with that
# assembly over many inputs, and maths::matrix_multiply with D3DX's matrix product (src/tests/maths_check.cpp; the
# reference half needs MSVC for 32-bit x86); with --write-corpus / --compare-corpus the corpus of the 32-bit build's
# results that the 64-bit build compares with (maths_corpus.h).
if(TARGET thug2_base)
    add_executable(thug2_maths_check maths_check.cpp maths_check_d3dx.cpp maths_corpus.cpp maths_corpus_cases.cpp)
    # (d3dx9: D3DX9's own maths, the reference for maths::matrix_multiply and base/maths/view_transforms.h; its DLL
    # next to the check)
    target_link_libraries(thug2_maths_check PRIVATE thug2_base d3dx9)
    add_custom_command(TARGET thug2_maths_check POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${THUG2_D3DX9_NATIVE}/release/bin/${THUG2_ARCH}/D3DX9_43.dll" "$<TARGET_FILE_DIR:thug2_maths_check>/d3dx9_43.dll")
endif()

# NOT ORIGINAL - thug2_parse_check.exe: the number parsing that replaced atoi / atol / atof (base/core/
# parse_number.h) compared with the C runtime's over many texts (src/tests/parse_check.cpp).
if(TARGET thug2_base)
    add_executable(thug2_parse_check parse_check.cpp)
    target_link_libraries(thug2_parse_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_printf_check.exe: the printf-style formatting without C varargs (base/core/format.h) compared
# with the C runtime's snprintf over every conversion, flag, width, precision and edge value (src/tests/printf_check.cpp).
if(TARGET thug2_base)
    add_executable(thug2_printf_check printf_check.cpp)
    target_link_libraries(thug2_printf_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_rt_scene_check.exe: ray tracing's pure helpers (engine/gfx/rt_checks.h: a Direct3D matrix as an
# instance's rows, strips as lists, the contract check's geometry and flag tests; the baked sun's fit, engine/gfx/rt_sun)
# checked (src/tests/rt_scene_check.cpp).
if(TARGET thug2_base)
    add_executable(thug2_rt_scene_check rt_scene_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_sun.cpp"
                   "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_surface_class.cpp"
                   "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_world_paint.cpp")
    target_link_libraries(thug2_rt_scene_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_daylight_check.exe: the time of day's maths (engine/gfx/rt_daylight.h: the sun's path, each
# level's own day, the light at a time, the original's states blended, the settings' text) checked
# (src/tests/daylight_check.cpp; pure: no game, no device).
if(TARGET thug2_base)
    add_executable(thug2_daylight_check daylight_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_daylight.cpp"
                                        "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_sun.cpp"
                                        "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_sky.cpp"
                                        "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_clouds.cpp")
    target_link_libraries(thug2_daylight_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_board_wipe_check.exe: the board wipes' pictures (platform/board_wipe_scene.h) at every stage and
# shape of window; --pictures writes stills, --times a frame's cost, --played the wipes over a window of its own
# (src/tests/board_wipe_check.cpp; no game, no device).
if(TARGET thug2_platform)
    add_executable(thug2_board_wipe_check board_wipe_check.cpp)
    target_link_libraries(thug2_board_wipe_check PRIVATE thug2_platform)
endif()

# NOT ORIGINAL - thug2_light_file_check.exe: a level's light file (engine/gfx/light_file.h, round LD1) - written and
# read back, the files it refuses, a light's luminance and radiance (a drafted v34 lamp's against the relit data's),
# triangles by their centroids, the light cards' hide / show (src/tests/light_file_check.cpp; pure: no game, no device).
if(TARGET thug2_base)
    add_executable(thug2_light_file_check light_file_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/light_file.cpp"
                                          "${PROJECT_SOURCE_DIR}/src/engine/gfx/draft/lamp_fixtures.cpp")
    target_link_libraries(thug2_light_file_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_brdf_check.exe: round M's light model and material table (engine/gfx/rt_brdf.h,
# rt_material_table.h) - Fresnel, the white furnace at every roughness, the kinds' values against their sources
# (src/tests/brdf_check.cpp; pure: no game, no device).
if(TARGET thug2_base)
    add_executable(thug2_brdf_check brdf_check.cpp)
    target_link_libraries(thug2_brdf_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_air_check.exe: round W's air transport and the one wind (engine/gfx/air_volume.h, wind.h) - a
# closed box still inside, a room's draught falling from its door, glass blocking air, screens passing it, the log
# profile, the cost of a level-sized volume (src/tests/air_check.cpp; pure: no game, no device).
if(TARGET thug2_base)
    add_executable(thug2_air_check air_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/air_volume.cpp"
                                   "${PROJECT_SOURCE_DIR}/src/engine/gfx/rt_sky.cpp")
    target_link_libraries(thug2_air_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_viewer_check.exe: the demo viewer's camera path (devtools/demo_camera_path.h: the keys' interpolation,
# continuity, the yaw's wrap, the sidecar written and read back) and the split comparison's projection crop
# (engine/gfx/rt_scene.h crop_clip_space) and a replay's skater lent and given back (devtools/skater_loan.h) checked
# (src/tests/viewer_check.cpp).
if(TARGET thug2_base)
    add_executable(thug2_viewer_check viewer_check.cpp "${PROJECT_SOURCE_DIR}/src/devtools/demo_camera_path.cpp")
    target_link_libraries(thug2_viewer_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_tess_check.exe: the smoothed curves' tessellation (engine/gfx/smooth_tess.h) on a faceted
# cylinder, a rail and a quarter pipe against their analytic surfaces - no cracks, the cap, displacement; smoothing
# (rt_tess_smooth: prisms rounded, hard edges kept); the water's grid (engine/gfx/water_tess.h) on flat quads; the
# shading normals of meshes without normals (engine/gfx/shade_normals.h; `--normals <folder>...`: their audit); with
# `--level <folder>...` a level's own meshes measured against its collision, offline (src/tests/tess_check.cpp).
if(TARGET thug2_base)
    add_executable(thug2_tess_check tess_check.cpp tess_check_normals.cpp
                                    "${PROJECT_SOURCE_DIR}/src/engine/gfx/smooth_tess.cpp"
                                    "${PROJECT_SOURCE_DIR}/src/engine/gfx/shade_normals.cpp"
                                    "${PROJECT_SOURCE_DIR}/src/engine/gfx/water_tess.cpp"
                                    "${PROJECT_SOURCE_DIR}/src/engine/gfx/texture_mapping.cpp")
    target_link_libraries(thug2_tess_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_relief_check.exe: building relief (engine/gfx/facade_relief.h) on walls whose result is known - a
# window in, its sill and frame out, the surface closed, the outline where it was; seams, corners, what stays flat; and
# the facade-structure file (formats/relief_format.h) against the tool's writer (src/tests/relief_check.cpp; pure).
if(TARGET thug2_base AND TARGET thug2_formats)
    add_executable(thug2_relief_check relief_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/facade_relief.cpp"
                                      "${PROJECT_SOURCE_DIR}/src/engine/gfx/smooth_tess.cpp")
    target_link_libraries(thug2_relief_check PRIVATE thug2_base thug2_formats)
endif()

# NOT ORIGINAL - thug2_scatter_check.exe: the decals' and clutter's placement rules (engine/gfx/scatter.h) on made-up
# collision - the "covered" rule: a low roof covers, a tall canopy, a scrap of scenery a unit up or a thin branch's side
# don't; with `--level <folder>...` a level's own collision read offline and the decals / clutter counted
# (src/tests/scatter_check.cpp; pure: no game, no device).
if(TARGET thug2_base)
    add_executable(thug2_scatter_check scatter_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/scatter.cpp"
                                       "${PROJECT_SOURCE_DIR}/src/engine/gfx/air_volume.cpp"
                                       "${PROJECT_SOURCE_DIR}/src/engine/gfx/scatter_art.cpp"
                                       "${PROJECT_SOURCE_DIR}/src/engine/gfx/scatter_rays.cpp")
    target_link_libraries(thug2_scatter_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_sky_parts_check.exe: the rule that tells a sky scene's meshes apart (engine/gfx/sky_parts.h) -
# glows, painted domes, clouds, and the scenery standing in front of the sky - on made-up meshes
# (src/tests/sky_parts_check.cpp; pure: no game, no device).
if(TARGET thug2_base)
    add_executable(thug2_sky_parts_check sky_parts_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/sky_parts.cpp")
    target_link_libraries(thug2_sky_parts_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_fisheye_check.exe: the fisheye lens' maths (engine/gfx/fisheye_lens.h) - the lens family, the
# game camera's widening and projection, the chain from the widened camera through the lens pass's mapping
# (src/tests/fisheye_check.cpp; pure: no game, no device).
if(TARGET thug2_base)
    add_executable(thug2_fisheye_check fisheye_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/gfx/fisheye_lens.cpp")
    target_link_libraries(thug2_fisheye_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_options_check.exe: the settings model (engine/config/settings_model.h) and the Options screen
# over it - the model's checks, README's settings tables against it, every rule (needs, capabilities, choices, forces,
# conflicts) on several machines, each choice written to an ini text and read back, the graphics presets
# (src/tests/options_check.cpp; the model, its resolver and frontend/new_frontend_options.cpp are pure: no game).
if(TARGET thug2_base)
    add_executable(thug2_options_check options_check.cpp
        "${PROJECT_SOURCE_DIR}/src/frontend/new_frontend_options.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/config/settings_model.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/config/settings_resolve.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/config/ini_text.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/config/settings_values.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/config/settings_recommend.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/config/settings_levels.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/config/settings_look.cpp")
    target_link_libraries(thug2_options_check PRIVATE thug2_base)
    target_compile_definitions(thug2_options_check PRIVATE THUG2_README="${PROJECT_SOURCE_DIR}/README.md")
endif()

# NOT ORIGINAL - thug2_career_rewards_check.exe: a ported career's reward record - rewards on a goal's first win only,
# none after Reset Level Goals; competitions' medals kept; older career files (src/tests/career_rewards_check.cpp;
# game/skate/career_rewards.cpp is pure).
if(TARGET thug2_base)
    add_executable(thug2_career_rewards_check career_rewards_check.cpp
        "${PROJECT_SOURCE_DIR}/src/game/skate/career_rewards.cpp")
    target_link_libraries(thug2_career_rewards_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL (round EDSETS2) - thug2_goal_mode_check.exe: which goals the goal manager takes in each game mode - none
# in free skate of a level as shipped, the level editor's in free skate of its edited copy (src/tests/goal_mode_check.cpp;
# game/goals/goal_mode_rules.h is pure).
if(TARGET thug2_base)
    add_executable(thug2_goal_mode_check goal_mode_check.cpp)
    target_link_libraries(thug2_goal_mode_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_frame_pacing_check.exe: [Graphics] max_fps's maths without the game - transforms blended between
# two ticks as rotations, the ends exact, jumps (teleports, camera cuts) found; the render-only frames' schedule
# (src/tests/frame_pacing_check.cpp; base/maths/transform_blend.cpp, engine/sys/frame_pacing.cpp are pure).
if(TARGET thug2_base)
    add_executable(thug2_frame_pacing_check frame_pacing_check.cpp "${PROJECT_SOURCE_DIR}/src/engine/sys/frame_pacing.cpp")
    target_link_libraries(thug2_frame_pacing_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_sim_check.exe: the parts of the simulation's exactness proof that need no game - the skater's
# online update sent on the original's frames (src/tests/sim_check.cpp; engine/net/net_cadence.h is pure) and the loading
# screen's hold over a level's first frames (engine/gfx/level_cover.h holds, constexpr). The demos'
# part: tools/game/sim_check.ts.
if(TARGET thug2_base)
    add_executable(thug2_sim_check sim_check.cpp)
    target_link_libraries(thug2_sim_check PRIVATE thug2_base)
endif()

# NOT ORIGINAL - thug2_automation_file_check.exe: the automation channel's command file read while it is appended to and
# rewritten - simulated files and a real one written by another thread (src/tests/automation_file_check.cpp;
# devtools/command_file.cpp reads through the game's file seam: the Win32 disk installed).
if(TARGET thug2_fs_win32)
    add_executable(thug2_automation_file_check automation_file_check.cpp
        "${PROJECT_SOURCE_DIR}/src/devtools/command_file.cpp")
    target_link_libraries(thug2_automation_file_check PRIVATE thug2_fs_win32)
endif()

# NOT ORIGINAL - thug2_boot_files_check.exe: the start-up's files read ahead (engine/file/boot_files.h) answer every
# question as the disk itself does, also after a file was written, moved or removed (src/tests/boot_files_check.cpp).
if(TARGET thug2_fs_win32)
    add_executable(thug2_boot_files_check boot_files_check.cpp)
    target_link_libraries(thug2_boot_files_check PRIVATE thug2_fs_win32)
endif()

# NOT ORIGINAL - thug2_whole_write_check.exe: fs::write_whole (engine/file/disk_files.h - the level editor's layouts,
# snapshots, prefabs and bookmarks) against the Win32 disk with each of its steps made to fail in turn: the file is
# always whole, the old one or the new one, and one previous generation is kept (src/tests/whole_write_check.cpp).
if(TARGET thug2_fs_win32)
    add_executable(thug2_whole_write_check whole_write_check.cpp)
    target_link_libraries(thug2_whole_write_check PRIVATE thug2_fs_win32)
endif()

# NOT ORIGINAL - thug2_language_copy_check.exe: a data file's copy in the game's language (<name>.fr / .de beside it -
# engine/file/language_copy.h) read in its place in French / German through the game's own file sources, never in
# English, in a language without one or with the copies off (src/tests/language_copy_check.cpp).
if(TARGET thug2_fs_win32)
    add_executable(thug2_language_copy_check language_copy_check.cpp)
    target_link_libraries(thug2_language_copy_check PRIVATE thug2_fs_win32)
endif()

# NOT ORIGINAL - thug2_lan_text_check.exe: the LAN test's text parts - the command line's words, which addresses are LAN
# ones, the game modes' names (src/tests/lan_text_check.cpp).
add_executable(thug2_lan_text_check lan_text_check.cpp "${PROJECT_SOURCE_DIR}/src/game/online/lan_text.cpp")
target_include_directories(thug2_lan_text_check PRIVATE "${PROJECT_SOURCE_DIR}/src")

# NOT ORIGINAL - thug2_crash_check.exe: the game's crash report (src/platform/crash.h) caused on purpose, a few calls
# deep, into thug2-decomp.log next to the check (src/tests/crash_check.cpp; `thug2_crash_check [kind]`).
if(TARGET thug2_platform)
    add_executable(thug2_crash_check crash_check.cpp)
    target_link_libraries(thug2_crash_check PRIVATE thug2_platform)
endif()

# NOT ORIGINAL - thug2_gamespy_check.exe: the GameSpy SDK and its glue driven without the network - its pure helpers,
# the peer's queued callbacks, a NAT negotiation and a qr2 heartbeat and query against fake servers on the loopback
# addresses only - printing what each produced, so that the x86 and x64 builds can be compared byte for byte
# (src/tests/gamespy_check.cpp).
if(TARGET thug2_platform AND THUG2_GAMESPY_SDK)
    add_executable(thug2_gamespy_check gamespy_check.cpp)
    target_link_libraries(thug2_gamespy_check PRIVATE thug2_platform)
endif()

# NOT ORIGINAL - thug2_sdk_check.exe (round FIX-SDK): the red team's GameSpy SDK findings as offline cases against the
# patched SDK (cmake/gamespy_sdk.cmake) - each module's source compiled again with its socket calls renamed to
# in-memory fakes: no socket is made, nothing resolved or sent (src/tests/sdk_check/).
if(TARGET gamespy_sdk)
    add_executable(thug2_sdk_check sdk_check/sdk_check.cpp sdk_check/sdk_check_random.c sdk_check/sdk_check_gstats.c
                   sdk_check/sdk_check_gcd.c sdk_check/sdk_check_natneg.c sdk_check/sdk_check_ghttp.c
                   sdk_check/sdk_check_gp.c)
    target_include_directories(thug2_sdk_check PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(thug2_sdk_check PRIVATE gamespy_sdk)
    target_compile_definitions(thug2_sdk_check PRIVATE _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
    if(MSVC)
        # (the SDK's own source is compiled in the .c files: its warnings as for the SDK)
        set_source_files_properties(sdk_check/sdk_check_random.c sdk_check/sdk_check_gstats.c sdk_check/sdk_check_gcd.c
                                    sdk_check/sdk_check_natneg.c sdk_check/sdk_check_ghttp.c sdk_check/sdk_check_gp.c
                                    PROPERTIES COMPILE_OPTIONS "/W0;/utf-8")
    endif()
endif()

# NOT ORIGINAL - thug2_vulkan_context_check.exe: the Vulkan backend's context tried on this machine - an SDL window with
# a Vulkan surface, the instance (validation when installed), the device, the swapchain, frames cleared and presented
# across a resize, everything released - and what it found printed: the devices, their queue families and the depth
# and texture formats the renderer needs (src/tests/vulkan_context_check.cpp). Needs no Vulkan SDK, only a driver.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_context_check vulkan_context_check.cpp)
    target_link_libraries(thug2_vulkan_context_check PRIVATE thug2_gpu_vulkan)
    # (its own main(): SDL's main wrapper isn't used)
    target_compile_definitions(thug2_vulkan_context_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_crash_check.exe: the GPU crash diagnostics (round GD - gpu_vulkan/vulkan_crash_markers.h,
# engine/gfx/gpu_markers.h) without hanging the GPU: the passes' names, the markers' values, every view listener's call
# marked, a lost device's report formatted from a simulated one, then on the device the frames' checkpoints (or AMD's
# buffer markers) read back, a fault address found in its buffer, the heaps' budget and a simulated loss returning at
# once (src/tests/vulkan_crash_check.cpp). Exit 2 without Vulkan.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_crash_check vulkan_crash_check.cpp)
    target_link_libraries(thug2_vulkan_crash_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_crash_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_ff_shader_check.exe: the Vulkan backend's fixed-function emulation checked - every shader key the
# Direct3D 9 backend's draws can make (a model of src/render_pc's draws), its GLSL generated and compiled, the SPIR-V
# validated by SPIRV-Tools (when built: THUG2_SPIRV_VALIDATOR, cmake/vulkan_libraries.cmake) and handed to the Vulkan
# driver as modules and pipelines (src/tests/ff_shader_check.cpp).
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_ff_shader_check ff_shader_check.cpp ff_shader_check_model.cpp ff_shader_check_gpu.cpp
       )
    target_link_libraries(thug2_ff_shader_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_ff_shader_check PRIVATE SDL_MAIN_HANDLED)
    if(THUG2_SPIRV_VALIDATOR)
        target_link_libraries(thug2_ff_shader_check PRIVATE SPIRV-Tools-static)
        target_compile_definitions(thug2_ff_shader_check PRIVATE THUG2_SPIRV_VALIDATOR)
    endif()
endif()

# NOT ORIGINAL - thug2_vulkan_gpu_check.exe: the Vulkan Gpu's resources tried on this machine through render::Gpu and
# render::GpuContext - every texture format the game makes (BC, the 16-bit formats native and widened, P8), every level,
# buffers static and dynamic, render targets, depth surfaces, copies, read-backs, queries, samplers, the ring, two
# threads at once - each made, filled, read back from the device's memory, compared and released (src/tests/
# vulkan_gpu_check.cpp; --device N picks another GPU).
if(TARGET thug2_gpu_vulkan AND TARGET thug2_fs_win32)
    add_executable(thug2_vulkan_gpu_check vulkan_gpu_check.cpp)
    target_link_libraries(thug2_vulkan_gpu_check PRIVATE thug2_gpu_vulkan thug2_fs_win32 sdl3)
    target_compile_definitions(thug2_vulkan_gpu_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_check.exe: ray tracing's scene on Vulkan (gpu_vulkan/vulkan_rt_scene.h) tried on this
# machine - meshes made through render::Gpu (lists, strips, 16 / 32-bit indices, offsets, a dynamic mesh, many small
# ones), their BLASes, frames of instances, then thousands of rays traced through each frame's TLAS from a compute
# shader and compared with a reference traced on the processor; compaction, refits, removal, an empty scene and the
# validation layer's messages (src/tests/vulkan_rt_check.cpp; --device N picks another GPU; exit 2: no ray tracing).
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_check vulkan_rt_check.cpp)
    target_link_libraries(thug2_vulkan_rt_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_shadow_check.exe: the Vulkan Gpu's ray-traced sun shadows (gpu_vulkan/
# vulkan_rt_shadows.h) on this machine - a small scene drawn through render::Gpu, its acceleration structures built by
# the check, the pass run through rt_scene's listener, the target compared pixel by pixel with a reference worked out on
# the processor (one sample, four, objects casting, soft, a split view, no scene) - src/tests/vulkan_rt_shadow_check.cpp.
# Exit 2 (nothing checked) on a device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_shadow_check vulkan_rt_shadow_check.cpp)
    target_link_libraries(thug2_vulkan_rt_shadow_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_shadow_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_effects_check.exe: the Vulkan Gpu's ray-traced ambient occlusion and its denoiser
# (gpu_vulkan/vulkan_rt_effects.h) on this machine - a small scene drawn through render::Gpu, its acceleration structures
# built by the check; each frame's rays compared with the same directions traced on the processor, the denoised result
# with a many-ray reference after a still camera's frames, and a moved camera's history kept where the surface was seen
# and started again where it wasn't (src/tests/vulkan_rt_effects_check.cpp). Exit 2 on a device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_effects_check vulkan_rt_effects_check.cpp)
    target_link_libraries(thug2_vulkan_rt_effects_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_effects_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_pbr_check.exe: the Vulkan Gpu's per-pixel lighting and surface maps (gpu_vulkan/
# vulkan_surface.h, [Graphics] rt_pbr) on this machine - quads drawn with the game's material shader and a synthetic
# normal / roughness map into a float target, each pixel against the same light worked out on the processor: lit and
# baked, turned, mirrored and rotated texture coordinates, no normals, no map, the setting off (the original's shader),
# no NaN (src/tests/vulkan_pbr_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_pbr_check vulkan_pbr_check.cpp)
    target_link_libraries(thug2_vulkan_pbr_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_pbr_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_hdr_check.exe: the Vulkan Gpu's HDR targets and tone mapping (gpu_vulkan/vulkan_hdr.h) on
# this machine - float targets filled with synthetic colours (the 16-bit floats 0 - 16, random ones, not-a-number and
# the infinities), the pass run through rt_scene's listener and compared with the processor's curve; identity below the
# knee; a viewport; 8-bit targets left alone; four samples resolved in floats and mapped per sample; the back buffer's
# read-backs and present; .cube files (src/tests/vulkan_hdr_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_hdr_check vulkan_hdr_check.cpp)
    target_link_libraries(thug2_vulkan_hdr_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_hdr_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_style_check.exe: the art style's toon filter (gpu_vulkan/vulkan_style.h) on this machine -
# synthetic pictures and depths (a box, a tilted floor, a ridge, the sky; noise, a gradient, not-a-number) filtered
# through rt_scene's listener and compared with the processor's twin; the smoothing, the bands and the outlines where
# they belong; a viewport (outside untouched), the style off and strength 0 (no pass), an 8-bit and a multisampled
# target; the cost at 2560x1440 (src/tests/vulkan_style_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_style_check vulkan_style_check.cpp)
    target_link_libraries(thug2_vulkan_style_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_style_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_grass_check.exe: the grass (engine/gfx/grass.h's field, gpu_vulkan/vulkan_grass.h's pass)
# on this machine - a lawn with a box on it and a ground of two colours: the field's blades only on the grass faces,
# none under the box, the same field and picture every time, the blades only over the lawn and in the ground's colours,
# the device's blade shapes against the processor's twin, the level-of-detail fade, the push away from a skater, no NaN,
# a multisampled target, validation; the cost at 2560x1440 (src/tests/vulkan_grass_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_grass_check vulkan_grass_check.cpp)
    target_link_libraries(thug2_vulkan_grass_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_grass_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_snow_check.exe: the snow (engine/gfx/snow.h's sky map, trails and spray,
# gpu_vulkan/vulkan_snow.h's cover, layer and air) on this machine - where snow settles (open ground, not under a roof,
# not on a steep bank or an indoor floor), the presses stamped and kept, the filling in, the same session twice, the
# spray bounded; the trails' window on the device after the camera moves; the cover on a drawn ground (none under the
# roof, on a wall, on an unmarked draw); the layer over a trail (only near it, the packed snow darker); the air; validation;
# the cost at 2560x1440 (src/tests/vulkan_snow_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_snow_check vulkan_snow_check.cpp)
    target_link_libraries(thug2_vulkan_snow_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_snow_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rain_check.exe: the rain (engine/gfx/rain.h's one weather state - Marshall-Palmer's drops,
# their fall speeds, the rate they carry, the air's extinction, the wind's slant, the water on the ground, the wet
# material's darkening and energy; engine/gfx/precip_occlusion.h's reach; gpu_vulkan/vulkan_precip.h's map traced on the
# device under a roof and beside a wall; gpu_vulkan/vulkan_rain.h's passes made) on this machine
# (src/tests/vulkan_rain_check.cpp). The map's checks need ray tracing.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rain_check vulkan_rain_check.cpp)
    target_link_libraries(thug2_vulkan_rain_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rain_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_paint_check.exe: the paint trails (engine/gfx/paint_trails.h's strokes, splatter and fields,
# gpu_vulkan/vulkan_paint.h's windows and coat) on this machine - a slim line with no combo, wider and splattered as the
# combo grows, kept through a bail, a rail's stripe on its top (the ground under it its own), a wallride on the wall, the
# same steps twice the same; the windows on the device after the camera moves; the coat on a drawn ground and wall (none
# beside the line, under the stripe, on an unmarked draw); validation; the cost at 2560x1440
# (src/tests/vulkan_paint_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_paint_check vulkan_paint_check.cpp)
    target_link_libraries(thug2_vulkan_paint_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_paint_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_scatter_check.exe: the decals and clutter (engine/gfx/scatter.h's placement,
# gpu_vulkan/vulkan_scatter.h's passes) on this machine - a synthetic street's collision: the same placement every time,
# each decal's kind its surface's, every vertex on its face and none past an edge, nothing on the skate lines (a quarter
# pipe, a rail, a ledge's top, steps), clutter only near kerbs and walls; the passes over a drawn road: marks only darker,
# only in decals' footprints, none behind a wall or over nothing; items only at the kerb's foot; four samples; off as
# before; validation; the cost at 2560x1440 (src/tests/vulkan_scatter_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_scatter_check vulkan_scatter_check.cpp)
    target_link_libraries(thug2_vulkan_scatter_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_scatter_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_cel_check.exe: cel shading (engine/gfx/rt_cel.h, gpu_vulkan/vulkan_cel.h) on this machine
# - the bands of a lit gradient (the relit stream, 2 - 4 bands; the bake without it; an object lit by a light, its rim),
# the shadow band's tint, hard ray-traced shadows (with ray tracing), a lit cube's hull and the world's lines, flatter
# textures, rt_cel=0 the original's bytes; the cost at 2560x1440 (src/tests/vulkan_cel_check.cpp).
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_cel_check vulkan_cel_check.cpp)
    target_link_libraries(thug2_vulkan_cel_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_cel_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_water_check.exe: water shading ([Graphics] rt_water, gpu_vulkan/vulkan_water.h) on this
# machine - a synthetic shore drawn through render::Gpu: calm water against the processor (refraction, absorption, the
# deep colour, Fresnel), rt_water off and an unmarked draw byte for byte the original's, foam only where shallow, waves
# that move with the game's clock and repeat with it, the sun's glitter above 1, the ripple texture against its twin
# (src/tests/vulkan_water_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_water_check vulkan_water_check.cpp)
    target_link_libraries(thug2_vulkan_water_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_water_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_camera_fx_check.exe: the camera effects (gpu_vulkan/vulkan_camera_fx.h) on this machine -
# everything off (no listener, no motion vectors, the picture unchanged); each grade look against the processor's twin;
# the depth of field sharp at the focus and blurred away from it, near and far; the motion blur along a known camera
# move, none across a cut or a jump; the cost at 2560x1440 (src/tests/vulkan_camera_fx_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_camera_fx_check vulkan_camera_fx_check.cpp)
    target_link_libraries(thug2_vulkan_camera_fx_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_camera_fx_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_style_film_check.exe: the vhs, retro and watercolour art styles
# (gpu_vulkan/vulkan_style_film.h) on this machine - a synthetic picture (noise, a gradient, not-a-number) filtered
# through rt_scene's listener and compared with each style's processor twin; the vhs picture following the game clock,
# the retro cells and palette, the watercolour's calm; a viewport (outside untouched), strength 0, an 8-bit and a
# multisampled target; the retro geometry (snapped corners, affine colours) on a 3D quad drawn through the
# fixed-function shaders; the cost at 2560x1440 (src/tests/vulkan_style_film_check.cpp). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_style_film_check vulkan_style_film_check.cpp)
    target_link_libraries(thug2_vulkan_style_film_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_style_film_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_upscale_check.exe: the Vulkan Gpu's upscaling (gpu_vulkan/vulkan_upscale.h) and its motion
# vectors (gpu_vulkan/vulkan_motion.h) on this machine - the jitter sequence; every clear-cut pixel's motion of a still
# ground, a moving quad, a skinned quad and the sky against the processor's reprojection; FSR (or DLSS with --dlss) on a
# still scene of thin bars against a 4x4 supersampled reference, the jitter's sign, no NaN, the same bytes twice
# (src/tests/vulkan_upscale_check.cpp). The upscalers' DLLs are copied beside it. Exit 2 when no upscaler runs here.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_upscale_check vulkan_upscale_check.cpp)
    target_link_libraries(thug2_vulkan_upscale_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_upscale_check PRIVATE SDL_MAIN_HANDLED)
    if(THUG2_UPSCALER_DLLS)
        add_custom_command(TARGET thug2_vulkan_upscale_check POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${THUG2_UPSCALER_DLLS} "$<TARGET_FILE_DIR:thug2_vulkan_upscale_check>"
            COMMENT "Copying the upscalers' DLLs next to thug2_vulkan_upscale_check.exe")
    endif()
endif()

# NOT ORIGINAL - thug2_vulkan_framegen_check.exe: frame generation and Reflex (gpu_vulkan/vulkan_framegen.h) on this
# machine - off (no provider, no feature, Vulkan's own swapchain), DLSS-G (an NVIDIA RTX 40 / 50) and FSR 3 (its own
# swapchain): the feature made and released, frames on while moving, more frames shown than drawn, off under a menu, a
# cut resetting the history (src/tests/vulkan_framegen_check.cpp). The DLLs are copied beside it. Exit 2 when neither
# provider runs here.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_framegen_check vulkan_framegen_check.cpp)
    target_link_libraries(thug2_vulkan_framegen_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_framegen_check PRIVATE SDL_MAIN_HANDLED)
    if(THUG2_UPSCALER_DLLS)
        add_custom_command(TARGET thug2_vulkan_framegen_check POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${THUG2_UPSCALER_DLLS} "$<TARGET_FILE_DIR:thug2_vulkan_framegen_check>"
            COMMENT "Copying the upscalers' and frame generation's DLLs next to thug2_vulkan_framegen_check.exe")
    endif()
endif()

# NOT ORIGINAL - thug2_vulkan_rt_gi_check.exe: the Vulkan Gpu's one-bounce ray-traced indirect light
# (gpu_vulkan/vulkan_rt_effects.h, rt_gi) on this machine - a red wall beside a white floor in the sun: each frame's
# light compared with the same rays traced on the processor, the albedo found, the colour it adds, the reddish bounce,
# an open floor left alone and the denoised light against a many-ray reference (src/tests/vulkan_rt_gi_check.cpp). Exit
# 2 on a device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_gi_check vulkan_rt_gi_check.cpp)
    target_link_libraries(thug2_vulkan_rt_gi_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_gi_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_path_check.exe: the reference path tracer (gpu_vulkan/vulkan_path_reference.h, the console's
# `pt ref`) and its sampling (engine/gfx/rt_path.h) on this machine - the BSDF's pdf and estimator on the processor, the
# white furnace at every roughness, a floor under an emitting disc against its integral, MIS / the lights alone / the
# BSDF alone agreeing, the processor's twin path tracer, one owner per lamp, no NaN (src/tests/vulkan_path_check.cpp). Exit
# 2 on a device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_path_check vulkan_path_check.cpp)
    target_link_libraries(thug2_vulkan_path_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_path_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_restir_check.exe: the lamps' direct light by ReSTIR DI (gpu_vulkan/vulkan_restir_di.h; path
# tracing, stage 4) on this machine - the still scene's mean against the reference path tracer's direct light within 2 %,
# a camera swapped between views every frame, a moving light against the exact light, the error with the reuse against
# the light list alone, no NaN (src/tests/vulkan_restir_check.cpp). Exit 2 on a device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_restir_check vulkan_restir_check.cpp)
    target_link_libraries(thug2_vulkan_restir_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_restir_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_restir_gi_check.exe: the indirect light by ReSTIR GI (gpu_vulkan/vulkan_restir_gi.h; path
# tracing, stage 5) on this machine - the reference path tracer's indirect light (two bounces less the direct light) on a
# still scene within 2 % (glossy and smooth materials), colour bleeding, a room lit through a window, a white floor under
# an even sky (energy), a camera swapped between views, no NaN (src/tests/vulkan_restir_gi_check.cpp). Exit 2 on a device
# without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_restir_gi_check vulkan_restir_gi_check.cpp)
    target_link_libraries(thug2_vulkan_restir_gi_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_restir_gi_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_lights_check.exe: the night lighting (gpu_vulkan/vulkan_rt_lights.h, rt_lights) on this
# machine - the light sources' clustering and selection on the processor, then a lamp beside a box on a dark floor: each
# pixel's lamp light and the box's shadow against the processor's, four samples, a red-textured glow, two lamps with one
# traced, off and a lamp out of view leaving every pixel as drawn (src/tests/vulkan_rt_lights_check.cpp). Exit 2 on a
# device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_lights_check vulkan_rt_lights_check.cpp)
    target_link_libraries(thug2_vulkan_rt_lights_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_lights_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_relit_check.exe: the relit mode's analysis (engine/gfx/draft/rt_relit.h) on this machine - a
# small level whose bake is made on the processor from known tints, a known sun and sky and a lamp (the same rays,
# traced by a processor's ray tracer), taken apart through the Vulkan RayTracing: the traced light against the
# processor's, the model, the tints, the lamp's residual, relit at the bake's sun and at another against the processor's
# bakes, a sunless level, the per-level list (src/tests/vulkan_rt_relit_check.cpp; --perf: a level of the game's size).
# Exit 2 on a device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_relit_check vulkan_rt_relit_check.cpp)
    target_link_libraries(thug2_vulkan_rt_relit_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_relit_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_reflections_check.exe: the Vulkan Gpu's ray-traced reflections
# (gpu_vulkan/vulkan_rt_reflections.h) and the scene's geometry table on this machine - texture coordinates and colours
# fetched at rays' hits in every mesh layout compared with the meshes' own, and a mirror floor reflecting a textured box
# compared pixel by pixel with the texel the processor finds (src/tests/vulkan_rt_reflections_check.cpp). Exit 2 on a
# device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_reflections_check vulkan_rt_reflections_check.cpp)
    target_link_libraries(thug2_vulkan_rt_reflections_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_reflections_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_fog_check.exe: the Vulkan Gpu's volumetric fog and light shafts
# (gpu_vulkan/vulkan_rt_fog.h) on this machine - a wall with a window, the sun through it into an even fog; the march
# compared texel by texel with the processor's (the same jitter and steps), the transmittance with the game's linear
# fog, the converged history and the composite with the exact integral, shafts mode, the sky, and the pass skipped
# without fog, a scene or the setting (src/tests/vulkan_rt_fog_check.cpp; --perf: its cost at 1920 x 1080). Exit 2 on a
# device without ray queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_fog_check vulkan_rt_fog_check.cpp)
    target_link_libraries(thug2_vulkan_rt_fog_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_fog_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_sun_check.exe: the Vulkan Gpu's sun, its glare, the screen-space rays, the bloom and
# the sky model (gpu_vulkan/vulkan_rt_sun.h, vulkan_rt_sky.h; engine/gfx/rt_sky.h) on this machine - the sky's table
# against the model's integrals, the disc and glare against their formula, the rays against the processor's march,
# the bloom keeping the light it spreads (8-bit and 16-bit float targets), the aerial haze's transmittance against its
# closed form (src/tests/vulkan_rt_sun_check.cpp; --perf: the cost at 1920 x 1080). Exit 2 on a device without ray
# queries.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_sun_check vulkan_rt_sun_check.cpp)
    target_link_libraries(thug2_vulkan_rt_sun_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_sun_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_sky_check.exe: the Vulkan Gpu's sky - the atmosphere's tables against rt_sky.h's
# multiple-scattering integrals, the level's sky analysed and matched, the composite against the sky-view table, the
# clouds' noise and march against engine/gfx/rt_clouds.h's processor twins, their temporal pass converging without
# ghosts (src/tests/vulkan_rt_sky_check.cpp; --perf: the cost at 1920 x 1080). No ray tracing needed.
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_sky_check vulkan_rt_sky_check.cpp)
    target_link_libraries(thug2_vulkan_rt_sky_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_sky_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_vulkan_rt_materials_check.exe: ray tracing's material table and bindless textures
# (gpu_vulkan/vulkan_rt_materials.h) tried on this machine - textures of every format the game makes registered as
# materials, read by a compute shader through the table's GLSL and compared with the texels written; address modes,
# filtering, the alpha test, textures released while used and their slots reused, thousands of materials, textures[]
# at the device's limit (src/tests/vulkan_rt_materials_check.cpp; --device N picks another GPU).
if(TARGET thug2_gpu_vulkan)
    add_executable(thug2_vulkan_rt_materials_check vulkan_rt_materials_check.cpp)
    target_link_libraries(thug2_vulkan_rt_materials_check PRIVATE thug2_gpu_vulkan sdl3)
    target_compile_definitions(thug2_vulkan_rt_materials_check PRIVATE SDL_MAIN_HANDLED)
endif()

# NOT ORIGINAL - thug2_netsec_check.exe (round NETSEC): what another player's messages may make the game do, offline -
# the capability flag of network-started scripts, the run / spawn script allowlist, the parameter decoder fuzzed
# (src/tests/netsec_check.cpp). Links the game's libraries as the exe does - not the interpreter (app/ alone): no
# script runs here, a message refused before one would - without its window or start-up.
if(TARGET thug2_game)
    # NOT ORIGINAL (round SAVEIMPORT) - thug2_career_import_check.exe: THPS3's / THPS4's career saves read for their
    # ported careers, synthetic saves (src/tests/career_import_check.cpp; game/skate/career_import.cpp).
    add_executable(thug2_career_import_check career_import_check.cpp)
    target_link_libraries(thug2_career_import_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
    add_executable(thug2_netsec_check netsec_check.cpp)
    target_link_libraries(thug2_netsec_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
    # NOT ORIGINAL - thug2_rt_a_check.exe (red-team round RT-A): the open findings of what network text and goal
    # data do to the text elements and the goal reader, each case in a child process (src/tests/rt_a_check.cpp).
    add_executable(thug2_rt_a_check rt_a_check.cpp)
    target_link_libraries(thug2_rt_a_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
    # NOT ORIGINAL - thug2_text_blur_check.exe (round PANELCRASH): a text element's blur turned on and off with the front
    # end heap laid out as a won goal's panels had it - its text object lists hold a pointer each, the block after them
    # untouched, every text object back in the pool (src/tests/text_blur_check.cpp).
    add_executable(thug2_text_blur_check text_blur_check.cpp)
    target_link_libraries(thug2_text_blur_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
endif()

# NOT ORIGINAL - thug2_rigidbody_sounds_check.exe (round THAWSFX): a rigid body's sound type looked up - the level's
# table (a ported level's own types), then the game's, null for neither - over script structures
# (src/tests/rigidbody_sounds_check.cpp). Links the game's libraries as the exe does; no script runs.
if(TARGET thug2_game)
    add_executable(thug2_rigidbody_sounds_check rigidbody_sounds_check.cpp)
    target_link_libraries(thug2_rigidbody_sounds_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
endif()

# NOT ORIGINAL - thug2_script_walk_check.exe (round WALKMEMBER): the script-call walk (level_nodes::for_each_script_call)
# over synthetic QB - a name after a `.` is a member's key, never a call (src/tests/script_walk_check.cpp).
if(TARGET thug2_game)
    add_executable(thug2_script_walk_check script_walk_check.cpp)
    target_link_libraries(thug2_script_walk_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
endif()

# NOT ORIGINAL - thug2_level_list_check.exe (round EDMAKE4): the level list scripts read again while a level is up (the
# level editor's New Level / Import) - the level up still found by its load script, the new one at once, a career's
# entry by its id (src/tests/level_list_check.cpp).
if(TARGET thug2_game)
    add_executable(thug2_level_list_check level_list_check.cpp)
    target_link_libraries(thug2_level_list_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
endif()

# NOT ORIGINAL - thug2_rtb_check.exe (red-team round RT-B, turned round by FIX-DATA): what a peer's data does in the
# handlers' own code, offline - face images read through the game's texture loader into a fake Gpu with a guard after
# each level, textures without an image edited, the cost of the rules' bounds, and the STL's hardening on. Each case
# expects the fixed behaviour (src/tests/rtb_check.cpp).
if(TARGET thug2_game)
    add_executable(thug2_rtb_check rtb_check.cpp)
    target_link_libraries(thug2_rtb_check PRIVATE thug2_game thug2_render_pc thug2_gpu_d3d9 thug2_audio_dsound
                          thug2_media_ffmpeg thug2_input_dinput thug2_fs_win32 thug2_net_winsock
                          thug2_engine thug2_wire thug2_formats thug2_platform thug2_base)
    if(WIN32)
        target_link_libraries(thug2_rtb_check PRIVATE wer)
    endif()
endif()

# The Vulkan graphics backend (src/gpu_vulkan; docs/design/vulkan.md): the second implementation of the engine's
# graphics interfaces, beside Direct3D 9's (src/render_pc over src/gpu_d3d9), chosen with renderer=vulkan. It opens the
# system's Vulkan loader and makes the context (instance, device, swapchain) that src/tests/vulkan_context_check.cpp tries;
# it generates and compiles the fixed-function emulation's shaders (ff_key.h, ff_shaders.h, glsl_compiler.h) that
# src/tests/ff_shader_check.cpp checks; and it is Vulkan's render::Gpu and render::GpuContext (gpu_vulkan.h): the resources
# (vulkan_formats, vulkan_memory, vulkan_ring, vulkan_samplers, vulkan_jpeg), and the draws - the pixel shaders recognised
# (vulkan_pixel_program), the key and uniforms from the state block (vulkan_draw_state), the pipelines and their caches
# (vulkan_pipelines), the frames in flight (vulkan_frames), the passes, draws, clears and present (vulkan_draws) - which
# src/tests/vulkan_gpu_check.cpp checks; with ray tracing, the material table and bindless textures (vulkan_rt_materials,
# its shaders compiled by vulkan_rt_glsl) that src/tests/vulkan_rt_materials_check.cpp checks. It includes the engine and the layers below it (tools/layers.ts checks it);
# nothing below app/ includes or links it, and only it sees the Vulkan and glslang headers (tools/vulkan_headers.test.ts).
add_library(thug2_gpu_vulkan STATIC
    vulkan_loader.cpp
    vulkan_context.cpp
    ff_key.cpp
    ff_shaders.cpp
    glsl_compiler.cpp
    vulkan_formats.cpp
    vulkan_memory.cpp
    vulkan_samplers.cpp
    vulkan_ring.cpp
    vulkan_jpeg.cpp
    vulkan_pixel_program.cpp
    vulkan_draw_state.cpp
    vulkan_pipelines.cpp
    vulkan_pipeline_count.cpp
    vulkan_frames.cpp
    vulkan_crash_markers.cpp
    vulkan_pass_profile.cpp
    vulkan_device_lost.cpp
    vulkan_draws.cpp
    vulkan_gpu.cpp
    vulkan_gpu_context.cpp
    vulkan_ui_backend.cpp
    vulkan_ui_windows.cpp
    vulkan_rt_scene.cpp
    vulkan_rt_shadows.cpp
    vulkan_rt_effects.cpp
    vulkan_rt_lights.cpp
    vulkan_rt_reflections.cpp
    vulkan_rt_fog.cpp
    vulkan_rt_sky.cpp
    vulkan_rt_sun.cpp
    vulkan_rt_sky_pass.cpp
    vulkan_path_reference.cpp
    vulkan_light_list.cpp
    vulkan_restir_di.cpp
    vulkan_restir_gi.cpp
    vulkan_rt_clouds.cpp
    vulkan_rt_glsl.cpp
    vulkan_rt_materials.cpp
    vulkan_rt_micromaps.cpp
    vulkan_hdr.cpp
    vulkan_motion.cpp
    vulkan_upscale.cpp
    vulkan_upscale_fsr.cpp
    vulkan_upscale_dlss.cpp
    vulkan_streamline_needs.cpp
    # NOT ORIGINAL - frame generation and Reflex (vulkan_framegen.h)
    vulkan_framegen.cpp
    vulkan_framegen_dlss.cpp
    vulkan_framegen_fsr.cpp
    vulkan_surface.cpp
    vulkan_detail.cpp
    vulkan_style.cpp
    vulkan_style_looks.cpp
    vulkan_grass.cpp
    vulkan_snow.cpp
    vulkan_rain.cpp
    vulkan_precip.cpp
    vulkan_air.cpp
    vulkan_light_window.cpp
    vulkan_surface_trail.cpp
    vulkan_paint.cpp
    vulkan_scatter.cpp
    vulkan_cel.cpp
    vulkan_surface_light.cpp
    vulkan_denoise.cpp
    vulkan_front_layer.cpp
    vulkan_layer_tiles.cpp
    vulkan_ray_regroup.cpp
    vulkan_water.cpp
    water_shader.cpp
    # NOT ORIGINAL - the vhs, retro and watercolour art styles (vulkan_style_film.h)
    vulkan_style_film.cpp
    vulkan_camera_fx.cpp
    vulkan_fisheye.cpp
    vulkan_debug_view.cpp
    vulkan_grade_looks.cpp
    vulkan_style_kit.cpp
    vulkan_style_vhs.cpp
    vulkan_style_retro.cpp
    vulkan_style_watercolour.cpp
)
# volk: the Vulkan loader, opened at run time (no import library) - public, as the context's header declares Vulkan's
# functions through it; vulkan_memory_allocator: device memory (VMA, compiled once: cmake/vulkan_libraries.cmake) - public,
# as the memory's header declares its handles; sdl3: the window's Vulkan surface and the display's size; glslang (+ its
# default resource limits): GLSL to SPIR-V at run time; stb_image_write: the screen shot command's JPEG; imgui_backends:
# ImGui's SDL3 platform backend (vulkan_ui_backend.cpp - the Gpu draws ImGui's lists itself, so no renderer backend)
target_link_libraries(thug2_gpu_vulkan PUBLIC thug2_engine volk vulkan_memory_allocator
    PRIVATE sdl3 glslang glslang-default-resource-limits stb_image_write imgui_backends)
# NOT ORIGINAL - the upscalers' headers (cmake/upscalers.cmake; their DLLs are loaded at run time): FSR's C API, and
# Streamline's (DLSS)
if(THUG2_FSR)
    target_link_libraries(thug2_gpu_vulkan PRIVATE fsr_sdk)
endif()
if(THUG2_DLSS)
    target_link_libraries(thug2_gpu_vulkan PRIVATE streamline_sdk)
endif()

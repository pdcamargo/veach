veach_add_engine_library(render
    SOURCES
        src/ambient_occlusion.cpp
        src/atmosphere.cpp
        src/backdrop.cpp
        src/bloom.cpp
        src/clouds.cpp
        src/gpu_scene.cpp
        src/grass.cpp
        src/impostors.cpp
        src/instance_batches.cpp
        src/lightning.cpp
        src/mesh_store.cpp
        src/inland_water.cpp
        src/ocean.cpp
        src/particles.cpp
        src/realtime_renderer.cpp
        src/reflected_light.cpp
        src/scene_renderer.cpp
        src/shadows.cpp
        src/sky_occlusion.cpp
        src/fog.cpp
        src/surface_weather.cpp
        src/png.cpp
        src/readback.cpp
        src/render_graph.cpp
        src/text.cpp
        src/upload.cpp
        src/renderer.cpp
    PUBLIC_DEPS veach::ecs veach::rhi veach::asset
    PRIVATE_DEPS veach_stb
    PCH <flecs.h>)

veach_add_shader(veach_render shaders/present.slang ENTRIES vs_main:vertex fs_main:fragment)
veach_add_shader(veach_render shaders/display.slang ENTRIES display:compute)
# Spike SP-14 (VCH-090): auto-exposure (realtime_renderer.cpp).
veach_add_shader(veach_render shaders/exposure.slang ENTRIES exposure_histogram:compute exposure_resolve:compute)
# Photo mode's path tracer with StandardMaterial only. Apps with their own materials compile their own copy
# (veach_add_scene_shaders); this one also anchors the C++ parameter layout check (scene_renderer.cpp).
veach_add_shader(veach_render shaders/path_tracer.slang ENTRIES trace_pixels:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# The real-time renderer (ADR 0093). The visibility and shading passes are compiled per app with its materials
# (veach_add_scene_shaders); these copies anchor the C++ parameter layout checks (realtime_renderer.cpp). Culling, the
# HiZ pyramid and the classification run no material code.
veach_add_shader(veach_render shaders/realtime_visibility.slang
    ENTRIES vis_vs:vertex vis_fs:fragment vis_fs_masked:fragment
            shadow_vs:vertex shadow_vs_opaque:vertex shadow_fs:fragment shadow_fs_masked:fragment ground_vs:vertex
            ground_albedo_vs:vertex ground_albedo_fs:fragment
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
veach_shade_bins("${CMAKE_CURRENT_BINARY_DIR}/generated" 1 _shade_entries)
veach_add_shader(veach_render "${CMAKE_CURRENT_BINARY_DIR}/generated/realtime_shade_bins.slang"
    ENTRIES ${_shade_entries} INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
veach_add_shader(veach_render shaders/gpu_cull.slang
    ENTRIES cull_reset:compute cull_instances:compute cull_meshlets:compute cull_recheck_meshlets:compute
            cull_args:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Instance batches: the scatter's instances to GPU-scene records every frame (instance_batches.cpp, VCH-159).
veach_add_shader(veach_render shaders/instance_batches.slang ENTRIES batch_expand:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Grass (grass.cpp, ADR 0140): the trample map bodies press into the field.
veach_add_shader(veach_render shaders/grass_trample.slang ENTRIES trample:compute)
veach_add_shader(veach_render shaders/hiz.slang ENTRIES hiz_reduce:compute)
# Screen-space contact shadows toward the main sun (VCH-178, realtime_renderer.cpp).
veach_add_shader(veach_render shaders/contact_shadows.slang ENTRIES contact_trace:compute contact_ground_depth:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Mesh blending: soft seams where blending surfaces meet (VCH-177, realtime_renderer.cpp).
veach_add_shader(veach_render shaders/mesh_blend.slang ENTRIES mesh_blend:compute mesh_blend_apply:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
veach_add_shader(veach_render shaders/shadow_pyramids.slang
    ENTRIES receivers_clear:compute receivers_mark:compute pyramid_reduce:compute occluders_build:compute)
# GTAO and its blur (ADR 0096, ambient_occlusion.cpp).
veach_add_shader(veach_render shaders/ambient_occlusion.slang
    ENTRIES ao_view_depth:compute ao_depth_mip:compute ao_trace:compute ao_denoise:compute ao_upsample:compute)
# Large-scale sky occlusion: the height map's pyramid and the trace (sky_occlusion.cpp).
veach_add_shader(veach_render shaders/sky_occlusion.slang
    ENTRIES sky_heights:compute sky_heights_mip:compute sky_trace:compute sky_blur:compute sky_resolve:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
veach_add_shader(veach_render shaders/classify.slang ENTRIES classify:compute classify_args:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Temporal anti-aliasing (ADR 0061, docs/specs/temporal-aa/spec.md).
veach_add_shader(veach_render shaders/taa.slang ENTRIES taa_resolve:compute taa_sharpen:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Bloom (docs/specs/bloom/spec.md, bloom.cpp); the display pass blends it in.
veach_add_shader(veach_render shaders/bloom.slang ENTRIES bloom_downsample:compute bloom_upsample:compute)
veach_add_shader(veach_render shaders/atmosphere.slang ENTRIES transmittance_lut:compute multiscattering_lut:compute
    sky_view_lut:compute sky_ambient_lut:compute)
veach_add_shader(veach_render shaders/aerial_volume.slang ENTRIES aerial_volume:compute)
# The space backdrop's bake and its composite on the real-time image (ADR 0091, backdrop.cpp).
veach_add_shader(veach_render shaders/backdrop.slang ENTRIES backdrop_bake:compute)
veach_add_shader(veach_render shaders/backdrop_composite.slang ENTRIES backdrop_composite:compute)
# The transparent stage's opaque copy (ADR 0110, realtime_renderer.cpp).
veach_add_shader(veach_render shaders/transparent_copy.slang ENTRIES transparent_copy:compute)
# The ocean's GPU side: the waves' grids, foam, the rings' vertices, probes and the surface (ADR 0110, ADR 0111).
veach_add_shader(veach_render shaders/ocean.slang
    ENTRIES ocean_rows:compute ocean_columns:compute ocean_foam:compute ocean_displace:compute ocean_probe:compute ocean_visible:compute ocean_gate:compute ocean_vs:vertex ocean_fs:fragment
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Lakes and rivers: fresh water's surface (ADR 0151, inland_water.cpp).
veach_add_shader(veach_render shaders/inland_water.slang ENTRIES inland_vs:vertex inland_fs:fragment
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Volumetric clouds and the aurora (docs/specs/clouds/spec.md, clouds.cpp).
veach_add_shader(veach_render shaders/clouds.slang
    ENTRIES cloud_noise_shape:compute cloud_noise_detail:compute cloud_noise_formation:compute cloud_noise_downsample:compute
            cloud_shadow:compute
    cloud_march:compute cloud_resolve:compute cloud_composite:compute cloud_aurora_share:compute
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# Particles: spawn, update, compaction and a counting sort with indirect arguments, then the draw (ADR 0119,
# particles.cpp).
veach_add_shader(veach_render shaders/particles.slang
    ENTRIES particles_reset:compute particles_begin:compute particles_emit:compute particles_update:compute
            particles_finish:compute particles_scatter:compute particles_vs:vertex particles_fs:fragment
    INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/shaders/default_materials")
# The screen-space text overlay: panels, shadows and glyphs over the finished frame (text.cpp, VCH-192).
veach_add_shader(veach_render shaders/text.slang ENTRIES text_vs:vertex text_fs:fragment)
veach_shader_library(veach_render NAMESPACE veach_render_shaders)
# png.cpp compiles stb's implementation; its warnings are not ours.
set_source_files_properties(src/png.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

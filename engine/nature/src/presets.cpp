// The built-in presets (veach/nature/model.hpp): starting points a creator overrides key by key. Scans name the
// owner's local Quixel sets (local-assets/quixel-vegetation, never committed); without them each kind draws its
// procedural look with the same parameters.

#include <veach/nature/model.hpp>

#include <algorithm>
#include <array>

namespace veach::nature {

namespace {

const std::array<Preset, 23> builtin_presets{{
    // ---- Earth-like plants -----------------------------------------------------------------------------------
    {"veach:oak", "veach:plant@1", "A broad oak-like tree: spreading crown, lobed leaves",
     R"({"height_m": 11, "crown": "hemispherical",
         "trunk": {"radius": 0.035, "taper": 0.8, "flare": 0.6, "curve_v": 20, "sides": 12, "segments": 14},
         "levels": [
           {"count": 16, "start": 0.3, "length": 0.55, "length_v": 0.2, "angle": 62, "angle_v": 15, "curve": -30,
            "curve_v": 35, "gravity": 0.1, "radius": 0.6, "sides": 8, "segments": 9},
           {"count": 10, "start": 0.15, "length": 0.42, "angle": 48, "curve": 15, "curve_v": 40, "sides": 5,
            "segments": 5}],
         "leaves": {"count": 9, "shape": "sprig", "size_m": 0.9, "size_v": 0.3, "aspect": 0.57, "angle": 45,
                    "bend": 25, "segments": 2, "from_level": 1, "start": 0.2, "roll": 40,
                    "color": [0.07, 0.16, 0.03], "color_tip": [0.14, 0.22, 0.04],
                    "scan": "quixel-vegetation/Tree_Leaf_qgkpD2_4K_atlas_ms", "cells": [7, 4]},
         "bark": {"color": [0.16, 0.13, 0.1], "ridges": 7, "depth": 0.8, "plates": 0.5, "lichen": 0.3,
                  "tile_m": 0.8, "scan": "quixel-vegetation/Tree_Bark_thpaai2aw_4K_surface_ms"}})"},
    {"veach:birch", "veach:plant@1", "A slender birch: white bark, small round leaves on fine twigs",
     R"({"height_m": 13, "crown": "flame",
         "trunk": {"radius": 0.018, "taper": 0.9, "flare": 0.2, "curve_v": 14, "sides": 10, "segments": 16},
         "levels": [
           {"count": 22, "start": 0.35, "length": 0.32, "angle": 50, "curve": 20, "curve_v": 30, "gravity": -0.2,
            "radius": 0.5, "sides": 6, "segments": 8},
           {"count": 9, "start": 0.2, "length": 0.5, "angle": 40, "curve": 30, "gravity": -0.4, "curve_v": 30,
            "sides": 3, "segments": 5}],
         "leaves": {"count": 40, "shape": "oval", "size_m": 0.2, "aspect": 0.85, "angle": 60, "bend": 10,
                    "roll": 50, "from_level": 1,
                    "color": [0.1, 0.2, 0.03], "color_tip": [0.2, 0.28, 0.05],
                    "scan": "quixel-vegetation/Tree_Leaf_qghm02_4K_atlas_ms", "cells": [7, 5]},
         "bark": {"color": [0.6, 0.58, 0.54], "ridges": 2, "depth": 0.3, "plates": 0.9, "lichen": 0.1,
                  "tile_m": 0.5, "scan": "quixel-vegetation/Bark_Birch_ugfleayn_4K_surface_ms"}})"},
    {"veach:spruce", "veach:plant@1", "A conical spruce: whorled drooping branches, needle sprays",
     R"({"height_m": 16, "crown": "conical",
         "trunk": {"radius": 0.022, "taper": 0.95, "flare": 0.4, "curve_v": 4, "sides": 10, "segments": 18},
         "levels": [
           {"count": 44, "start": 0.12, "length": 0.3, "length_v": 0.1, "angle": 85, "angle_v": 8, "rotate": 222.5,
            "curve": -10, "curve_v": 10, "gravity": -0.25, "radius": 0.4, "sides": 5, "segments": 6},
           {"count": 7, "start": 0.15, "length": 0.4, "angle": 55, "curve_v": 10, "gravity": -0.1, "sides": 3,
            "segments": 2}],
         "leaves": {"count": 7, "shape": "sprig", "size_m": 0.95, "size_v": 0.2, "aspect": 0.9, "angle": 25,
                    "bend": 20, "segments": 2, "start": 0.1, "roll": 60, "normals": 0.6, "from_level": 1,
                    "color": [0.03, 0.08, 0.03], "color_tip": [0.07, 0.13, 0.04],
                    "scan": "quixel-vegetation/Tree_Needle_qgpuG2_4K_atlas_ms", "cells": [1, 1]},
         "bark": {"color": [0.14, 0.1, 0.08], "ridges": 10, "depth": 0.7, "plates": 0.7, "lichen": 0.25,
                  "tile_m": 0.6, "scan": "quixel-vegetation/Bark_Pine_vmbibe2g_4K_surface_ms"}})"},
    {"veach:palm", "veach:plant@1", "A palm: a curved ringed trunk and a crown of drooping fronds",
     R"({"height_m": 9, "crown": "cylindrical",
         "trunk": {"radius": 0.025, "taper": 0.35, "flare": 0.5, "bulge": 0.08, "bulges": 30, "curve": 25,
                   "curve_v": 8, "sides": 12, "segments": 20},
         "levels": [],
         "leaves": {"count": 18, "shape": "frond", "size_m": 4.2, "size_v": 0.15, "aspect": 0.35, "angle": 70,
                    "bend": 95, "segments": 8, "arrangement": "tips", "roll": 10, "normals": 0.3,
                    "color": [0.06, 0.16, 0.03], "color_tip": [0.16, 0.22, 0.05]},
         "bark": {"color": [0.25, 0.2, 0.15], "ridges": 0, "depth": 0.5, "plates": 0.0, "lichen": 0.0,
                  "tile_m": 0.4}})"},
    {"veach:willow", "veach:plant@1", "A weeping willow: arching branches with long hanging leafy shoots",
     R"({"height_m": 10, "crown": "spherical",
         "trunk": {"radius": 0.04, "taper": 0.75, "flare": 0.6, "curve_v": 25, "sides": 12, "segments": 12},
         "levels": [
           {"count": 12, "start": 0.4, "length": 0.55, "angle": 50, "curve": 40, "curve_v": 20, "gravity": -0.2,
            "radius": 0.6, "sides": 7, "segments": 8},
           {"count": 14, "start": 0.2, "length": 0.9, "angle": 40, "curve": 0, "curve_v": 10, "gravity": -2.4,
            "sides": 3, "segments": 10}],
         "leaves": {"count": 60, "shape": "lanceolate", "size_m": 0.4, "aspect": 0.4, "width": 0.4, "angle": 30, "bend": 25,
                    "roll": 60, "start": 0.05,
                    "color": [0.12, 0.22, 0.05], "color_tip": [0.22, 0.3, 0.08]},
         "bark": {"color": [0.17, 0.14, 0.11], "ridges": 9, "depth": 0.9, "plates": 0.2, "lichen": 0.2,
                  "tile_m": 0.7}})"},
    {"veach:bush", "veach:plant@1", "A round shrub: many stems from the ground, dense oval leaves",
     R"({"height_m": 1.4, "crown": "spherical",
         "trunk": {"radius": 0.03, "taper": 0.9, "flare": 0.0, "curve_v": 20, "sides": 6, "segments": 4},
         "levels": [
           {"count": 9, "start": 0.0, "length": 0.9, "angle": 40, "angle_v": 20, "curve": -20, "curve_v": 30,
            "radius": 0.8, "sides": 4, "segments": 5},
           {"count": 8, "start": 0.2, "length": 0.5, "angle": 50, "curve_v": 30, "sides": 3, "segments": 3}],
         "leaves": {"count": 22, "shape": "oval", "size_m": 0.09, "aspect": 0.6, "angle": 55, "roll": 50,
                    "color": [0.07, 0.15, 0.03], "color_tip": [0.12, 0.2, 0.04]},
         "bark": {"color": [0.2, 0.15, 0.11], "ridges": 3, "depth": 0.4, "tile_m": 0.3}})"},
    {"veach:fern", "veach:plant@1", "A fern: a rosette of arching pinnate fronds",
     R"({"height_m": 0.08, "crown": "cylindrical",
         "trunk": {"radius": 0.25, "taper": 0.5, "sides": 6, "segments": 1},
         "levels": [],
         "leaves": {"count": 12, "shape": "frond", "size_m": 0.9, "size_v": 0.25, "aspect": 0.32, "angle": 35,
                    "bend": 70, "segments": 6, "arrangement": "tips", "roll": 15, "normals": 0.4, "lobes": 30,
                    "color": [0.05, 0.14, 0.03], "color_tip": [0.12, 0.22, 0.04]},
         "bark": {"color": [0.1, 0.1, 0.05], "ridges": 0, "tile_m": 0.1}})"},
    // ---- Alien plants ----------------------------------------------------------------------------------------
    {"veach:alien_spiral", "veach:plant@1", "Alien: helical coiled stems carrying ring-shaped violet leaves",
     R"({"height_m": 7, "crown": "tend_flame",
         "trunk": {"radius": 0.03, "taper": 0.9, "flare": 0.8, "curve": 200, "twist": 720, "curve_v": 10,
                   "sides": 10, "segments": 40},
         "levels": [
           {"count": 14, "start": 0.3, "length": 0.45, "angle": 70, "curve": 300, "twist": 500, "curve_v": 20,
            "radius": 0.6, "sides": 6, "segments": 24}],
         "leaves": {"count": 9, "shape": "ring", "size_m": 0.3, "aspect": 1.0, "angle": 60, "bend": 30,
                    "segments": 2, "color": [0.22, 0.04, 0.3], "color_tip": [0.5, 0.15, 0.55], "roughness": 0.35},
         "bark": {"color": [0.08, 0.06, 0.12], "ridges": 16, "depth": 0.5, "plates": 0.0, "lichen": 0.4,
                  "lichen_color": [0.3, 0.1, 0.4], "tile_m": 0.3}})"},
    {"veach:alien_bulb", "veach:plant@1", "Alien: swollen succulent stems ending in glowing cyan pods",
     R"({"height_m": 3.2, "crown": "inverse",
         "trunk": {"radius": 0.09, "taper": 0.6, "flare": 0.3, "bulge": 0.6, "bulges": 3, "curve_v": 15,
                   "sides": 14, "segments": 18},
         "levels": [
           {"count": 7, "start": 0.4, "length": 0.55, "angle": 45, "curve": 50, "gravity": 0.6, "bulge": 0.8,
            "bulges": 2, "radius": 0.7, "sides": 10, "segments": 12}],
         "leaves": {"count": 3, "shape": "round", "size_m": 0.45, "aspect": 1.0, "angle": 15, "bend": -40,
                    "segments": 3, "arrangement": "tips", "normals": 0.8, "color": [0.05, 0.4, 0.45],
                    "color_tip": [0.4, 0.9, 0.85], "glow": 2.0, "roughness": 0.3},
         "bark": {"color": [0.12, 0.22, 0.2], "ridges": 12, "depth": 0.3, "plates": 0.0, "lichen": 0.5,
                  "lichen_color": [0.4, 0.6, 0.2], "tile_m": 0.5, "roughness": 0.45}})"},
    {"veach:alien_fan", "veach:plant@1", "Alien: tall whip stems with orange fan-leaves in whorls",
     R"({"height_m": 6, "crown": "cylindrical",
         "trunk": {"radius": 0.012, "taper": 0.7, "flare": 1.2, "curve": 30, "curve_v": 20, "sides": 8,
                   "segments": 20},
         "levels": [
           {"count": 6, "start": 0.5, "length": 0.4, "angle": 30, "curve": 40, "curve_v": 20, "gravity": 0.3,
            "radius": 0.7, "sides": 5, "segments": 10}],
         "leaves": {"count": 20, "shape": "fan", "size_m": 0.8, "aspect": 1.0, "angle": 80, "bend": 25,
                    "segments": 2, "arrangement": "whorls", "start": 0.4, "color": [0.45, 0.12, 0.02],
                    "color_tip": [0.8, 0.45, 0.05]},
         "bark": {"color": [0.25, 0.12, 0.06], "ridges": 20, "depth": 0.6, "lichen": 0.0, "tile_m": 0.2}})"},
    {"veach:alien_tendril", "veach:plant@1", "Alien: a weeping canopy of red spike-leaved tendrils",
     R"({"height_m": 8, "crown": "spherical",
         "trunk": {"radius": 0.05, "taper": 0.7, "flare": 1.5, "bulge": 0.2, "bulges": 5, "curve_v": 30,
                   "twist": 200, "sides": 12, "segments": 16},
         "levels": [
           {"count": 10, "start": 0.55, "length": 0.5, "angle": 75, "curve": 60, "curve_v": 30, "radius": 0.6,
            "sides": 7, "segments": 10},
           {"count": 8, "start": 0.3, "length": 1.1, "angle": 30, "gravity": -3.0, "curve_v": 15, "twist": 300,
            "sides": 3, "segments": 12}],
         "leaves": {"count": 24, "shape": "spike", "size_m": 0.4, "aspect": 0.3, "width": 0.3, "angle": 25, "bend": -20,
                    "color": [0.35, 0.02, 0.03], "color_tip": [0.9, 0.3, 0.1], "glow": 0.4},
         "bark": {"color": [0.06, 0.05, 0.05], "ridges": 5, "depth": 1.0, "plates": 0.8, "lichen": 0.3,
                  "lichen_color": [0.5, 0.1, 0.05], "tile_m": 0.6}})"},
    // ---- Rocks -----------------------------------------------------------------------------------------------
    {"veach:boulder", "veach:rock@1", "A weathered round boulder with moss on top",
     R"({"size_m": 1.2, "scale": [1.0, 0.72, 0.9], "facets": 10, "facet_depth": 0.25, "roundness": 0.4,
         "noise": 0.12, "noise_scale": 1.6, "detail": 0.03, "moss": 0.45, "color": [0.3, 0.29, 0.27],
         "color2": [0.2, 0.19, 0.18], "scan": "quixel/mossy_rock_rmrlcip0_2k"})"},
    {"veach:chipped", "veach:rock@1", "A sharp-edged chipped rock (granite-like facets)",
     R"({"size_m": 1.0, "scale": [1.0, 0.85, 0.75], "facets": 30, "facet_depth": 0.45, "roundness": 0.02,
         "noise": 0.06, "noise_scale": 2.5, "detail": 0.025, "ridged": 0.5, "color": [0.36, 0.34, 0.32],
         "color2": [0.18, 0.17, 0.17], "grit": 0.8, "scan": "quixel/Rock_Rough_xffjccg_2K_surface_ms"})"},
    {"veach:strata", "veach:rock@1", "A layered sandstone block: tilted strata, eroded lips",
     R"({"size_m": 1.6, "scale": [1.0, 0.7, 0.85], "facets": 14, "facet_depth": 0.3, "roundness": 0.08,
         "noise": 0.07, "detail": 0.03, "strata": 1.0, "strata_count": 7, "strata_tilt": 12, "banding": 0.8,
         "color": [0.5, 0.3, 0.17], "color2": [0.32, 0.17, 0.1]})"},
    {"veach:pebble", "veach:rock@1", "A smooth river pebble",
     R"({"size_m": 0.15, "scale": [1.0, 0.45, 0.75], "facets": 0, "noise": 0.03, "noise_scale": 1.0,
         "resolution": 24, "grit": 0.2, "color": [0.4, 0.39, 0.37], "color2": [0.25, 0.25, 0.26],
         "roughness": 0.55})"},
    {"veach:alien_crystal", "veach:rock@1", "Alien: a dark host rock bristling with glowing crystal spikes",
     R"({"size_m": 0.9, "scale": [1.0, 0.6, 0.9], "facets": 14, "facet_depth": 0.3, "roundness": 0.1,
         "spikes": 9, "spike_length": 1.6, "spike_sharpness": 120, "resolution": 64, "color": [0.08, 0.06, 0.12],
         "color2": [0.3, 0.15, 0.5], "glow": 1.5, "glow_color": [0.4, 0.2, 1.0], "roughness": 0.3})"},
    {"veach:alien_ridged", "veach:rock@1", "Alien: a ridged, porous red outcrop",
     R"({"size_m": 1.4, "scale": [0.8, 1.2, 0.8], "facets": 6, "roundness": 0.3, "noise": 0.35,
         "noise_scale": 2.2, "ridged": 1.0, "octaves": 6, "cavity": 1.0, "color": [0.45, 0.12, 0.06],
         "color2": [0.12, 0.05, 0.05], "moss": 0.3, "moss_color": [0.6, 0.55, 0.1]})"},
    // ---- Ground cover ----------------------------------------------------------------------------------------
    {"veach:meadow", "veach:grass@1", "A clump of meadow grass", R"({})"},
    {"veach:dry_grass", "veach:grass@1", "A tall dry grass tuft",
     R"({"cards": 9, "height_m": 0.7, "lean": 0.4, "color": [0.25, 0.2, 0.08], "color_tip": [0.5, 0.42, 0.22],
         "blades": 12, "blade_width": 0.35})"},
    {"veach:meadow_blades", "veach:blades@1",
     "A tile of meadow grass: dense geometric blades in patches (bare, short, wild and tall, dry, lush, flowering)",
     R"({"bare": 0.1, "wild": 0.6, "flowers": 0.5, "flower_color": [0.85, 0.6, 0.05], "dry": 0.6,
         "color_dry": [0.3, 0.24, 0.07]})"},
    {"veach:tall_blades", "veach:blades@1", "A tile of tall, sparse field grass",
     R"({"density": 36, "height_m": 0.85, "width_m": 0.022, "lean": 0.45, "color": [0.05, 0.1, 0.02],
         "color_tip": [0.2, 0.21, 0.06], "color_dry": [0.3, 0.25, 0.1], "dry": 0.6, "bare": 0.15, "wild": 0.3,
         "flowers": 0.25, "flower_color": [0.8, 0.75, 0.6]})"},
    {"veach:alien_blades", "veach:blades@1", "Alien: a tile of wide, soft, rounded blades in a palette hue",
     R"({"density": 70, "height_m": 0.6, "height_v": 0.3, "width_m": 0.07, "lean": 0.6, "tip": 0.7, "ground": 0.1,
         "color": [0.08, 0.02, 0.1], "color_tip": [0.32, 0.1, 0.38], "color_dry": [0.1, 0.3, 0.38], "dry": 0.5,
         "translucency": 0.45, "roughness": 0.5, "bare": 0.2, "wild": 0.5, "flowers": 0.45,
         "flower_color": [0.95, 0.35, 0.12]})"},
    {"veach:alien_stalks", "veach:grass@1", "Alien: glowing-tipped stalks",
     R"({"cards": 8, "height_m": 0.5, "lean": 0.1, "curl": 0.6, "style": "stalks", "blades": 6,
         "color": [0.15, 0.05, 0.25], "color_tip": [0.3, 0.9, 1.0], "glow": 1.0})"},
}};

}  // namespace

std::span<const Preset> presets() {
    return builtin_presets;
}

const Preset* find_preset(std::string_view id) {
    const auto it = std::ranges::find(builtin_presets, id, &Preset::id);
    return it == builtin_presets.end() ? nullptr : &*it;
}

}  // namespace veach::nature

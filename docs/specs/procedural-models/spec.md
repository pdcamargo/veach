# Procedural models: plants, rocks and ground cover

**Status:** Implemented (prototype, VCH-152; the plant lab VCH-163; holding still and reading green VCH-204)
**Area:** nature | runtime | render | apps
**Owner:** dev lead

## Summary

Trees, bushes, palms, ferns, alien flora, rocks and ground cover generated from a generator id, parameters and a seed,
the same bits on every platform, drawn by adding a `ProceduralModel` component to an entity. A plant lab shows them
side by side, lit, and rebuilds them when their parameters change.

## Motivation

The owner wants vegetation and rocks from parameters, Earth-like and alien, generated once from the seed and cached
per galaxy, beautiful up close and cheap in bulk (VCH-152, VCH-153, VCH-163). Biomes already declare scatter items as
generator ids with parameters ([ADR 0103](../../adr/0103-biomes-and-terrain-features.md)); this is what those ids
resolve to. Decision and survey: [ADR 0117](../../adr/0117-procedural-nature-parametric-skeletons.md),
[research](../../research/vegetation-and-rocks.md).

## Requirements

- MUST generate a model (materials, LOD chain, branch hierarchy, bounds) from a generator id, a JSON object of
  parameters and a 64-bit seed, with the same bits on macOS and Windows (canonical tier, ADR 0043).
- MUST validate parameters: unknown keys, wrong types and out-of-range values fail with `nature.invalid_params`, the
  parameter's path and the fix; unknown generators with `nature.unknown_generator` and the closest id.
- MUST key models by a canonical hash of the generator id, the resolved parameters and the seed, so equal requests
  share a model and its meshes.
- MUST give each model at least three LODs whose triangle counts do not grow.
- MUST draw a model on any entity with a `ProceduralModel` (Scriptable: C++, Luau and MCP alike) through the MeshStore,
  and report its key, triangles and any error in `ProceduralModelInfo`.
- MUST let a material name a scan (textures under the local assets) and fall back to its procedural look without it.
- Cards MUST hold still and read green ([ADR 0133](../../adr/0133-foliage-that-holds-still-and-reads-green.md)): their
  coverage filtered by the pixel's footprint in every alpha test (a scan's coverage-keeping mips; grass blades merging
  in pairs and leaf lobes and teeth fading into their average width where the pixel cannot hold them), leaf normals
  on the viewer's side of the card whichever side is seen (the crown's lean kept), and leaves and blades letting light
  through (`SurfaceSample::transmission`: the sun and the sky's diffuse light from the far side).
- SHOULD let a game register its own generators and override presets key by key.
- The plant lab MUST lay out a specimens file, rebuild when it changes, and orbit a focus under the physical sky with
  sun shadows and temporal AA.

## API sketch

```cpp
// engine/nature (canonical)
auto model = veach::nature::builtin_generators().generate("veach:plant@1", params, seed);  // Result<Model>
std::uint64_t key = *veach::nature::builtin_generators().key("veach:plant@1", params, seed);
std::uint64_t h = veach::nature::model_hash(*model);
// runtime
engine.import<veach::NatureModule>();
entity.set(veach::ProceduralModel{.preset = "veach:oak", .params = R"({"height_m": 9})", .seed = "7"});
veach::services(world).get<veach::NatureModels>().generators().add({...});  // a game's generator
```

```lua
e:set(c.ProceduralModel, { preset = "veach:alien_spiral", generator = "", params = '{"leaves": {"shape": "fan"}}', seed = "3", lod = 0 })
```

CMake: `veach_add_nature_materials(<target>)` registers `NatureBark`, `NatureLeaf`, `NatureGrass` and `NatureRock`.

## Acceptance criteria

- **nature.AC1** — Every built-in preset generates a model whose hash is committed and equal on the macOS gate and on
  Windows CI; generating twice gives the same bits.
- **nature.AC2** — A misspelled key, an out-of-range value, an unknown choice and an unknown generator fail with the
  path and a did-you-mean.
- **nature.AC3** — Parameters spelled with their defaults share the key of empty parameters; another seed or value
  changes it; presets merge key by key.
- **nature.AC4** — Every preset's LODs are valid runtime meshes with non-increasing triangle counts, and their branch
  indices point into the hierarchy.
- **nature.AC5** — Two entities with the same `ProceduralModel` draw the same mesh; a different seed or LOD draws
  another; a bad parameter draws nothing and reports the error. The plant lab starts headless and generates every
  specimen of its default file.
- **nature.AC6** — A card of forty grass blades 60 m away (half a pixel a blade) is as much grass as up close (within
  35 %), and stays within 30 % of its mean as the camera moves by eighths of a pixel (it swung from 0.12 to 0.23 of the
  card, 20 % below and above, with every blade drawn) (`tests/foliage_tests.cpp`).
- **nature.AC7** — A leaf card whose normals lean away from the camera (the crown's far side) shades within 25 % of
  one leaning toward it and stays green; lit from behind, a leaf is over 1.3 times as bright as an opaque sheet of its
  color (`tests/foliage_tests.cpp`).
- **nature.AC8** — A model made on a job (`NatureModels::prefetch`, VCH-196) has the model hash, LOD meshes (indices,
  slots, meshlets, vertices) and materials of the one `get()` makes without it; asking twice makes it once.
- **nature.AC9** — World variety (VCH-227): a `lying` plant rests on the ground along +X, centered; `color_v` gives a
  rock's seeds different tints and none without it (its parameters, key and model unchanged); `veach:mushroom@1` makes a
  cluster of `count` caps above the ground.

## Out of scope

- LOD selection and draw distances in the renderer (VCH-139); octahedral impostors (VCH-180); wind (VCH-181).
- Per-species translucency (a `translucency` parameter): models are hashed with their materials, so it comes with a
  generator version; photo mode's transmission (VCH-204's follow-up).
- Rocks with overhangs, arches and formations from an SDF (VCH-182); other growth models: space colonization and a
  Luau skeleton hook (VCH-183).
- The disk cache and background generation (VCH-153); the scatter engine (VCH-159).

## Open questions

None.

## Links

- ADRs: [0117](../../adr/0117-procedural-nature-parametric-skeletons.md), [0103](../../adr/0103-biomes-and-terrain-features.md), [0072](../../adr/0072-runtime-meshes.md), [0113](../../adr/0113-features-are-reusable-components.md)
- Backlog: VCH-152, VCH-153, VCH-159, VCH-163, VCH-180 to VCH-183
- Guides: [procedural nature](../../guides/procedural-nature.md)
- Findings: [screenshots and numbers](../../research/spikes/vegetation/README.md)

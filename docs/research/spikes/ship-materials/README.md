# Ship materials (VCH-230)

From the owner's playtest ([feedback](../../../playtest/2026-11-30-b-feedback.md)): hulls with more interest, as in
the owner's [NMS concept sheet](../../references/ships/nms_ship_concepts.png): metallic paint, color variation
through masks, decals, shiny dark glass. Visual tier only: no part, record or mesh hash moved.

## What changed

- **Palettes in linear terms.** The old palettes were picked as if they were sRGB: a linear 0.2 grey reads as a light
  grey in daylight, so most industrial ships came out pale. Industrial is now oranges, reds, olives, mints, teal and
  gunmetal with cream, near-black, olive and tan secondaries; sleek keeps its glossy reds, blues, greens, golds,
  black, white and silver, darkened to read as saturated.
- **Masks.** A third pattern, blocks of panels in the secondary (3 by 2 panel groups); accent pinstripe pairs along a
  few panel rows (`stripes`); per-panel roughness variation; a few bare brushed-metal panels on worn hulls.
- **Decals** (`decals`, `livery`): on a few panels a two-digit stencil number, a double chevron, a triangle insignia
  with a bar, or a yellow and black hazard bar, in the accent (or black or cream where the accent doesn't contrast).
  They stand upright on flanks, read from behind on flat tops, are skipped on sloped and curved faces, and read the
  same way round on a mirrored part. At most 0.85 m tall, so they don't wrap round curved sleek hulls.
- **Wear and grime.** Chips to primer with bare metal at their edges, scratch streaks in the paint's roughness, grime
  dulling the metal.
- **Glass.** Near-black (`glass`, a tint per style), dielectric, roughness 0.035: it reads by its reflections, like
  the concept sheet's cockpits. The old glass was a grey-blue half-metal that read as paint from a distance.
- **Emissive accents.** About a fifth of the grille panels (the dark region) carry a small lit strip in the paint's
  emissive color.
- The hull material's data: the panel size moved into custom0.y beside the region and a livery byte, freeing
  custom0.w for the accent color (stripes and decals on the hull need it).

## Screenshots

| Before | After |
|---|---|
| ![before sheet](before_sheet.jpg) | ![after sheet](after_sheet.jpg) |
| ![before fighter](before_fighter_industrial.jpg) | ![after fighter](after_fighter_industrial.jpg) |

Close-ups: [industrial hauler](after_hauler_industrial.jpg), [its flank's numbers](after_hauler_side_decals.jpg),
[sleek shuttle and its glass](after_shuttle_sleek.jpg); in the slice under rain clouds:
[the default shuttle landed](slice_shuttle_landed.jpg).

## Left

- Decals skip curved and sloped faces; the sleek hulls (big curved panels) get few. Projected decals in the part's
  own space (a decal per part from its seed) would place them anywhere; that needs the part's seed in the material
  (per-instance material data, VCH-213).
- No clearcoat lobe in the BRDF: glossy paint is a low roughness and a little metallic, not a coat over a base.
- Wear follows panel seams and noise, not convex edges (ADR 0138: a per-vertex wear channel waits for a wider
  vertex, VCH-213).
- Larger livery shapes (a band along the whole flank, a nose cap in the accent) need the part's role (hull, wing,
  pod) in the material.

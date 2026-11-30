# 0138: Ship parts after SP-ship-1: size class in the part, envelopes checked not clamped, parts.* errors, paint per material

Date: 2026-11-30

## Status

Accepted. Amends [0134](0134-ships-are-records-of-generated-parts-at-sockets.md) decisions 2, 3, 6 and
[0135](0135-ship-parts-are-lofted-hard-surface-sections.md) decisions 2, 4 and 8, as built and measured by SP-ship-1
(VCH-206, [findings](../research/spikes/ship-1/README.md), [spec](../specs/ships/spec.md)). Everything else in both
stands.

## Context

SP-ship-1 built `engine/parts`, the ship part generators, `space:ship@1` and the ship lab. Five places where building
it showed a better or a necessary choice than the ADRs wrote:

1. 0134 says a part "is generated for its socket's size and envelope". Then a part's mesh key depends on the socket it
   sits in, and a wing moved to another hull (an item, decision 9) changes shape and key, which is what decision 4 and
   the spike's criterion 5 rule out.
2. 0134 names the validation errors `ship.socket_mismatch`, `ship.part_overlap`, `ship.missing_part`. Sockets, fit,
   symmetry and overlap are `engine/parts`' checks, for any assembly (a rover, a base module), and the engine may not
   name the toolbox (0042).
3. 0135 bakes edge curvature and cavity per vertex. The renderer's vertex is 48 bytes (position, normal, tangent, uv)
   with no spare channel, and a wider vertex is a renderer change of its own.
4. 0135 draws greebles as instances of a kit. The renderer's runtime meshes have no sub-instances; instancing them
   means an entity per vent.
5. 0135 rides paint "in the instance's material data". `RuntimeMeshInstance` names a mesh whose slots name materials;
   there is no per-instance material data.

## Decision

1. **A part's size class is one of its parameters (`size`)**, filled from the socket when a record leaves it out and
   written explicitly by `space:ship@1`. A part fits a socket of its kind and exactly its size (`parts.socket_mismatch`
   otherwise). **The envelope is not a generation input**: the ship generator chooses parameters that fit, and the
   assembler warns when a part's bounds leave its socket's envelope. The mesh key is the generator id, the resolved
   parameters (size included) and the seed: a part keeps its key on any socket of its kind and size.
2. **Assembly errors are `parts.*`** (`parts.unknown_socket`, `parts.socket_mismatch`, `parts.missing_part`,
   `parts.part_overlap`, plus `parts.unknown_generator`, `parts.invalid_params`, `parts.invalid_part`); the toolbox
   adds `ship.invalid_record` for what only a ship record has (type, style, tiers, uniques, sets). A missing cockpit is
   `parts.missing_part` on the hull's required `cockpit` socket, with the generators that fit in the hint.
3. **Wear comes from the panel layout, not per-vertex curvature**: `ShipHull` chips paint to primer along panel seams
   and with object-space noise, and dirt from facing down and the seams. A per-vertex wear channel waits for a vertex
   format that has room (backlog).
4. **Greebles are small sections baked into the part's LOD 0 and 1** (`Section::max_lod`), meshed by the same mesher.
   Instancing them is a later optimization once the renderer has sub-instances; they are a few hundred triangles per
   part today.
5. **Paint is a set of materials per paint** (one `ShipHull` per region), and the drawn mesh is the part's built mesh
   with those materials (one MeshStore mesh per part, mirror, LOD and paint; the geometry is built once). Meshes and
   keys stay shared and paint-free in `engine/parts`; only the GPU copy is per paint. Per-instance material data
   replaces this when the renderer grows it.
6. **Seams around a section follow its profile points**: the around coordinate (v) is the share of each ring's
   perimeter times the middle ring's, so panel lines run straight along tapering noses instead of spiralling.

## Consequences

- Items are stable: a part record alone fixes its mesh, wherever it is fitted. A hull that wants bigger wings has
  bigger sockets, and the item must match.
- A record can hold a part that sticks out of its envelope; it is a warning, and overlaps between parts stay errors.
- Many differently painted ships of the same parts cost GPU memory per paint (measured small: tens of thousands of
  triangles per ship), not per ship.
- **Reopen if** fleets of differently painted ships show up in GPU memory, or a review asks for wear on convex edges
  that seams cannot give.

## Alternatives considered

- **Parts generated for their socket's envelope** (0134 as written): keys per socket, items that change shape when
  moved.
- **`ship.*` codes raised from the engine**: names the toolbox in the engine (0042).
- **A 64-byte vertex now**: touches every renderer path for a wear look the panels already carry.

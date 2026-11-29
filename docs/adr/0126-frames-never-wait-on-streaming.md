# 0126: Frames never wait on streaming: job priorities, background builds, windowed runs take what is done

Date: 2026-11-29

## Status

Accepted. Amends [0073](0073-job-system-enkits.md) (the job system) and how streaming collects its jobs
(ADR [0053](0053-terrain-density-field.md), [0124](0124-scatter-as-data-in-tiers.md)). Spec:
[job system](../specs/job-system/spec.md) (`jobs.AC7`); findings: [performance pass](../research/spikes/perf/README.md).

## Context

The performance pass (VCH-170) measured the slice at 7 to 16 fps on the ground and in low flight with 16 of 18
cores idle. Three causes, all about waiting:

- Every job ran at one priority. A thread waiting on a job (the main thread on a short `parallel_for`) ran whatever
  job enkiTS handed it meanwhile: a 10 to 50 ms chunk-meshing or classification job of another system. Half the
  main thread's time in low flight was other systems' streaming jobs run inside its waits.
- Streaming collected its jobs a frame later by waiting for all of them (terrain chunks, scatter cells and
  canopies), so one slow job held the frame. The weather maps for the clouds were rebuilt on the extract thread.
- Terrain classification ran inside the LOD selection, level by level, when a moving viewer first needed a box.

## Decision

1. **Job priorities.** `JobPriority` on a `TaskGroup`: `normal` (the frame's work, physics), `soon` (needed within
   frames: prefetches, shore bakes), `streaming` (jobs of milliseconds collected an update later: chunk meshing,
   scatter cells, canopies), `background` (may span frames: weather maps, field bakes). Four enkiTS priorities. A
   `parallel_for` runs at its caller's priority (the main thread's: normal). A thread waiting runs only jobs at its
   own priority or above; waiting on a lower-priority job, it runs its own priority's jobs and yields.
   `TaskGroup::done()` polls without blocking.
2. **Windowed runs take what is done; headless runs wait.** Terrain chunk jobs and scatter placements and canopies
   are collected when finished in a windowed run (the platform is not headless); a headless run waits for the last
   update's jobs, as before, so what it draws after n frames never depends on timing (goldens, recordings). Same
   for the clouds' weather maps: built on a background job, installed a fixed number of extractions later; headless
   waits for a late one, windowed keeps the old map.
3. **Prefetch pure functions.** A box's class and a LOD0 chunk's mesh are functions of the key and the edits: a
   `soon` job classifies ahead of each moving viewer, and meshes colliders a second along each probe's path, into
   caches merged between updates. A cache changes how long a step takes, never what it computes; canonical results
   (collider hashes, the landing hash) are unchanged.

## Consequences

- Determinism tiers (ADR 0043) are untouched: canonical work is still a function of the seed, the input and the
  steps; only visual streaming in windowed runs depends on timing, as frame pacing always did.
- A windowed recording that collides with a scatter-promoted instance whose cell landed later than it would have
  headless may replay differently (promotion follows placement). Rare: cells near the viewer are placed first.
- New work that can take milliseconds must pick a priority; `normal` is only for work the frame waits on.
- Superseding the single-priority rule of ADR 0073 needs no API change for existing callers (`normal` is the
  default).

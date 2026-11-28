# 0107: Auto-exposure adapts to darkness as an eye does, by default; bloom's glare stays close to its source

Date: 2026-11-28

## Status

Accepted. Amends [0082](0082-amendments-from-sp-14.md) (metering rules), [0091](0091-space-backdrop.md) (the
backdrop's boost), [0099](0099-bloom.md) (bloom's spread) and [0102](0102-reflected-light.md) decision 7 (exposure
unchanged). The default look is the owner's decision (2026-11-28); the model and its numbers are the dev lead's.
Spec: [dark adaptation](../specs/dark-adaptation/spec.md), backlog VCH-165,
[findings](../research/dark-adaptation/README.md).

## Context

ADR 0102's findings left two looks to the owner. Auto-exposure (0082) brings any scene within EV100 -4 to 18 to mid
grey, so the slice's moonlit night side (its moon gives 8.5 lux) looks like dusk, a long exposure; and its moon's
planet-lit side (metered EV100 5.8, the crescent beside it about 9.5 stops brighter) shows nearly as bright as the
crescent: metering is the frame's dark majority, and the highlight term (the brightest 1 % of the metered pixels, at
most 2 stops of pull, 0099) never sees a crescent under 1 % of the disk. The owner decided that how darkness looks is
a creator setting whose default is an eye's limited adaptation: a moonlit night reads as night, earthshine is faint,
caves still adapt enough to see.

The owner also found the glow around the sun and the moon "a gigantic light ring", unlike photographs or No Man's
Sky. Bloom (0099) spread equal energy over every octave from 2 pixels of 1080 out to 12 % of the height (a 1/r²
glare, the eye's at wide angles). The display shows 16.5 stops (AgX), and the sun, clipped to the fp16 maximum at a
night or space exposure, stands about 12 stops over white: even the widest octave's share of 4 % of it showed, a disk
of light a quarter to a third of the frame wide.

## Decision

1. **`DarkAdaptation` on a camera** (`veach/render/scene.hpp`, Scriptable; no component: the defaults): `mode`
   (`limited` by default, or `full`), `knee_ev100` 8, `strength` 0.4, `max_stops` 4.5, `mesopic` 1,
   `highlight_percent` 0.9995, `highlight_max_pull` 2. `RenderView::dark_adaptation` carries it; it acts only with
   auto-exposure (a fixed exposure and photo mode ignore it). `full` is the exposure and image of before.
2. **The adaptation curve** (`exposure_resolve`, `shaders/exposure.slang`): from the exposure full adaptation picks
   (the metered EV less the compensation, clamped to the range), the target is raised by `strength` of each stop below
   `knee_ev100`, at most `max_stops`. It follows the low-light key value of Krawczyk, Myszkowski and Seidel (2005),
   the brightness an eye gives its adaptation level, normalized to daylight, within half a stop: a scene averaging
   10 nits shows 1.1 stops darker (theirs 0.8), 0.8 nits 2.5 (2.1), 0.3 nits 3.1 (2.9), 0.02 nits 4.5 (4.2). A scene
   adapted at or above EV100 8 (about 30 nits: a dim room) is unchanged. Darkness (nothing above the histogram's
   floor: deep space, the backdrop alone) keeps the floor: no surface to show darker, and stars are points an eye
   still sees.
3. **A small highlight counts.** In limited mode the highlight term keeps the brightest 0.05 % of the metered pixels
   unclipped (not 1 %), pulling at most 2 stops as before. An eye looks at a crescent and adapts toward it; a light
   meter averages a small bright area away. The curve and the highlight do not add up: the darker of the two wins, so a
   cave's opening, which already pulls 2 stops, keeps the exposure of before.
4. **The space backdrop's boost follows full adaptation.** 0091 fades its boost where the sky's exposed luminance
   outshines it; under a darker exposure the whole Milky Way came back at the end of civil twilight. The resolve
   writes the stops limited adaptation adds beyond what full adaptation would pick (`state[4].x`); the composite
   computes the boost at that exposure, then the backdrop dims with the rest of the image.
5. **The rods' look** (`display.slang`): below 5 nits each pixel blends toward its scotopic luminance (V = Y (1.33
   (1 + (Y + Z) / X) - 1.68), Krawczyk et al.), scaled so white keeps its luminance and shown in their blue tint
   (1.05, 0.97, 1.27), by a rod share log-linear from 0 at 5 nits to 1 at 0.005 nits (CIE 191's mesopic range),
   times `mesopic`. Per pixel, so a lamp at night keeps its color while moonlit ground goes grey; reds darken, blues
   pale (Purkinje). The space backdrop's share of a pixel (radiance alpha, 0091) is left out.
6. **Bloom's glare stays close** (`Bloom::falloff`, `Bloom::source_max_stops`, `bloom.cpp`, `bloom.slang`): each
   octave of distance carries half the glow of the one inside it (falloff 1: a 1/r³ glare, the eye's core within a
   few degrees in Vos's glare spread function), so three quarters of it lie within 4 pixels of 1080, where 0099 put
   under a third; and a pixel more than 8 stops over AgX's white glows as one 8 stops over (its taps scaled down in
   the first downsample). Below that limit the glow is unchanged in kind: threshold-free, energy-conserving,
   screen-relative. `falloff = 0, source_max_stops = 0` is 0099's glow.
7. **`VEACH_EXPOSURE_REPORT=1`** logs every frame's adapted, target and metered EV100 for any app (category
   `exposure`), as SP-14's spike did for its own.

## Consequences

- The slice's moonlit night reads as night (3 stops darker than before), a crescent-lit one darker still (4.5); the
  twilight at the sun's -6 degrees is dusk with the first stars; the moon's planet-lit side is a faint ashen disk
  beside a thin bright crescent; SP-14's headlamp-lit cave is dark but readable (2.4 stops darker); its mouth, the
  day and the sunset keep their exposure. Side by side in the [findings](../research/dark-adaptation/README.md).
- A frame with a small, very bright area (0.05 % to 1 % of the metered pixels: a crescent, the slice's full moon in a
  twilight sky) is exposed up to 2 stops toward it, which full adaptation did not do.
- Real-time goldens changed once with the tighter glare (mean FLIP 0.007 to 0.039, listed in the findings); no golden
  uses auto-exposure, so dark adaptation changes none.
- Cost: one thread's arithmetic in the exposure resolve, a few ALU per pixel in the display pass and a scale per tap
  in the first bloom downsample; no new pass.
- SP-14's spike starfield (`ResolvedSky::stars`) is metered and exposed physically, so it dims 4.5 stops beside a
  metered sun; the toolbox's backdrop keeps its own exposure.
- Revisit if: the owner wants a brighter night (a camera's `strength` or `mesopic`, or new defaults), a game needs
  temporal dark adaptation (an eye takes minutes to adapt to the dark; the speeds stay 0082's), or a scotopic blur and
  noise are wanted.

## Alternatives considered

- **A minimum adapted EV** (no adaptation below a floor): one number, but it crushes a cave lit at EV100 2 as hard as
  a moonless night, and it is a step, not a curve.
- **A glare veil in the meter** (adapt to the band plus a share of the frame's linear mean luminance, the
  Stiles-Holladay veil): physical for an eye looking near the sun, but a clipped sun dominates it, and any share that
  made earthshine faint turned the cave mouth's interior black.
- **A longer highlight pull** (3 or 4 stops with the small highlight): the crescent's disk fainter still, but the cave
  mouth's interior went near black (EV100 7.0 at 4) and the slice's full moon in a twilight sky darkened it 3 stops.
- **Bloom with a smaller radius only:** cuts the widest octaves but leaves a sun 12 stops over white glowing hard at
  every remaining one; the falloff and the source limit fix both the size and the strength.

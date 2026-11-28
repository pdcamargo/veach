# Dark adaptation and a tight glare

**Status:** Implemented
**Area:** render
**Owner:** dev lead (the default look: the product owner, decided 2026-11-28)

## Summary

How dark a dark scene looks is a creator setting on the camera, `DarkAdaptation`, and its default is an eye's
**limited** adaptation: auto-exposure no longer brings a moonlit night, a cave or a planet-lit moon up to mid grey,
and dim light loses its color to a blue grey as rods take over from cones. `full` keeps the long-exposure look of
before. With it, bloom's glare is tightened (most of it within a few pixels, a source's glow limited to what one
8 stops over white makes), so the sun and a moon wear a small glow instead of a ring a third of the frame wide.
Backlog VCH-165.

## Motivation

ADR 0102's findings: auto-exposure (ADR 0082) adapts fully to a moonlit night, so the slice's night side reads like
dusk, a long-exposure photograph; and the planet-lit side of a moon looks nearly as bright as its sunlit crescent. An
eye keeps a night dark and blue and earthshine faint. The owner's decision (2026-11-28): darkness is a creator
setting whose default is limited adaptation; caves must still adapt enough to see. The owner also found the glow
around the sun and the moon "a gigantic light ring", unlike real photographs or No Man's Sky: bloom (ADR 0099) spread
equal energy over every octave out to 12 % of the image height, and the sun clipped to the fp16 maximum stands about
12 stops over white, so even its widest octave showed.

## Requirements

- A camera MAY carry `DarkAdaptation { mode, knee_ev100, strength, max_stops, mesopic, highlight_percent,
  highlight_max_pull }` (Scriptable); without it a camera has the defaults: `limited`, 8, 0.4, 4.5, 1, 0.9995, 2.
- Under auto-exposure in `limited` mode, a target exposure below `knee_ev100` MUST be raised by `strength` of each stop
  under the knee, at most `max_stops`, from the exposure full adaptation would choose (after its range clamp); the
  highlight's pull (ADR 0082, 0099) and this shortfall MUST NOT add up: the darker of the two wins. A frame with
  nothing metered (deep space, the backdrop alone) MUST keep the floor.
- The space backdrop's boost (ADR 0091) MUST follow the exposure full adaptation would pick, and the backdrop then
  dim with the rest of the image, so a darker twilight does not bring the whole Milky Way back.
- In `limited` mode the highlight term (ADR 0082) MUST keep the brightest `1 - highlight_percent` of the metered
  pixels unclipped, darkening the exposure by at most `highlight_max_pull` stops: an eye adapts to the bright area it
  looks at (a crescent beside its planet-lit side) where a light meter averages a small one away.
- A scene whose full-adaptation exposure is at or above the knee, and whose brightest 0.05 % does not clip, MUST look
  as before.
- `full` MUST reproduce the exposure and the image of before this setting.
- In `limited` mode the display MUST blend each pixel toward the rods' view (scotopic luminance in a blue tint, white
  keeping its luminance) by its rod share: 0 at 5 nits and above, 1 at 0.005 nits and below, log-linear between
  (CIE 191's mesopic range), times `mesopic`. The space backdrop's share of a pixel MUST be left out (its own exposure
  is a creator setting, ADR 0091).
- A fixed exposure (no auto-exposure) and photo mode MUST ignore the setting.
- Bloom MUST put most of its glow near the source: each octave of distance carries 2^-`falloff` of the glow of the one
  inside it (`Bloom::falloff`, default 1: the eye's 1/r^3 glare core), and a pixel more than `source_max_stops`
  (default 8) over AgX's white MUST glow as one that bright. It MUST stay screen-relative and energy-conserving below
  that limit; a cave's opening MUST still read as light.
- The cost SHOULD stay within the display pass (a few ALU per pixel) and the exposure resolve (one thread).

## API sketch

```cpp
enum class DarkAdaptationMode : std::uint8_t { limited, full };
struct DarkAdaptation {     // on a camera entity, Scriptable, visual only
    DarkAdaptationMode mode = DarkAdaptationMode::limited;
    float knee_ev100 = 8.0f;  // adapted EV100 below which adaptation falls short
    float strength = 0.4f;    // the share of each stop under the knee the image stays darker
    float max_stops = 4.5f;   // the most it stays darker
    float mesopic = 1.0f;     // how far dim pixels take the rods' look
    float highlight_percent = 0.9995f;  // the brightest 0.05 % of the metered pixels are kept unclipped...
    float highlight_max_pull = 2.0f;    // ...darkening the exposure by at most this (stops)
};
struct Bloom { float intensity = 0.04f; float radius = 0.12f; float falloff = 1.0f; float source_max_stops = 8.0f; };
```

```lua
camera:set(c.DarkAdaptation, { mode = "full" })                -- the long-exposure look of before
camera:set(c.DarkAdaptation, { strength = 0.25, mesopic = 0 }) -- a brighter night, keeping its colors
camera:set(c.Bloom, { falloff = 0, source_max_stops = 0 })     -- ADR 0099's wide glow
```

```sh
VEACH_EXPOSURE_REPORT=1 veach-slice ...   # log each frame's adapted, target and metered EV100 (category "exposure")
```

## Acceptance criteria

- **dark.AC1** — Under a uniform sky, limited adaptation matches a fixed exposure at the curve's EV100 for a night
  (metered -1.875: 1.475) and at the floor plus `max_stops` for a deep night (-6.875: 0.5); full matches the exposure
  of before (-2.875); darkness (nothing metered) keeps the floor (-4); daylight (metered 14.125) is the same in both
  modes (`tests/dark_adaptation_tests.cpp`).
- **dark.AC2** — In dim light (0.01 nits) the rods' look darkens a red and moves it toward blue, and brightens a blue;
  in daylight the image is unchanged by it.
- **dark.AC3** — By eye in the [findings](../../research/dark-adaptation/README.md): the slice's moonlit night (full
  and crescent moon) reads as night, the planet-lit side of its moon is faint next to the crescent, SP-14's cave is
  dark but readable, its mouth reads as light, a twilight is dusk with the first stars, the sun and the moon wear a
  tight glow, and daylight and deep space are unchanged.
- **dark.AC4** — A lamp 9 stops over a dim sky, covering 0.08 % of the image: limited adaptation exposes to keep it
  under white as far as its 2-stop pull goes (EV100 7.125), full adaptation ignores it (5.125).
- **bloom.AC6** — The chain's weights halve per octave with the default falloff (equal with 0), more than 70 % of the
  glow is within 4 pixels of 1080, and the chain is still screen-relative (`tests/dark_adaptation_tests.cpp`).

## Out of scope

- Temporal dark adaptation (an eye takes minutes to adapt to darkness, seconds to light): the adaptation speeds stay
  ADR 0082's.
- Loss of acuity at night (a scotopic blur) and noise.
- Lens flares, streaks and lens dirt.

## Links

- ADRs: [0082](../../adr/0082-amendments-from-sp-14.md), [0091](../../adr/0091-space-backdrop.md),
  [0099](../../adr/0099-bloom.md), [0102](../../adr/0102-reflected-light.md), [0107](../../adr/0107-limited-dark-adaptation-and-tight-glare.md)
- Backlog: VCH-165
- Findings: [docs/research/dark-adaptation/](../../research/dark-adaptation/README.md)

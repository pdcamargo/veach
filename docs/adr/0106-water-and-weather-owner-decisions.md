# 0106: Water and weather: tides in meters, no flooding yet, weather is data

Date: 2026-11-28

## Status

Accepted (the owner's decisions on the questions of the water, sky and weather study,
[docs/research/water-sky-weather-study.md](../research/water-sky-weather-study.md) section 9). Binds VCH-154 and VCH-155.

## Decision

1. **Tides keep real heights in meters at every scale**, taken from the physical records, timed by the scaled orbits,
   with a creator multiplier. A planet at s = 0.01 has tides a player can see, not 5 mm ones.
2. **No flooding for now.** Sealed interiors stay dry and dug holes below sea level don't fill (ADR 0054's static
   water stands). Flooding is a later gameplay module (VCH-164), so the water design keeps a seam for it.
3. **Weather is data, not gameplay.** The toolbox exposes canonical weather channels (wind, precipitation type and
   amount, storms, the forecast); each game decides their effects. Wind on flight and sails is the exception that is
   built in, as already planned.

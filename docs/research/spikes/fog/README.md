# Fog: findings (ADR 0150, VCH-227)

The slice planet at s = 0.1, seed 42, the meadow at latitude -0.9, longitude -121.2 (planet lab and slice, release,
Metal, 2560 x 1440).

| Shot | What it shows |
|---|---|
| [slice_dawn_forest_edge.jpg](slice_dawn_forest_edge.jpg) | `slice_dawn_fog.luau` at 06:29: layers of mist between the trees, a warm glow toward the low sun |
| [meadow_dawn.jpg](meadow_dawn.jpg) | the meadow at 06:30 from eye height: low mist over the grass, tree tops above it |
| [air_300m_dawn.jpg](air_300m_dawn.jpg) | from 300 m at 06:30: banks in the hollows, hills standing out, mist over the lake |
| [meadow_noon.jpg](meadow_noon.jpg) | noon: no fog (amount under 0.05), the picture as before |
| [turning_frame_diff.jpg](turning_frame_diff.jpg) | FLIP of two consecutive frames while the camera turns 0.25° a frame at dawn: geometry edges only, the fog's areas (sky, mid-ground) dark: no flicker |

- First version marched the fog in the air's slices: a seam at the horizon (rays over and under it have spans of
  hundreds versus tens of kilometers) and too few slices near the camera. Its own slices (30 km x w³) and optical depth
  stored per slice fixed both.
- One floor per view drowned the lake from 300 m in an opaque tan wall; thinning below the floor and giving way to
  haze between 1.5 and 5 km made it a mist with the far shore showing.
- GPU, the aerial-perspective pass: 0.42 ms with fog against 0.12 ms without (medians over 120 frames, the meadow at
  dawn, 75% render scale; approximate, machine load about 55).
- Measured fog amount at the meadow: 0.45 at 06:30 (humidity-scaled), 0.10 at 19:00, 0.03 at noon; floor 740 m.

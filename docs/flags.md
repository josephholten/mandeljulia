# Behaviour flags: Jan's heuristics against the alternatives

Every flag defaults to Jan's behaviour, so mj reproduces his images. This page records what
each alternative does to the picture and to the frame time, as measured with `mjbench`. It is
meant to inform the decision about which defaults to switch.

Set a flag per file (`"raymarch": {"normal": "escape"}`) or per run
(`mjrender --set raymarch.normal=escape`, `mjbench --set ...`).

## How it was measured

```sh
./build/release/mjbench bench/3d_*.json                                  # Jan's defaults
./build/release/mjbench --set raymarch.normal=escape bench/3d_*.json     # one flag changed
```

- AMD Radeon 780M (integrated, radeonsi), 1920×1080, one sample per pixel.
- Median GPU time of 10 frames (`GL_TIME_ELAPSED`), after 2 untimed frames.
- "Steps" is the mean number of march samples per ray, from the shader's own count.

Scenes (`bench/`):
- `3d_jan_default`: Jan's startup view.
- `3d_close`: the same object close up, with the surface filling the screen.
- `3d_rotated`: a view turned 45° into the c-plane.

## Results

Median ms per frame:

| Variant | `3d_jan_default` | `3d_close` | `3d_rotated` | steps per ray |
|---|---:|---:|---:|---:|
| Jan's defaults | 40.3 | 53.0 | 27.9 | 222 / 64 / 195 |
| `normal: escape` | 39.1 | 47.6 | 29.9 | same |
| `refine: bisect` | 53.3 | 94.9 | 33.0 | same |
| `normal: escape` + `refine: bisect` | 49.6 | 89.1 | 34.7 | same |
| `march: distance` | **16.9** | **20.2** | **14.0** | 20 / 19 / 17 |
| `shadows: false` | 37.6 | 47.3 | 26.7 | same |
| `mid_guard: false` | 39.4 | 54.6 | 27.0 | same |

## `raymarch.normal`: recommended to switch to `escape`

| `shading_limit` (Jan) | `escape` |
|---|---|
| ![](images/flags-close-jan.jpg) | ![](images/flags-close-escape.jpg) |
| ![](images/flags-default-jan.jpg) | ![](images/flags-default-escape.jpg) |

Jan's normal is the gradient of |z₁₆₀| at the hit, and his hit is the first sample that
stays *bounded*. Inside the set, z₁₆₀ sits on an attracting cycle, and which point of the
cycle it is decides the sign of the gradient. In Jan's startup view, for example, the cycle
near c ≈ −1.754 visits roughly −1.754, +1.32 and 0, so neighbouring regions get opposite
normals. Those regions are the large dark blotches: surfaces facing the light, shaded as if
facing away from it. (`escape_count` hits are always inside, so this affects every pixel.)

`escape` takes the gradient of |z_n| at the march's last *escaping* sample, about one step
outside the surface, where ∇|z_n| really points away from the set. The blotches disappear and
the shading follows the filament structure. It costs the same or less: one derivative orbit
per ray in either case.

## `raymarch.refine`: leave at `none`

![Jan's normal with bisection](images/flags-close-jan-bisect.jpg)
![escape normal with bisection](images/flags-close-escape-bisect.jpg)

Bisection between the last escaping and the first bounded sample places the hit to half a
pixel. That limit is new: originally there were always 10 halvings, i.e. 10⁻⁵, at twice the
cost. Every inside test runs all iterations, so it is still expensive: +25–80%.

- With Jan's normal (top), bisection turns the blotches into fine grain: the hit now samples
  the chaotic interior gradient at continuously varying points.
- With the `escape` normal (bottom), it is almost indistinguishable from no bisection. The
  normal is deliberately still taken at the march's last escaping sample. Right at the
  boundary the gradient varies below the pixel scale and would shade as noise.

The remaining "diamond" pattern along silhouettes comes from rays hitting or missing thin
filaments, not from step banding, so bisection cannot remove it.

## `raymarch.march`: keep `escape_count`; use `distance` as the preview while moving

![distance march](images/flags-default-distance.jpg)

The distance-estimate march needs a tenth of the steps and is 2–3× faster. It draws a
different object, though: the ε-neighbourhood {DE ≤ step} of the set. Jan's fixed-step march
mostly steps over thin filaments; this one shows them, fattened to the step size, so the
wings reach the screen edges, and the real slice (Im z₀ = Im c = 0) shows up as a thin sheet.
Neither is "the" set, which has no thickness there. The look is smoother and more sculptural.
Worth keeping as a style, and as the fast preview while the camera moves; Jan already lowers
quality while moving.

## `raymarch.mid_guard`: irrelevant by default

In `escape_count` mode a step is at most 1/75 < 0.02, so the guard never fires: same steps,
same image, same time. In `distance` mode it adds one orbit per long step for a few percent;
it rarely changes the image in these scenes.

## Also learned

- `raymarch.step` has **no effect** in `escape_count` mode for these scenes. A step is
  max(step, 1/(n + 75)), and the sample before a hit escapes with n < 125, so the second term
  always wins. (`step: 0.001` gives exactly the same step count.) It matters in `distance`
  mode (the hit threshold) and in Jan's preview step scaling.
- Shadows cost 7–11% at 24 steps.
- 2D for comparison: 5–6 ms at 500 iterations (Mandelbrot overview) and 27 ms at 2000
  iterations (seahorse valley) at 1080p.
- Not measured yet: how the 3D frame time splits into march, hit sample, normal and shadow.
  The hit sample runs all 500 iterations because it is inside, so it is a likely large share.
  A per-pass breakdown (timer queries around shader variants) is the next benchmark to add.

## `precision`: pairs of floats between 1e-3 and 1e-9

Not one of Jan's heuristics (he had no deep zoom), but measured the same way. A 2D view of
z² + c takes one of three paths by scale (`core/perturbation.hpp`, `slice_path`):

| Scale | Before | Now (native) | Web | 3D |
|---|---|---|---|---|
| ≥ 1e-3 | fp32 | fp32 | fp32 | fp32 at every scale, never a reference |
| 1e-9 … 1e-3 | perturbation + BLA, reference orbit in double-double on a thread | **pairs of floats**, no reference | perturbation + BLA, as before | |
| < 1e-9 | perturbation + BLA | perturbation + BLA | perturbation + BLA | |

Shallow views already drew in plain fp32 without a reference, so there was nothing to gain
above 1e-3. Just below it every pixel paid for perturbation: ~9× fp32's cost per iteration
(texture fetch, rebasing and rescaling tests, the BLA climb), where the precision needed is
only ~2⁻⁴⁴. Pairs of floats (hi + lo, error-free sums and fma products) iterate z² + c
directly at ~4× fp32.

Measured: spiral at the `2d_deep_spiral` point (2000 it), needle at c = −1.7688 − 0.0017i
(4000 it), and the tilted plane of `2d_tilted` at the spiral; median ms, two rounds.

| View | it/px | perturbation (before) | pairs (now) | speedup |
|---|---:|---:|---:|---:|
| spiral 9e-4 | 84 | 47.9 | 22.6 | 2.1× |
| spiral 1e-5 | 151 | 55.0 | 30.3 | 1.8× |
| spiral 1e-6 | 188 | 63.6–66.0 | 36.7 | 1.7–1.8× |
| spiral 1e-8 | 255 | 75.3–82.6 | 45.7 | 1.6–1.8× |
| spiral 1e-9 | 279 | 76.7–88.2 | 47.1 | 1.6–1.9× |
| needle 9e-4 (85% inside) | 3426 | 706–737 | 322–397 | 1.8–2.2× |
| needle 1e-6 | 119 | 31.3–49.0 | 15.8 | 2.0–3.1× |
| needle 1e-9 | 278 | 72.3 | 40.2 | 1.8× |
| tilted 9e-4 | 87 | 49.0–49.8 | 23.2 | 2.1× |
| tilted 1e-6 | 188 | 65.0–65.4 | 36.2 | 1.8× |
| tilted 1e-9 | 257 | 66.6 | 43.4–46.5 | 1.4–1.5× |

The alternatives, on the spiral (ms; fp32 is wrong below 1e-3 and only shows the floor):

| Scale | fp32 | pairs | native fp64 | perturbation | perturbation, no BLA | perturbation, minimal¹ |
|---|---:|---:|---:|---:|---:|---:|
| 9e-4 | 5.3 | 22.5 | 55.1 | 47.9 | 44.0 | 17.3 |
| 1e-5 | 5.8 | 30.0 | 76.1 | 55.2 | 50.0 | 20.2 |
| 1e-8 | 5.2 | 44.4 | 111.0 | 75.6 | 69.3 | 27.9 |
| 1e-10 | 5.1 | 52.5 | 129.5 | 81.4 | 79.1 | 31.6 |
| 1e-12 | 5.2 | 59.9 | 146.0 | 79.0 | 88.8 | 34.9 |

¹ A prototype: plain float deltas, no BLA, no rescaling, no tiny-Z branch; valid only where
neither deltas nor their products underflow, and still needing a reference. Not committed.

- Native fp64 (`dvec2`) runs at 1/16 rate on the 780M: slower than perturbation.
- Pairs need `precise` on every error term. Without it Mesa folds (a + b) − a into b and the
  image is fp32 again: on llvmpipe the render test then sees 4175 of 5760 step counts
  differ instead of 154. WebGL 2 (GLSL ES 3.00) has neither `precise` nor fma, so the web
  build keeps perturbation from 1e-3 on; its shaders and timings are unchanged.

**Threshold.** Pairs carry ~44 bits with the cheap ("sloppy") addition, 20 more than fp32,
so they resolve pixels at 1e-3 · 2⁻²⁰ ≈ 1e-9 as well as fp32 does at 1e-3. Measured against
perturbation (% of pixels with a channel more than 8 levels off; after an 8×8 box filter,
which averages out sub-pixel noise in the filaments, % more than 16 levels off):

| Scale | fp32 | pairs |
|---|---|---|
| 1e-2 | 6.2 / 2.1 | 3.6 / 0.96 |
| 1.1e-3 (fp32 used today) | 7.6 / 2.1 | 2.6 / 0.13 |
| 1e-6 | 46.7 / 39.9 | 5.0 / 0.51 |
| 1e-9 | 98.7 / 98.6 | 5.2 / 0.78 |
| 1e-10 | | 8.4 / 1.9 |
| 1e-11 | | 12.8 / 4.5 |
| 1e-12 | | 20.2 / 8.4 |

Pairs reach the agreement fp32 has at its own threshold only at 1e-10 (8.4 / 1.9 against
7.6 / 2.1); switching at 1e-9 keeps a decade of margin. The differing pixels are all in the
noisy filaments, where any two exact-ish computations differ (pairs against perturbation at
1e-2, where both are far from their limits: 3.6%).

**No jump at the switches.** Each view rendered at 1.0001 and 0.9999 times the switch scale
with `auto` (which changes path in between), against the same pair with one path for both.
A zoom step that small (a tenth of a pixel at the edges) already changes the noisy
filaments; the switch adds nothing measurable:

| View, switch | `auto` across it | one path | |
|---|---|---|---|
| spiral, 1e-9 | 13.76 / 5.04 | 13.76 / 4.97 | perturbation |
| needle, 1e-9 | 9.23 / 2.11 | 9.24 / 2.07 | perturbation |
| tilted, 1e-9 | 13.48 / 4.67 | 13.50 / 4.66 | perturbation |
| spiral, 1e-3 | 12.56 / 4.35 | 12.45 / 4.41 | pairs |
| needle, 1e-3 | 4.52 / 1.62 | 4.32 / 1.65 | pairs |
| tilted, 1e-3 | 14.52 / 5.13 | 14.43 / 5.12 | pairs |

At 1e-3 the fp32 side is as noisy as it was against perturbation before. In the viewer,
zooming through 1e-9 shows no blocky frame: until the reference arrives, pairs draw instead of
fp32. With `surface.color_mode: period`, the interior stays black below 1e-3, as it did with
perturbation.

## `iterations_mode`: keep `fixed`; `adaptive` as an opt-in for exploring

`fixed` (Jan's) draws with the state's `iterations`. `adaptive` (2D slices of z² + c) lets the
viewer set `iterations` itself (`core/iterations.hpp`): once the view has changed, at most
every 0.15 s, a probe draws it at 135 lines with 4× the current count and keeps the count
below which all but 0.1% of the probe's pixels escape, times 1.25. If more than that share
still escapes in the probe's upper half, the count rises to the probe's and the next probe
looks 4× further. It drops only below half of what it was, and stays when almost nothing
escapes in the probe (deep inside a minibrot). The viewer stores the count it arrived at in
the state, so Ctrl+S, F12 and paths keep it, and mjrender draws the same image without
probing. While a path plays, its keyframes set the count. 3D is never adapted.

Measured with `mjbench --adapt --against 10`: the viewer's adaptation at rest, then the share
of pixels whose class (bounded or escaped) differs from a render with 10× the larger of the
two counts, at a quarter of the linear size. Median ms at 1920×1080.

| View | fixed: it | ms | class differs | adaptive: it | ms | class differs |
|---|---:|---:|---:|---:|---:|---:|
| 2d_mandelbrot | 500 | 3.8 | 0.062% | 500 | 3.8 | 0.062% |
| 2d_seahorse | 2000 | 19.4 | 1.441% | 30000 | 163.9 | 0.073% |
| 2d_tilted | 500 | 3.8 | 0.039% | 190 | 1.9 | 0.122% |
| 2d_deep_spiral_1e-10 | 6000 | 88.7 | 0.000% | 1200 | 89.8 | 0.017% |
| 2d_deep_spiral_1e-20 | 6000 | 89.6 | 0.000% | 1700 | 93.7 | 0.004% |
| 2d_deep_spiral_1e-50 | 6000 | 97.8 | 0.000% | 2900 | 93.6 | 0.001% |
| 2d_deep_spiral_1e-100 | 6000 | 91.4 | 0.000% | 6000 | 86.4 | 0.000% |
| 2d_deep_minibrot | 30000 | 318.5 | 0.262% | 100000 | 415.3 | 0.059% |
| spiral at 1e-2, 500 it¹ | 500 | 9.0 | 3.491% | 16000 | 96.0 | 0.078% |
| spiral at 1e-4, 500 it¹ | 500 | 21.6 | 0.826% | 970 | 24.6 | 0.016% |
| spiral at 1e-6, 500 it¹ | 500 | 34.2 | 1.502% | 1100 | 33.4 | 0.009% |
| seahorse at 5e-3, 500 it¹ | 500 | 10.6 | 6.344% | 30000 | 163.7 | 0.073% |
| needle at 1e-6, 500 it¹ | 500 | 18.0 | 0.198% | 820 | 15.7 | 0.020% |
| minibrot at 1e-12, 500 it¹ | 500 | 58.2 | 100.000% | 3000 | 274.3 | 0.008% |
| 3d_jan_default | 500 | 33.1 | 0.000%² | not adapted | | |

¹ Where zooming from `mandelbrot.json` gets without touching the slider: the spiral and
minibrot points of `bench/2d_deep_*`, the seahorse valley at −0.7463 + 0.1102i, the needle
at −1.7688 − 0.0017i. ² Rays that hit or miss, against 5000 iterations.

What decided it:
- Where the state's count is too low, adaptive fixes the picture (the minibrot at 1e-12 is
  black at 500), but it costs what the picture needs: escape counts near the boundary have
  a long tail, so boundary-heavy views pay 8–17× (seahorse valley 19 → 164 ms, the spiral at
  1e-2 9 → 96 ms). A stricter share (0.05%) took the seahorse to 63000 iterations and
  275 ms; a looser one (0.2%) to 14000 and 91 ms, but also lowered `2d_mandelbrot` to 210
  iterations with 0.145% of its pixels changing class.
- Where the state's count is generous (the deep spirals' 6000), adaptive lowers it at the
  same cost: these views have no interior, and escaping pixels stop by themselves.
- On the deep minibrot it trades 30% more time for a quarter of the misclassified pixels.

So adaptive is not "equal or better quality at equal or lower cost on most views": it is
better quality at a cost that grows with the view, and slower on deep boundary views.
`fixed` stays the default. `adaptive` is useful while exploring, where a black minibrot or
an eroded spiral is worse than a slower frame (the adaptive resolution absorbs the cost
while the view moves).

Interactions:
- Deep zoom: the viewer computes references with the probe's count (4× the drawn one), so
  the probe and the image always have a reference long enough; a raised count asks for a
  new one like any other change.
- The period colouring of the 2D interior depends on the count only through which pixels
  are inside.
- Saved states store the adapted count: a state file, a screenshot's metadata and mjrender
  give the image the viewer showed. Opened in the viewer, such a state is probed again from
  that count, which stays unless the view needs more, or less than half of it.

3D, for comparison: Jan's 500 iterations are more than his views need. At 200 the image
differs from 500 in 0.01% (`3d_jan_default`) and 0.2% (`3d_close`) of pixels and draws
20–28% faster (33.2 → 26.0, 31.3 → 22.5, `3d_rotated` 21.5 → 17.3 ms); below 160
(`shading_iterations`, Jan's normal) the shading changes visibly. The iterations define the
3D shape, so it is not adapted; a lower 3D default would be a decision of its own.

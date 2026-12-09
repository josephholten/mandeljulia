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

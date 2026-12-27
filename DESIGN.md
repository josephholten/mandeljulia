# C++ rewrite — layout proposal

Working name `mj`. Jan's `MandelJulia.py` stays the visual and numerical reference;
this is a new, smaller program built around its fractal core, not a port.

## Goals, in priority order

1. Correct math, with every deviation from Jan's behaviour behind a named flag.
2. Performance: interactive on an iGPU (Radeon 780M), scales up on a dGPU.
3. Portable: Linux, Windows, and a web build from the same source.
4. Fast iteration: shader hot reload, state-preserving hot restart.
5. Later: deep zoom (perturbation), interactive Tan Lei demo.

## Stack

| Concern  | Choice | Why |
|---|---|---|
| Language | C++23 where the compiler has it, else C++20 (GCC 11, Clang 14); CMake 3.22 + presets | `std::format` and `std::expected`, or {fmt} and tl::expected where the standard library lacks them (`core/compat.hpp`) |
| Window/input | SDL3 | Same code on Linux, Windows, Emscripten |
| Graphics | Native: OpenGL 4.6 core (4.1 core on macOS). Web: WebGL2 | One API family. Native uses compute, SSBOs and timer queries where they pay off; macOS and web get a capability-gated subset (see "Web build") |
| Shaders | GLSL + small `#include`/`#define` preprocessor, version shim (`330 core` / `300 es`) | Runtime-compilable, so hot reload needs no extra toolchain. Slang remains an option later |
| UI | Dear ImGui, inside the render window | Replaces the separate tkinter window |
| PNG | libspng or stb_image_write, plus our own iTXt chunk | State embedded as JSON |
| Tests | doctest | Small, fast compile |
| Precision | double; double-double and MPFR (optional dependency) for deep-zoom reference orbits | Deep zoom |

Dependencies are looked for first, and fetched with FetchContent and pinned where they are missing. MPFR and FFmpeg come only from `find_package`/pkg-config, with vcpkg on Windows.

## Source tree

```
mj/
  CMakeLists.txt  CMakePresets.json      # linux-{debug,release}, windows-msvc, wasm
  src/
    core/          # no GL, no SDL — pure, deterministic, unit-tested
      state.*        ViewState: 4D frame (origin + SO(4) orientation), slice dim (2|3),
                     formula, iteration/bailout params, palette, flags. JSON (de)serialise,
                     schema version, coordinates as decimal strings.
      so4.*          Givens rotations in the 6 planes, re-orthonormalisation, path interpolation
      formulas.*     CPU reference iteration in double: escape count, smooth count,
                     DE, gradient/normal — the oracle the shaders are tested against
      flags.*        registry of behaviour flags (see below)
      misiurewicz.*  (later) Newton for preperiodic points, Tan Lei scale factor
      decimal.*      exact decimal numbers: the view origin at any depth
      perturbation.* deep zoom: reference orbits (double, double-double, MPFR), CPU twin
      path.*         keyframe paths: state interpolation (SO(4) geodesics, log zoom)
      navigation.*   Jan's navigation aids: approach (stop before the set), upright (no roll)
      axes_view.*    the world axes as a 3D view shows them, for the orientation axes
      compat.hpp     mj::format, mj::expected: std:: or the {fmt}/tl::expected fallbacks
    gpu/           # GL 4.6 core native, ES 3.0 web; features gated by a caps struct
      caps.*         queried once: compute, SSBO, timer queries, float RT formats, fp64
      program.*      compile with includes/defines, capture log, keep last good program
      renderer.*     passes: slice2d, raymarch3d, accumulate, present; tiled offscreen render
                     (each pass picks its best path from caps; the web path is a fallback,
                     never the native default)
      timer.*        GPU timer queries for frame/pass timings
    app/           # SDL3 + ImGui, thin
      main.cpp  input.cpp  ui.cpp  hotreload.cpp  video_export.*  video_overlay.*
    video/         video files through linked FFmpeg libraries (optional); path_video: a path
                   drawn into frames (mjrender and the viewer's export), frame_queue: the
                   encoder's thread
    cli/
      mjrender.cpp   state.json -> PNG, path.json -> video/frames, no window
      mjmesh.cpp     state.json -> STL/PLY of the 3D slice, for 3D printing
  shaders/
    common.glsl      version/precision shim, complex & quaternion helpers
    formula_*.glsl   one per formula: iteration + Jacobian
    march.glsl  shade.glsl  palette.glsl
    slice2d.frag  raymarch.frag  present.frag
  tests/
    unit/            so4, JSON round-trip, formulas (known in/out points, DE vs brute-force distance)
    gpu/             shader values at sample points == core oracle; golden PNGs with tolerance
    reference/       states + PNGs exported from Jan's app (F12 metadata) for side-by-side
  bench/             fixed scenes: ms/frame, march steps per ray, iterations per pixel
  web/               shell.html, Emscripten specifics
  docs/flags.md      every Jan heuristic: what it does, why it may be wrong, visual effect
```

## One state, four uses

`ViewState` serialised as JSON is used as:

- the PNG iTXt chunk (drag a PNG back in to restore the view),
- `mjrender` input,
- the URL hash in the web build (shareable links),
- the hand-off for hot restart,
- a keyframe of an animation path (see below).

## 2D and 3D slices share one camera

Space is R⁴ ≅ C² as (z₀, c), or the quaternions. The camera is an affine frame: an origin plus an orthonormal 4×4 matrix.

- **2D slice:** the plane spanned by frame axes 0 and 1. This gives escape-time images; deep zoom and Tan Lei live here.
- **3D slice:** the hyperplane spanned by axes 0–2, raymarched. This is what Jan's app does.

Switching between them keeps the camera, so it is a view mode, not a separate program.

## Behaviour flags (Jan heuristics vs. exact)

Each flag has a value `jan`, which reproduces the original, and one or more alternatives. Every flag starts at `jan` so reference images match. We switch a default only after comparing images and benchmarks. Flags are uniforms: uniform branches are coherent and nearly free. A flag becomes a `#define` variant only if measurements say so.

Implemented flags live in the state file under `raymarch` (see `state_fields.hpp`); the
default is always Jan's behaviour. Measured comparisons with images: [docs/flags.md](docs/flags.md).

| Flag | Jan (default) | Alternative | Expected effect |
|---|---|---|---|
| `raymarch.escape_radius` | `fixed`: \|z\| > `raymarch.bailout` (2) | `parameter`: \|z\| > √(4\|c\| + 1) + 1, Jan's "parameter-dependent" escape threshold | An escape bound for z² + c either way; the larger radius away from c = 0 changes escape counts, smooth colouring and the distance estimate, which gets smoother. The web build starts with it and `march: distance` (`states/jan_distance.json`) |
| `raymarch.march` | `escape_count`: step = max(h, 1/(n + 75)) | `distance`: min(0.45 · DE, cap) and a hit at DE ≤ h (h may be 0: then at fp32's resolution of the sample, 10⁻⁷ max(t, \|p\|), or where the orbit stays bounded) | Measured 2–3× faster, a tenth of the steps; draws the DE ≤ h neighbourhood, so thin filaments show and look fatter. Candidate for the preview while moving |
| `raymarch.refine` | `none`: the hit is the first bounded sample | `bisect`: bisection to half a pixel between the last escaping and the first bounded sample | Measured: +25–80% (inside tests run all iterations), little visible gain with `normal: escape` |
| `raymarch.normal` | `shading_limit`: ∇\|z_N\| at the hit, N = min(iterations, 160) | `escape`: ∇\|z_n\| at the last escaping sample, n its escape count | Jan's hit is *inside*; for points in an attracting basin ∇\|z_N\| has no geometric meaning, and its sign depends on where z_N sits on the cycle. Measured: `escape` removes the dark blotches at no cost; recommended default |
| `raymarch.mid_guard` | on: one extra orbit at the midpoint of steps > max(0.02, 4h) | off | In escape-count mode steps are ≤ 1/75 < 0.02, so it never fires there; in DE mode it costs one orbit per long step. Measure |
| `iterations_mode` | `fixed`: the state's `iterations` | `adaptive` (2D slices of z² + c): the viewer sets `iterations` from a small probe of the view (`core/iterations.hpp`) and stores it in the state, so saved states and mjrender reproduce its image | Measured: fixes views whose count is too low (a minibrot at 1e-12 drawn at 500: 100% → 0.008% of pixels misclassified), at what they need (seahorse valley 8×, deep minibrot +30%); stays opt-in |

Candidates not implemented yet:

| Flag | Jan | Alternative | Expected effect |
|---|---|---|---|
| `bailout` | R = 2 (`dot(z,z) > 4`) | R ≫ 2 (e.g. 2⁸), or max(2, R_c) | R = 2 makes `\|z\| log\|z\| / \|z'\|` and smooth colouring inaccurate. Fixed R = 2 is also not a valid escape test for \|c\| > 2 in (z₀,c) mode. Already a state field (`raymarch.bailout`) |
| `de_norm` (quaternions only) | Frobenius norm of the full Jacobian | \|Jᵀẑ\| | For the complex pair Jan's √(\|dz/dz₀\|² + \|dz/dc\|²) is exact: both singular values of the real 2×4 Jacobian equal it. Only the quaternion branch uses the Frobenius norm, which overestimates the gradient, so its DE steps are too short |
| `de_scale` | 0.5 · DE, then 0.9 · step | explicit factor | Speed/safety trade-off made visible |
| `hit_eps` | fixed world-space (`STEP_SIZE` = 0.005) | pixel-footprint cone, ε ∝ t · pixel angle | Detail stays constant with distance; fewer wasted steps far away |

Checked and correct: the Jacobian normal uses Jᵀẑ (the true gradient of \|z_n\|), and the derivative recurrences for quaternion Mandelbrot and Julia are right. Still to check: the smooth-colouring formula.

### Jan's look (ported)

With the same settings mj's 3D image already matched Jan's: lighting, normals, shadows,
background, glow, light sphere and the Classic palette are the same. His images look better
because of optional features he turns on in his scenes. Ported, all off or neutral by default
(his defaults), checked side by side against his program on the same views:

- `surface.smooth` (+ `smooth_scale` 1.2): his smooth escape colouring. A continuous orbit
  value over 96 iterations at the hit (smooth iteration count if it escapes, else the mean of
  min(\|z\|²/R², 1)), mixed 78 % into the palette through two sine bands. This gives the
  teal/cyan banded surfaces of all his reference scenes.
- `surface.palette`: Classic, Electric, Fire, Ocean, Prismatic, Ice, Icebox Crystal, and the
  data palettes `normal` (4D normal as RGB), `point_distance` (from `palette_point`) and
  `travel_distance`; `surface.color_mode`: `palette`, `monochrome` (`mono_color`) or `ghost`.
- `surface.color_mode: ghost` (+ `ghost_palette`: neon, fire, ocean, aurora, monochrome,
  ice): his volumetric escape-time tint. Each primary march step adds s = (n+1)/(n+33) with
  density s³ times its length; the palette of the weighted mean signal, mixed 72 % towards
  the peak, goes up to 36 % opaque into the albedo of a hit (1 − e^(−0.85∫)) or over the
  background of a miss (1.125 − e^(−0.15∫)). Smooth colouring is off, as in his.
- `camera.exposure` (EV), `contrast`, `saturation`, `tone_mapping` (`off`, `reinhard`,
  `aces`), `vignette`: his camera pipeline, at the end of the 3D shader. He applies it before
  his temporal accumulation, mj before supersampling, so both average tone-mapped values.

In the viewer (not state, like Jan's own settings window):

- **Progressive anti-aliasing** (`gpu/accumulator.*`), as Jan's temporal AA: while the view
  rests, each frame adds a sample jittered by Halton(2, 3) to a running mean in an RGBA16F
  texture (constant-alpha blending, weight 1/(n+1)), up to 64; any change of state, size,
  reference orbit or shaders restarts it. A complete mean is only copied, so a resting view
  costs almost nothing. Jan keeps history across camera motion with a depth test; mj simply
  restarts, which is exact. Without half-float targets it draws directly.
- **Carrying the light:** holding L puts it 1.5 in front of the eye (Jan: right mouse
  button, which pans in mj). `states/jan_look.json` is his oblique reference view with his
  key light, smooth colouring and +0.5 EV; the web build starts there.

**Adaptive resolution** (viewer, all platforms; `update_resolution` in `app/main.cpp`): the
accumulator renders at a fraction of the window's pixels per axis and stretches the result
over it, filtered. While the view moves, the fraction follows the frame time towards 30 fps
(cost goes with the pixel count, so it scales by sqrt(target/dt)), down to 20%. At rest it
steps up towards 100%: one sample may take half the time the view has rested so far, so a
view that is slow to draw reaches 100% too, only later (a 1 s sample after 2 s). A step waits
for the current sample and restarts the accumulation, so it is taken only for 1.25 times the
resolution or more; the resolution never steps down at rest. A sample that takes longer than
a frame (1/30 s) is drawn in slices of rows over several frames (scissored draws, each still
split into `k_band_steps` bands), so input waits about a frame whatever the view costs, and
no GPU submission grows with it. Slices are sized by a profile of frame times over 32 bands of
rows, since in 3D the rows of the set cost many times those of the background; its mean is
the cost of a sample that the steps go by. Until the first sample at a new resolution has
covered the image, the old mean shows through, stretched. Frame times include waiting for
vsync, so a fast GPU stays at 100%. The overlay shows the resolution, the samples and the
share of the next one drawn so far, and the GPU's name (on the web WebGL's unmasked renderer,
which tells a hardware GPU from SwiftShader).
`MJ_FRAME_LOG=1` (web: `?frame_log=1`) logs every frame's time, resolution and samples.

Touch (all platforms, made for the web build on phones): one finger drags like the left
mouse button, two pinch to zoom about their midpoint and pan with it (SDL finger events; the
mouse events SDL synthesises from touches only reach the overlay). Two buttons in the top
left corner toggle the overlay and an on-screen pad whose buttons stand in for the movement
keys (held), rotations by a step and speed (repeating while held); touches that start on the
overlay or a button do not move the view. Windows narrower than 700 points start with the
overlay hidden, and portrait windows get it as a drop-down below those buttons, with larger
widgets. A tap that moves less than 8 points (and a click) picks a point on a 2D view; a double
one centres it.

Materials, floor, divider and lens (`material.*`, `floor.*`, `divider.*`, `lens.*`, all off
by default):

- `material.mode`: `standard`, `metallic`, `dielectric`, `glass`, `mirror`, with
  `roughness`, `ior`, `reflection` (strength), `transmission`, `bounces`. His deferred
  composite, per mode: Blinn specular (exponent mix(96, 5, r), × strength × 0.35, lit side
  only); a reflected share of metallic clamp((0.28 + 0.55 F) s, 0, 0.96) tinted
  mix((0.92, 0.95, 1), albedo, 0.78), dielectric clamp(F s, 0, 0.9), mirror clamp(s/3)
  tinted by the albedo, glass its transmitted colour and then clamp(s/3 · mix(F, 0.92, s/3),
  0, 0.92) of reflection; F is Schlick's. Rays that miss see his camera-fixed studio
  environment (a sky gradient, a soft key band and a side fill, all widened by roughness).
  Deeper bounces use the reflectances of his traced reflection, up to `bounces` (his 3).
- `floor.*`: his plane y = `height` with `color`, `mode` (`standard`, `metallic`, `mirror`:
  reflected share s/3, metallic 0.86 s/3 with a greyed tint), `roughness`, `reflection` and
  the set's shadow on it (`shadows`).
- `divider.*`: his half-space cutaway (`point`, `normal`, `keep_positive`): marches, shadow
  rays, the light sphere and its glow are clipped to the kept side, nudged 0.00025 off the
  plane. As in his deferred lighting, a cut-away light still lights the surface (its shadow
  test then gives 0.2). mj's section mode (`follow_camera`, off by default): `place_section`
  (core/state) sets point = eye + depth · d · axes[2] and normal = axes[2], d the eye's
  distance to frame.origin; the viewer calls it every frame and on loading, mjrender for
  every image, so a saved state carries the plane it shows. `face`: `orbit` (his) lights
  the cut face by the orbit gradient there, which inside the set is chaotic; `flat` takes
  the plane's normal for hits on the march's first sample within 1e-3 of the plane, which
  also skips the normal's orbit there.
- `lens.*`: his projections (`perspective`, `orthographic`, `isometric`, `oblique`,
  `curvilinear`, `reverse`, `morph` with `morph` 0–2), radial `distortion` (screen ×
  1 + k\|s\|² · 0.18: k > 0 samples further out, which is barrel, k < 0 pincushion),
  `depth_of_field` (`focus_distance`, `aperture`, `samples`; his
  autofocus as `autofocus` at `focus_point`, (u, v) with v up: `focus_distance` follows the
  depth along the view axis of what that point shows, marched on the CPU
  (`apply_autofocus`) by the viewer whenever the view changes and by mjrender for every
  image, so a path's camera flight keeps its subject sharp; a miss keeps the last focus) and
  `chromatic_aberration` (red and blue from samples shifted by ±k · min(w, h) pixels along
  the radius).

Ghost-ray overlay (`ghost_rays.*`, his `GHOST_OVERLAY_*`, off by default; strength 0.5,
angle 5.75°, `count` 1 ray per side): his overlay of the direction the slice leaves out
(`blendMissingDirectionGhosts`). Per pixel, `count` more rays on each side leave the eye
tilted from the camera ray towards ±`axes[3]`, by angle · k/count for k = 1..count, and so
march through the neighbouring slices. A ray that hits the set or the floor (not the light
first) contributes its unlit colour, as his G-buffer pass returns it (albedo with ghost tint
and glow, or the floor colour), with weight a = min(0.38, s · e^(−0.72 d)/count), s the
strength and d the 4D distance between its hit and the camera ray's, or
a = min(0.38, 0.22 s/count) where the camera ray hit nothing. The weighted mean of the colours goes into the pixel with
min(Σa, 0.48): into the albedo before lighting where the camera ray hit the set or floor
(his deferred renderer lights the blended G-buffer), into the final colour elsewhere. It
costs one march (no shadow) per extra ray, about 3.3× the plain view at his defaults
(mjbench: 29 → 98 ms for `3d_jan_default` at 1080p). Checked against his program on his
oblique view with his default and with 4 rays, 10°/0.8/2 rays: the difference to the plain
image is the same in both.

The optics, the lens, ghost colouring and the ghost rays are variants of `raymarch3d.frag`
(`MJ_OPTICS` → `optics.glsl`, `MJ_LENS` → `lens.glsl`, `MJ_GHOST`, `MJ_GHOST_RAYS` →
`ghost_rays.glsl`), built on first use, so the plain view runs exactly the code it ran
before (mjbench unchanged). Banding for the GPU timeout counts each traced ray (2 + bounces
per pixel with optics, 2 · count more with ghost rays); lens samples and colour channels are
draws of their own.

Deviations, deliberate:

- **Traced reflections, seen as Jan's screen-space ones.** His default (deferred) renderer
  finds reflected surfaces in its G-buffer: only where the camera sees a surface within
  max(0.045, 0.018 t) of the reflected ray, with the colour the camera sees there; elsewhere
  the environment. mj traces the reflected ray against the set (so it also finds what is off
  screen), keeps a hit only if the eye sees it from that distance on (a second march), and
  lights it as seen from the eye. That reproduces his look (a faint, light reflection of the
  set's thin sheets in a mirror floor, not its dark underside) without his screen-edge
  artefacts.
- **Glass** is traced (into the set, along the inside until the ray leaves, refracted out
  into the environment) rather than his screen-space refraction; the exit sees only the
  environment.
- **Depth of field** is a thin lens (rays from a disk meet on the focus plane) instead of his
  depth-weighted blur of the finished image, sized so the blur circle has his radius,
  aperture · \|d − F\|/d · height/4 pixels. Lens samples follow his golden-angle disk
  (rotated per pixel): `samples` per pixel offscreen (blended passes in RGBA8), and in the
  viewer one more per accumulated frame (up to 64), so a resting view sharpens into the
  blurred image.
- **Parallel projections** frame a window of half-height `frame.scale` (what the perspective
  view shows at the origin) rather than his tan(fov/2)/zoom, which in mj's units would zoom
  in far.

- **Ghost rays** follow his default (deferred) renderer, which mixes them into the albedo;
  his legacy forward path mixes them into the lit colour. In the viewer every accumulated
  frame traces all of them, like each of his temporal frames. With depth of field each lens
  sample's ray is tilted (his blur acts on the finished pinhole image). `count` is at most
  8: his slider goes to 32, but his shader traces at most 8 per side while still dividing
  the weights by the larger count.

- **Quaternion formulas** (his FRACTAL_TYPE): `formula: quaternion_mandelbrot` (the world
  point is c, q₀ = `fixed.z0`) and `quaternion_julia` (the point is q₀, c = `fixed.c`), q =
  (x, y, z, w) with w the real part as his. His iteration, escape test, distance estimate
  (Frobenius norm of the 4×4 Jacobian, `de_norm` above), normals and smooth colouring, so his
  reference scenes match side by side. They are one case of the R⁴ formulas z ← z² + c with
  an algebra's product: `shaders/orbit4.glsl` holds the orbit, Jacobian, distance estimate and
  gradient once, an algebra file (`algebra_quaternion.glsl`) only z², its derivative and a
  complex stand-in for the trap and period colourings; the CPU twin is `Formula4`. Each
  algebra gets its own block of programs (`k_program_algebras`), so the complex pair's
  shaders stay as they were. No perturbation: in 2D they draw in fp32 at every depth.
- **More orbit maps in the same slot** (not Jan's): bicomplex numbers as another R⁴ algebra,
  and the complex pair variants on (z₀, c), z ∈ C: zⁿ + c (`power`, complex_pair with power
  ≠ 2), the Burning Ship and the Tricorn (any power). `orbit4.glsl` is written over the
  types ZVEC and ZMAT (vec4 and mat4, or vec2 and the 2×4 Jacobian mat4x2 with MJ_PAIR), so
  an algebra file supplies f, its derivative and the degree n for the smooth count. The pair
  variants' distance estimate divides by the largest singular value of the 2×4 Jacobian,
  which for holomorphic f is the complex pair's √(|dz/dz₀|² + |dz/dc|²); the norms are taken
  of the Jacobian divided by its largest entry, as their squares overflow fp32. (Mesa puts a
  1 into column 3 of `mat4x2(1.0)`; the initial Jacobian is spelled out.) Programs are built
  lazily, so each block costs only shader-validation time (the `shaders` test: ~2 min).
  The Bristorbrot (Bristorbrot / Doug Bristor, bristorbrot.org) is an R⁴ "algebra" too: its
  3D polynomial map on (x, y, z) with w ↦ 0, as widely quoted; not checked against his site.

Deliberate deviations from Jan that are not flags, because they fix precision rather than change the method:

- **fp32 derivative overflow.** dz/dz₀ grows like \|2z\|ⁿ and overflows fp32 within about 130 steps near the boundary. Jan then falls back to a finite-difference normal of the inside test. `raymarch3d.frag` instead keeps the derivatives scaled by 2⁻⁶⁴ᵏ, which is exact, and tracks k for the distance estimate. The CPU reference uses doubles and needs neither.
- **Jan's screenshot shading limit.** His F12 tiled render keeps whatever `uShadingIterationLimit` the preview quality level last set (24, 48, 96 or 160). His `reference/images/jan_default.png` was rendered with 24, which is why it matches mj best at `shading_iterations: 24`. In mj the state is what is rendered, always.
- **Jan's screenshot frame.** His screenshots widen the view by `screenshot_ray_frame_scale` (1.219 for his window shape), i.e. tan(fov/2) is scaled by that. To reproduce one, scale both `fov`'s tangent and `frame.scale` by it.

## Colourings: periods, orbit traps, lines

Jan's palettes colour by the angles of z₀ and c. Three colourings show the mathematics
instead (`shaders/coloring.glsl`, `period.glsl`), all off by default. They replace or overlay
`surface_color` (Jan's is `jan_surface_color`), so the optics, lens and ghost variants get them
too.

- `surface.color_mode: period` (`surface.period`): the period p of the attracting cycle of
  z² + c, on the **critical orbit** of the hit point's c rather than the hit point's own: the
  hit points lie next to J_c, where orbits take long to settle, while every attracting cycle
  attracts 0 (Fatou). After `iterations` (1000) steps of burn-in, p is the smallest period up
  to `max_period` (32) with |z_{n+p} − z_n| < `epsilon` (10⁻³) whose multiplier
  λ = ∏ 2z_k has |λ| < 1.05; requiring |λ| < 1 keeps a cycle near a bifurcation from being
  read as the repelling one it just split from. A hue per period (hand-picked up to 8, then
  golden-ratio steps), darkened towards the centre and with `rings` (6) bright rings at
  |λ| = k/rings. Where no period is found, `fallback`: `grey` (light: no cycle closed; dark:
  the critical orbit escapes) or `palette` (Jan's). The 2D slice (`slice2d.frag`, fp32 only,
  not the perturbation shader) colours its interior the same way. Checked against the known
  components: in the c-plane the cardioid is 1, the big bulb 2, the top and bottom bulbs 3;
  in an orthographic side view of Im c = 0 the colour changes at Re c = −3/4, −5/4, −1.368
  and shows the period-3 window at −1.75 and the 5- and 6-windows.
- `surface.color_mode: trap` (`surface.trap`): min_k d(z_k, trap) over z₁ … z_n of the hit
  point's orbit (`iterations` 96, stopping at escape), for a `point`, `circle` (`radius`),
  `line` (the horizontal through the centre) or `cross` at (`center_re`, `center_im`), as
  1 / (1 + d / `scale`) along a ramp of three colours of `surface.palette`; with `iteration`
  the step of the closest approach picks the colour and d the brightness. `mix` blends it
  over Jan's palette.
- `surface.lines` (`enabled`, `coordinates`: `c`, `z0`, `all`; `spacing`, `width`, `color`):
  lines where world coordinates cross multiples of `spacing`, mixed into the albedo before
  lighting. Coordinates constant in the slice are skipped on the CPU. `width` is in pixels
  of a 1080-line image, so supersampling and the adaptive resolution keep the look.

Deviations and details:

- **No fwidth.** The surface is shaded in divergent branches (hit or not, per pixel), where
  screen derivatives are undefined, and they would be wrong across silhouettes anyway. The
  screen derivative of a coordinate comes from the tangent plane instead: one pixel along a
  screen axis s moves the hit point by pixel · (s − (s·n / d·n) d). The correction is clamped
  to 4 and the footprint kept at least half of a camera-facing surface's, because Jan's
  normal (`normal: shading_limit`) often points along c and would make the c-coordinates
  constant on the surface. Lines closer than about 4 widths fade out instead of aliasing.
  Under the parallel and curvilinear projections the pixel size is approximate.
- **Refined for lines.** The default march stops at the first bounded sample, up to
  max(step, 1/75) behind the surface, so the hit point jumps between sample shells and lines
  break into dashes. Hits within that reach of a line are bisected (6 steps) along the camera
  ray; the distance march and `refine: bisect` need nothing.
- **Uniform branches, no variant.** With all three off, the plain program runs the same march
  and only tests two uniforms per hit; mjbench shows no difference beyond noise (±2 %,
  1920×1080, Radeon 780M). Cost when on (median frame time, `bench/3d_*.json`, close /
  jan_default / rotated, off: 31 / 24 / 18 ms): period +25 / +12 / +10 %, trap
  +7 / +3 / +1 %, lines +35 / +28 / +27 % (the bisection; with `march: distance` lines cost
  ≈ 0–12 %), period with lines +58 / +40 / +34 %. The period loops are bounded (burn-in
  ≤ 100000, period ≤ 1024) and added to the 2D slice's iteration budget for the GPU-timeout
  banding.

### Lighting (beyond Jan's)

Three additions to Jan's lighting, all off by default (`lighting.*`), in `shaders/lighting.glsl`:
the `MJ_LIGHTING` variant of `raymarch3d.frag`, built on first use like the optics, lens and
ghost variants, so the plain shader runs the code it ran before. All three use the distance
estimate DE = 0.5 |z| ln|z| / |∇z| (`orbit_with_derivatives`), available at any point whatever
`raymarch.march` is. It is the distance to the set in R⁴, at most the distance within the 3D
view, so stepping by it is safe, but parts of the set just outside the view count as near.
Jan's shading is `albedo · ((0.18 + 0.82 · diffuse · visibility) · attenuation + surface_glow)`;
the ambient share A = 0.18 · attenuation + surface_glow (about a third of a lit surface) is
what ambient occlusion and global illumination replace.

- **Ambient occlusion** (`ao`, `ao_strength` s = 1, `ao_radius` r = 0.12): five taps along the
  normal, hᵢ = i·r/5, from o = p + b·(n − v) (b the shadow bias, n the normal in the view
  turned towards the eye, v the ray direction: Jan's escape-count hits lie up to a step
  inside the set, where the normal can point anywhere, and the ray came through free space).
  Near a flat surface the estimate grows by half the distance, so
  occlusion = Σ wᵢ clamp((DE(o) + hᵢ/2 − DE(o + hᵢ n)) / (hᵢ/2), 0, 1) / Σ wᵢ with
  wᵢ = 0.7ⁱ, and A becomes A · clamp(1 − s · occlusion, 0, 1). Six orbits per pixel at
  min(iterations, shading_iterations): +10–25 % (mjbench, 1080p, Radeon 780M).
- **Soft shadows** (`soft_shadows`, `softness` k = 24): Inigo Quilez's penumbra
  min(k · DE / t) along the shadow ray, through smoothstep, from Jan's 0.2 to 1. The ray steps
  by 0.9 DE (the estimate is about half the distance) whatever the march, with Jan's
  distance-mode hit test (DE ≤ max(0.001, b/2) or bounded) and step budget (64–192). Cost:
  none to −8 % (the rays stop at the first blocker). It changes the look more than its name
  says: Jan's rays mostly run out of steps (24 escape-count steps of ~0.15, or 64 DE steps of
  0.35 DE) and count as unblocked, whereas these reach the light, and the fractal's hairy
  parts pass within k·t of nearly every ray. So the image gets darker, and the per-pixel
  speckle of binary shadows on hairy parts turns into smooth shading. A smaller k is softer
  and darker. With `march: escape_count` the shadow ray uses the DE all the same.
- **Global illumination** (`gi`, `gi_samples` 16, `sky_color` (0.8, 0.88, 1),
  `sky_strength` 1.6, `bounce` 1): one bounce per pixel and sample, in a cosine-weighted
  direction about the normal projected into the 3D view (so the bounce stays in the space
  the camera sees). Directions come from the R2 sequence over the samples, shifted per pixel
  by a hash, so a pixel's samples spread evenly. The bounce is sphere-traced with the DE
  (≤ 96 steps, ≤ 96 iterations, hit at DE ≤ max(h, 0.002 t), clipped to the bounding sphere
  and the divider). A miss sees the sky, A · sky(d) with sky(d) = sky_strength · sky_color ·
  (0.75 + 0.25 d·up), up the camera's (as Jan's studio environment); a hit at q returns
  bounce · albedo(q) · (0.82 · diffuse · visibility · attenuation + A(q) · sky(n)/2): the key
  light with its shadow, half its own ambient for further bounces, coloured as the eye sees
  q. The mean over directions replaces A, so open surfaces get the sky (brighter than Jan's
  flat share at strength 1.6), crevices the dimmer light of the set around them, with its
  colour. Samples are draws of their own, like depth of field's lens samples (and shared with
  them): offscreen renders blend `max(gi_samples, lens.samples)` passes; the viewer's
  accumulator draws one per frame while the view rests, up to 64. Its sample 0, the one shown
  while the view moves, gets ambient occlusion instead (with `ao_strength`, tinted by the
  mean sky over the hemisphere), so moving stays interactive and looks close to the converged
  image. One sample costs +30–110 %; 16 offscreen are 16 such passes.

The materials variant (`MJ_OPTICS`) applies all three to the primary hit (fractal and
floor); reflections keep Jan's lighting, and bounce rays do not see the floor. Banding for
the GPU timeout counts AO as half a ray, soft shadows one, a bounce two.

### Atmosphere: glow, fog, bloom (not Jan's)

`atmosphere.*`, all off by default; the overlay has a checkbox for each, with the defaults
below (tuned on `states/jan_look.json`, `jan_distance.json` and
`docs/tour/real_julia_family.json`). `states/jan_atmosphere.json` turns all three on.

- **Glow** (`glow`, `glow_strength` 0.3, `glow_radius` 0.06, `glow_color_mode` `palette` or
  `color`, `glow_color`): the primary march sums exp(−d/r)·step over its steps, d the
  distance estimate there, so the sum is about the length of the ray within r of the set: a
  soft halo around filaments and dust, brighter where rays graze, and a faint sheen on
  surfaces. `palette` colours it with the surface colouring at the ray's closest approach,
  scaled to full brightness. With `march: escape_count` there is no distance estimate, so d
  is taken from the step's escape count n as 0.6/(n² + 1): the median distance estimate of
  points with that n in [−2, 2]⁴, within 30 % for n < 13. The halo is then wider and shows
  the steps of n (level sets of the escape time) where it is faint; `march: distance` gives
  the exact one.
- **Fog** (`fog`, `fog_density` 1.5, `fog_color`): exponential in the depth beyond
  frame.scale/2 in front of the point looked at, in units of frame.scale, so a view looks the
  same at any zoom and the front of the set stays clear. Its colour is `fog_color` shaded
  with the vertical gradient of Jan's background; the default is the background's mean, so
  the set fades into the background and the background itself is unchanged. Misses count as
  ending at max_distance; the glow is fogged at its closest approach; with materials, only
  the primary ray's depth counts.
- **Bloom** (`bloom`, `bloom_strength` 1, `bloom_threshold` 0.3, `bloom_radius` 0.08): a pass
  over the finished image (`gpu/bloom.*`, `shaders/bloom_*.frag`). What exceeds the threshold
  (soft knee of half the threshold) is halved down a chain of RGBA16F levels with the dual
  filter (Bjørge 2015: 5 taps down, 8 up), each level adding the blurs of all coarser ones,
  the coarsest spanning `bloom_radius` of the image height (fractionally weighted, so the
  look neither depends on the resolution nor jumps with the radius); strength times their
  normalised sum is added when the image is shown. It runs on the image as the raymarch
  shader leaves it, after Jan's camera pipeline: with tone mapping off (his default) that is
  linear and unclamped, so the light sphere and its glow exceed 1; with tone mapping the
  threshold applies to tone-mapped values. Moving tone mapping behind the bloom would have
  meant splitting `camera_post` out of the shader for this one feature, and Jan's look stays
  below 1 anyway (hence the low threshold).
  The viewer blurs its accumulated mean after each new sample and composites while
  presenting (`Accumulator` → `Bloom::present`, at any adaptive resolution); offscreen
  renders (mjrender, F12, render tests, mjbench) draw into an RGBA16F target, blur, and
  composite into the RGBA8 one. Without half-float render targets (WebGL 2 without
  `EXT_color_buffer_float`, which the accumulator needs too) the image is shown without
  bloom.

Glow and fog live in `shaders/atmosphere.glsl`, included by `raymarch3d.frag`; with them
off they cost a uniform branch per pixel and per march step: mjbench's 3D scenes are within
noise of before (minimum frame times within 1 %, the spread between runs). Costs with them on, Radeon 780M,
1920×1080, minimum frame times over 4 × 20 frames (`3d_close` / `3d_jan_default` /
`3d_rotated`):

| | escape_count | + glow | + fog | + bloom | all three | distance | + glow |
|---|---|---|---|---|---|---|---|
| ms | 30.9 / 23.7 / 17.0 | +3 / +10 / +14 % | ±0 | ±0 / +1.9 / +1.4 ms | +0 / +18 / +23 % | 11.1 / 9.7 / 8.1 | +3 / +4 / +4 % |

The bloom passes alone take 0.5 ms at 1080p and 1.4 ms at 4K (measured on a view with
nothing to march); glow with escape counts costs relatively more because its far steps are
cheap.

## Performance plan

- A lean shader per mode: a few hundred lines, not Jan's ~4k. Compile in under a second, which also makes hot reload pleasant.
- DE marching with a pixel-cone ε. Bounding-sphere clip, as Jan does.
- Normal from the same orbit pass (Jacobian reuse — Jan already does this).
- Progressive rendering: reduced resolution while moving, accumulate when still, cancel on input.
- Adaptive iteration limit: content-driven, opt-in (`iterations_mode: adaptive`, docs/flags.md); a depth formula cannot work, since views at the same depth need from 1300 (a spiral at 1e-10) to 60000 (a minibrot at 5e-21) iterations.
- `bench/` scenes in CI-friendly form; every flag flip and optimisation comes with numbers.

## Shaders and compile times

**Why Jan's shaders compile slowly** (8.5 s cold on the 780M; his comments mention minutes on Intel):

- **One uber-shader:** about 4k lines covering every feature (glass, multi-bounce optics, floor, Menger, primitives, complex graph). Variants are cut out by string-level pruning in Python, but what remains is still large.
- **Full inlining:** drivers inline every function. The orbit loop (iterate + Jacobian) is called from the march, the midpoint guard, shadows, normals, glass paths and reflections. Each call site becomes another inlined copy of the loop, often inside other loops.
- **Nested loops:** march × iterate × bounce loops give the optimiser huge control flow to chew through.

**What we do instead:**

1. **Small programs per pass.** Primary march, shading, accumulation and present are separate programs. The march shader is a few hundred lines, and the orbit loop appears in it once: one march loop, one call to `iterate`. Shadows and normals reuse that pass's results (Jacobian, G-buffer) instead of instantiating the loop again.
2. **Specialise with `#define`s, not dead branches.** Structural choices define the variant key: formula, slice dimension, colouring mode, material class, structural flags. Everything cheap stays a uniform and never triggers a recompile: iteration count, step factors, palette parameters, most behaviour flags. A flag only becomes a define if measurement shows the uniform branch costs.
3. **Loop bounds come from uniforms,** so the compiler never fully unrolls a 500-iteration loop.
4. **Compile asynchronously.** `GL_KHR_parallel_shader_compile` (Mesa has it; WebGL2 exposes it as an extension): submit, poll `COMPLETION_STATUS`, and keep drawing with the previous program. Switching a variant or hot-reloading never stalls the frame.
5. **Lazy, cached compiles.** Variants compile on first use and are kept in a map by key. Likely variants are precompiled in the background at startup without blocking.
6. **Disk cache of program binaries** (`glGetProgramBinary`), keyed by hash(source + defines + GL vendor/renderer/version), in the user cache directory. Warm start ≈ instant. Web has no program binaries; browsers cache compiled shaders themselves.
7. **Error mapping.** Our `#include` preprocessor emits `#line <n> <file-index>` with an index → file table, so driver errors show up in the overlay as `march.glsl:42`, not as a line in a concatenated blob.
8. **Measured, not assumed.** `mjrender --compile-stats` prints the compile and link time per variant. We keep a budget, e.g. under 1 s per variant cold on the 780M, and treat regressions like performance regressions. The budget is a target until measured.

On the web (ANGLE → HLSL → D3D on Windows), loop-heavy shaders compile especially slowly. Points 1–4 matter even more there.

## Formulas: no expression parser for the fractals

A parser for the fractal's iteration isn't worth it (the complex function view below has one, for a different job):

- **Built-in formulas are GLSL files with a fixed interface:** `formula_<name>.glsl` defines the iteration step and its Jacobian, and is selected by a define. A new formula means a new file, hot-reloaded like any shader. GLSL *is* the expression language, and you write it anyway.
- **DE, normals and perturbation need more than the expression.** They need the derivative, which a GLSL file provides by hand or via a small dual-number helper. Perturbation needs a formula-specific delta recurrence, and the CPU oracle needs a C++ twin. A parser would provide none of these.
- **The cost:** a custom formula has no CPU oracle, so it is covered only by image tests. Built-in formulas get a hand-written C++ reference.
- **Revisit** only if the web version should accept user formulas, since web users can't drop in files.

## Complex functions (`formula: surface`)

Jan's MandelJulia has a complex-function-graph mode: the graph {(z, f(z))} ⊂ ℂ², thickened to a shell (`GEOMETRY_THICKNESS`), cut by the 3D slice hyperplane and raymarched like the fractal. mj draws the same object differently.

- **Projection, not slice.** A surface in ℝ⁴ meets a hyperplane in a curve, so a slice only shows something because of the thickening, and what it shows is a ribbon whose width is an arbitrary parameter. mj projects the whole surface along `frame.axes[3]` instead and draws it as a lit triangle mesh with the 3D view's perspective camera (eye = origin − (scale / tan(fov/2)) · axes[2]). The dropped coordinate s = ⟨p − origin, axes[3]⟩ is kept: it can colour the surface, and `band: only` keeps |s − band_center| ≤ band_width/2, which is Jan's slice of the thickened graph; `highlight` dims the rest instead of dropping it. Rotating in the planes that involve axis 3 turns the surface in 4D, as for the fractal.
- **Parametric.** The surface is u ↦ (z(u), w(u)) for u in `function.domain`. The graph is z = u; parametrising by something else draws inverse functions and Riemann surfaces without branch cuts: (u², u) is the square root, (exp u, u) the logarithm.
- **Target coordinates.** The world point is (Re z, Im z, t₁, t₂) with (t₁, t₂) = (Re w, Im w), (|w|, arg w) or (log |w|, arg w). Cartesian is the honest ℂ² picture; log_polar with arg dropped is the analytic landscape. `clip` clamps the moduli (or both cartesian coordinates), never the angle.
- **The mesh** is generated from `gl_VertexID` with no vertex buffers: cell (i, j) is two triangles, and every vertex evaluates all three corners of its triangle and the edge midpoints, so the three vertices agree on dropping it. A triangle is dropped at non-finite corners (poles) and where an edge's midpoint is not near the middle of the projected edge (a jump: a branch cut, or a pole between the corners). The test runs on what is drawn: the projected coordinates, plus s only if the colour or the band uses it, so the cut of arg w is invisible in the landscape. Edges with a clipped end are not tested, since clipping is a kink, not a jump. Draws are split into submissions of 2¹⁸ cells to stay far below GPU timeouts.
- **Depth and the running mean.** The surface is the only thing in mj that needs a depth buffer, and only in 3D: the viewer's accumulator and the offscreen targets add a depth renderbuffer only then (`needs_depth`). The mesh is drawn twice: depth only, then the background at the far plane with `GL_LEQUAL`, then colour with `GL_EQUAL` (`invariant gl_Position`). Each pixel gets exactly one colour per frame, so blending into the running mean stays exact, and jitter and adaptive resolution work unchanged. A render test compares the viewer's accumulated mean with the offscreen render.
- **2D** is a per-pixel enhanced phase portrait (Wegert) of w over the u-plane u = (⟨origin, axes₀⟩, ⟨origin, axes₁⟩) + scale · screen, so pan and zoom need nothing new. The fragment also outputs (Re w, Im w, Re u, Im u) for `RenderOutput::values`, which the render tests compare with the CPU evaluation.
- **Parser** (`core/expression`, no dependencies). Recursive descent over u, x, y, i, pi, e, + − * / ^ (right-associative, binding tighter than unary minus: −u^2 = −(u²)), implicit products and exp, log, sqrt, sin, cos, tan, sinh, cosh, tanh, conj, abs, arg, re, im, gamma (Lanczos with reflection). Names run together are split greedily into known names (`usin(u)` is u · sin(u)). The tree evaluates on the CPU with `std::complex<double>` and emits GLSL calls into `complex.glsl` (`c_mul`, `c_gamma`, …); constants fold, and integer powers become repeated squaring. The two expressions reach the shaders as function-like defines `MJ_Z(u)` and `MJ_W(u)`, so a new expression is an ordinary asynchronous rebuild that keeps the last good program. Errors carry a column and appear in the overlay and on stderr with a caret; the last good expression keeps drawing. The fractal path has no new code: `formula: surface` is checked once in `Renderer::draw` and `prepare`.

## Headless rendering

`mjrender` links only `core/` and `gpu/` — no SDL, no ImGui, no window, no display server.

- **Linux:** EGL with `EGL_MESA_platform_surfaceless` (or `EGL_EXT_platform_device` on NVIDIA), a GL 4.6 core context, rendering into an FBO. Works on the laptop's radeonsi and on Mesa llvmpipe in CI.
- **Windows:** WGL needs a device context, so a never-shown 1×1 window. No interaction, works in a service or CI session. Without a GPU, Mesa llvmpipe from mesa-dist-win (an `opengl32.dll` next to the exe).
- A small context abstraction: `gpu/context_egl.cpp`, `gpu/context_wgl.cpp`. The interactive app keeps using SDL's context.
- Tiled rendering and row-streamed PNG writing, so the output size is bounded by time, not by VRAM or RAM (below).
- Output: PNG with the state in iTXt, plus timings and stats (march steps, iterations) as JSON.

## Large images: tiles, framing, streaming PNG

`gpu/tiled` draws an image of any size in parts, for `mjrender` and for the viewer's image
export (`app/image_export`, which works a slice of each frame). The shaders take the view's
size as `u_resolution` and the image pixel at the framebuffer's corner as `u_tile`, and use
`gl_FragCoord + u_tile` wherever they used the pixel: for the ray or point, the jitter, and
the hashes of the lens and bounce samples (`floor(gl_FragCoord + u_tile)`, so a pixel draws
the same random numbers in any tile). The function mesh, rasterised rather than ray-cast,
maps its clip coordinates onto the tile in the vertex shader. A tiled image equals one drawn
whole bit for bit (render test *tiled images match whole ones*; the mesh up to its edges).

- **Parts:** bands of rows, each drawn in tiles at most 2048 (web 1024) pixels square, sized
  from the measured time per pixel to take about `part_seconds`; read back, averaged down
  from the supersampling (in linear light) and handed out as finished rows. At most 16 MB of
  rows wait for the writer.
- **Framing** (`core/export_settings`) is only an offset: the image is a window onto the view
  drawn at a larger size. *Fit* scales the view by `min(W/w, H/h)` and centres it, so the
  image shows all of it and more of the scene beside or above (Jan's `screenshot_framing`,
  whose `frame_scale = out_h / (win_h fit)` is the same thing); *fill* scales by the `max`
  and crops. Because it is a pixel offset, every projection, distortion, line width and
  vignette continues past the view's edge as it would on a larger window.
- **Deep zoom:** the BLA table's validity radius comes from the extent of the whole image
  (`max_dc(ref, state, u, v)`), so every tile uses the same table. The export waits for an
  exact reference (computed by the viewer's reference job, with the export's iterations),
  keeps it, and lends it to the renderer for its draws while the view moves on.
- **Bloom** is a screen-space blur, so tiles cannot have it. An image with bloom is drawn
  whole into one half-float target (still in bands of rows, a band per slice), blurred by
  `gpu/bloom`, and read back in bands. That needs the image on the GPU: up to 50 (web 16)
  megapixels drawn and the maximum texture size per side. Larger images are drawn without
  bloom, and `mjrender` and the export say so.
- **PNG** (`core/image`'s `PngWriter`): rows in, compressed as they come, with the state in
  iTXt. Filters chosen per row (the least sum of absolute values, as stb does), a small
  fixed-Huffman LZ77 deflate of our own (greedy, 32 KB window), IDAT chunks of 256 KB.
  The files of the examples came out 5-10% smaller than `stb_image_write`'s; memory stays
  bounded.
- **Web:** the PNG is written to the in-memory file system and downloaded, so it is capped at
  48 megapixels (8000×6000) and 16384 pixels per side.

## CI

GitHub Actions. Every job is runnable locally with the same command.

| Job | Runs on | What |
|---|---|---|
| build + unit | ubuntu (gcc, clang), windows (MSVC) | configure, build, `ctest -L unit`: SO(4), JSON round-trip, CPU formulas vs known values |
| sanitizers | ubuntu clang | ASan + UBSan on the unit tests |
| shaders | ubuntu | `glslangValidator` on every variant, for GL 4.6, GL 4.1 and ES 3.00 — catches web breakage on every push |
| render regression | ubuntu, Arch container, Mesa llvmpipe via EGL (no display) | part of the linux job (`ctest -L render`): `tests/render/scenes/*.json` at 256×160 (2×2 supersampled) against `tests/render/goldens/`, with a pixel tolerance and an outlier budget; every pixel's escape value against the CPU oracle (fp32 vs fp64, so judged by median and 95th percentile; zoomed views only by golden) |
| render smoke | windows + mesa-dist-win llvmpipe | a few scenes, loose tolerance (portability check, not exact match) |
| wasm | ubuntu + emsdk | build; later a headless-Chrome smoke test that screenshots the canvas |
| macos | macos-15, tags and manual runs only (10× minutes) | build + unit tests on GL 4.1 / Apple libc++ |
| windows package | windows (MSVC) | `mj-windows-x64.exe` (static SDL3 + CRT, shaders and licences built in) and a zip with `mjrender.exe` and example states, as build artifacts; on `v*` tags attached to a GitHub release |

- **Artifacts:** rendered PNGs and diff images on every run, so a regression can be looked at, not only read about.
- **Goldens** come from llvmpipe on the development machine (`MJ_UPDATE_GOLDENS=1 ctest --preset dev -R render`; the test forces llvmpipe). CI's Arch container has the same rolling Mesa, so they match bit for bit so far; the tolerance absorbs small drift. If Mesa updates make that flaky, pin the container image.
- **Benchmarks** need a real GPU and stay out of hosted CI. Later the 980 Ti box could be a self-hosted runner for GPU benchmarks and real-hardware regression.
- **Jan's script as a second oracle:** `reference/` renders the same scenes with the Python app (locally, it needs a display) for side-by-side comparison while porting.

## UI: state files first, one toggleable overlay

No second window and no floating panels. The render fills the window.

**State files are the main interface.** A state file is the JSON `ViewState`, edited in your editor and hot-reloaded. Each file is a preset. Partial files layer on top of a full one (e.g. `materials/glass.json` over `views/rabbit.json`), so Jan's separate bookmarks, render profiles, material profiles and export presets collapse into this one mechanism. A file that fails to parse or validate keeps the last good state and shows the error in the overlay.

**Looks and saved views** (core/looks.hpp, core/view_store.hpp, app/views_overlay.cpp) are that mechanism in the viewer:

- A *look* is a state file without a `frame`. `apply_state_part` runs the JSON reader over the state shown, not over the defaults, so a look changes what it names and nothing else. Jan's six material presets are `looks/*.json`, built in like the examples (`embedded_looks()`, the overlay's look menu, `mjstate --looks`). They set what his presets set, mapped to mj's fields: colour → `surface.mono_color`, strength → `material.reflection`, roughness, mode, detail scale → `raymarch.detail_scale`. His glossiness has no counterpart: it only drives his legacy forward path's Standard + metallic highlight, which no preset reaches. Since mj follows his default (deferred) renderer, where metals take the albedo as tint, a preset's colour shows in the monochrome colour mode and in glass, as in his program.
- Every state splits into its *view* (`slice` and `frame`) and its *look* (everything else). Saved views are full state files, applied as either or both: *go to* takes the view and keeps the look, *apply look* the reverse (Jan's "apply settings only"), *load all* both (his "teleport").
- **Opening a partial file.** Ctrl+O, a drop or the web's file chooser with a `.json` that has no `frame` applies it onto the view shown, as a look, and leaves the state file as it is; with a frame it becomes the state file as before. A frameless file says nothing about where to look, so replacing the view by the default frame would lose it for nothing, and making the look file the state file would have Ctrl+S write a full state into it. The command line still takes any file as the state file (`mj look.json`), for editing one with hot reload. *look from file* takes the look of any file, also one with a frame, or a PNG.
- **Where saved views live.** Natively `views/NAME.json` next to `settings.json` (the per-user config directory, the portable directory or the one `--settings` names), one ordinary state file each, so that the tools open them, editors and git see them and nothing needs an index. Names are file names (no `/ \ : * ? " < > |`, no leading dot or surrounding spaces) and unique regardless of case, for Windows and macOS. On the web, one JSON object `{NAME: state}` in localStorage (`mj.views`), beside `mj.settings`.
- Applying a look or a saved view is an in-memory edit like any overlay edit: the state differs from the file, Ctrl+S writes it.

**The overlay is one panel at a window edge**, toggled with a key (the backtick, Quake-style,
also while typing in it; Enter opens it at the console) and drawn with ImGui: a strip along the right edge of
landscape windows, a drop-down from the top of portrait ones, resizable at its free edge.
On a landscape screen a top drop-down would cover the middle of the picture, where the view
centre is; on a phone a 300-point strip would cover all of it, while a drop-down leaves the
lower part and the touch pad free. Its tabs are *quick* (the common controls), *fields*,
*console* and *help*. *fields* is generated from the field descriptions
(core/state_fields.hpp) by an ImGui visitor (app/field_editor.cpp), like the JSON reader
and writer, so every field has a widget and a new field needs no UI work: a slider over the
bounds (logarithmic where they span decades), a drag where they are open or huge, combos for
enumerations and small integer ranges, checkboxes, colour and 4-vector drags, trees for
objects; the defaults are paired with the fields by walking both in description order. The
console (app/console.cpp) runs the commands of core/commands.hpp (see Controls), draws
the lists of core/help.hpp and shows what mj logs through SDL. The overlay shows:

- the state file name, its reload status and any errors;
- the current state, by default only values that differ from the defaults (formula, slice frame, zoom, iterations, palette, flags);
- the 4D cursor coordinates, needed to pick c for a Julia view;
- timings: ms per pass, march steps per ray, iterations per pixel.

**Orientation axes** (core/axes_view.hpp, app/axes_widget.cpp), bottom left in 3D, as in
ParaView. World axis i is drawn from the middle to (axes[0][i], axes[1][i]), far tips first by
the depth axes[2][i]; what is missing from its length is depth or axes[3][i], the hidden part.
Under 10° from the view direction it is a ring (dot: towards the viewer, cross: away), under 10°
from the hidden one a line of text. Isometric and oblique projections (`lens.projection`) look
along another direction than axes[2], and the axes follow them; the others are as in the middle of
the screen. The axis named after *facing* changes only when another is nearer by 2°, so a view
halfway between two does not flicker. Colours: warm for the first complex number, cool for the
second, the imaginary parts pale, so that they also differ in lightness. The widget is drawn into
ImGui's background list, not a window: it takes no mouse input and lies behind the panel.
Screenshots and exports render the state offscreen and never see it. It sits above the touch pad
when that is shown; `draw_axes_widget`'s `bottom` keeps a strip along the bottom edge free.

Simple edits happen in the overlay: iterations, exposure, palette, and flag toggles. Overlay edits stay in memory and are marked as unsaved until Ctrl+S writes the file. A file change on disk with unsaved edits shows a conflict instead of overwriting silently.

### Controls

Four rules, so that a key need not be looked up: the left hand moves and the arrows turn; Shift is
the 4th dimension; Ctrl with the mouse is 10× finer; a command is `name=value`, and a name alone
gives the wheel to it. They replaced a layout grown key by key (E/Q along axis 3, 1–6 and F1–F4,
Shift+wheel for one 4D plane and Alt+wheel for another), which stays as the preset *classic*.

- **One set of turns.** `Turn` (core/navigation.hpp) has the six angles by name, and every input,
  a held key, a drag, flying or a command, goes through `turn_view`. The plane of an axis pair
  with 2 (yaw, pitch) becomes that with 3 (yaw4, pitch4) under Shift, and the roll 01 becomes 23.
  Positive is right, up and E's roll; each is the rotation that takes the plane's second axis
  towards its first, which carries the signs over to the 4D planes.
- **Orbit and fly differ in the pivot only** (and in the button): turns leave the centre or the
  eye in place. Before, a drag orbited and the arrows turned about the eye, in one mode. Both
  modes use one frame: eye = origin − scale/tan(fov/2) · axis 2. Orbit to fly changes nothing.
  Fly to orbit puts the centre on the surface in the middle of the screen (`centre_on_surface`):
  the scale goes with the distance, so the eye and all rays stay. What was measured in the scale
  follows: a cut that follows the camera has its depth adjusted; the light and the focus are
  absolute. Not kept: fog, which starts at the centre and thins out in units of the scale; the
  keys' speed and pan, which go with the scale by design; and the samples averaged so far. The
  parallel, reverse and morph projections show a picture that depends on the scale itself, so
  there the centre stays.
- **2D and 3D share the keys by what they show**, not by axis: W/S is up/down in a picture and
  forward/back in space. The actions `go_*` are these; `move_*` along fixed axes remain for the
  presets and the touch pad.
- **Commands are pure** (core/commands.cpp): text and `ViewState` in, `ViewState`, output or an
  error out, an error leaving everything as it was. Positions are `Decimal` from the text to the
  frame, so no digit is lost in a deep zoom, and `+=` is exact. Coordinates have the formula's own
  names, one set per formula (core/coordinates.cpp); the other set is an error that names the right
  ones, since `c` and `z` would otherwise mean different axes of the same four. `where` leaves out
  what `looking_toward` would choose anyway, and turns before it moves, since turning may move the
  centre.
- **`cut` sets the divider and the view together** (core/navigation.cpp, `cut_across`), since a cut
  seen from its side shows nothing. Which half stays follows from the eye: what lies beyond the
  plane, so the view never has to go round the set. The turn is `facing_cut`'s, the smallest one
  within the slice. Flying, the eye stays as for all turns, except where it is within a tenth of
  its distance to the centre of the plane: there it would see one colour, and the centre goes onto
  the face as when orbiting. A coordinate that the slice leaves out has no cut face; the error says
  how to turn it into view. `cut mandelbrot` needs both directions of c in the slice and so sets
  the whole frame: that of `mandelbrot`, with z0.re as the third direction. Turning a cut on sets
  `face` to flat, and one that is on keeps the face the user chose, but `cut mandelbrot` always
  sets it: the orbit's lighting hides the set. The dial of a fixed cut moves only the plane. When
  a command removes the cut that the active dial moves, the wheel is let go.
- **Dials** (core/dial.cpp) know their step from the field's useful range in the catalogue: a
  hundredth of it, or a ratio where it spans decades; for positions a fraction of the view's
  height. The field's own limits are where they stop. An active dial has the plain wheel whatever
  the bindings give it to (`Bindings::wheel_turns_dial`).
- **The field catalogue** (core/field_catalogue.cpp) is one table with a line of plain English for
  every field and group, the useful range of numbers, a meaning for every choice, and the
  condition under which the field makes a difference (`slice=3 surface.color_mode=trap`), which is
  evaluated on the state and put in words. It is apart from the field descriptions, which are
  about types and limits; a unit test fails if either has a field that the other lacks.
- **Help is rows, not text** (core/help.cpp): each has its name, value, range, description and the
  command that a click runs, so the console can lay them out at any width and tests can read
  them. A click runs the same command that could be typed, and the log shows it, except for a
  choice: that is set without a line in the log, so the list stays under the pointer. The mark at
  the present choice is not stored: the console compares the rows with the view it draws, so it
  follows the wheel, clicks and undo alike.
- **Undo watches the state** (core/undo.cpp) instead of being told: the viewer shows it the view
  once a frame, and whatever changed it, a slider too, is a step. Changes run together while
  something is held or until half a second of rest; a command or a click ends the step before it.
  What mj adjusts itself (adaptive iterations, the autofocus lock, the cut that follows the
  camera) and a path that plays are absorbed.

**What text files can't do, and the window does:**

- navigation (keyboard and mouse), with Jan's two aids as settings (off, as his are):
  *approach* (his Shift+movement) caps each movement and 3D dolly of the eye at the distance
  the CPU march (`core/formulas`, fp64, full iterations, hit bisected) finds to the set along
  it, minus max(2 step, 0.001 hit); *upright* (his `WORLD_UP_LOCK`) yaws about world +y,
  pitches short of ±89° and removes the roll by a rotation in the plane of axes 0 and 1 only.
  Jan's lock projects the camera back into xyz, which undoes every rotation into the fourth
  axis; mj's correction leaves axes 2 and 3 alone, so those rotations stay
  (`core/navigation.hpp`);
- picking with the mouse: c from the M view, the light position;
- A/B toggling a flag with one key, `jan` vs. the alternative, for comparing heuristics.

**Web:** there are no files to edit there, so the overlay is the whole UI and the URL hash holds the state. The *quick* tab covers the basics; *fields* and the console reach everything else.

## Hot reload

- **Shaders:** in dev builds, load `shaders/` from the source tree and poll file modification times (~4 Hz). Polling is portable — no inotify vs. ReadDirectoryChangesW split — and negligible in cost. On a compile error, keep the old program and show the log in an ImGui overlay. Release and web builds embed the shaders.
- **Host code ("hot restart"):** on rebuild, or a key press, serialise `ViewState`, `exec` the new binary with `--state`, and restore window geometry. This is portable and robust. Reloading code as a DLL (cr.h-style) is fragile on Windows (file locking, PDBs), so it's not planned unless restart proves too slow.
- **Web:** a reload keeps the state via the URL hash; the dev server triggers a reload on shader change.

## Web build: a subset, never a constraint

Rule: the shared code is the core math (`core/`, `shaders/formula_*`, march/shade). Anything
where native can do better goes behind `caps`, so it never sinks to the web's level. The web
build gets the 2D slice, the basic 3D raymarch, state links and PNG download. Deep zoom and
Tan Lei come to the web later, if at all.

**Built** (`emcmake cmake --preset web`, deployed by `.github/workflows/pages.yml`): the
whole viewer, from the same `main.cpp` with a few `__EMSCRIPTEN__` blocks and `app/web.*`
(EM_JS glue). SDL3 is built from source for Emscripten, the window fills the page
(`SDL_WINDOW_FILL_DOCUMENT`), GL is WebGL 2 through Emscripten's GLES3 headers (no glad)
and the shaders are the built-in `es300` copies. `states/`, `paths/` and `docs/tour/` are
preloaded into MEMFS (`mj.data`, 15 kB); `?state=` / `?path=` pick one, `#{json}` is a
state link holding only the fields that differ from the defaults. Ctrl+S writes the link
into the URL, copies it and downloads the file; F12 downloads the PNG; both also have
overlay buttons, since browsers keep F12 for themselves. Without threads, reference orbits
in double and double-double are computed inside `request()` (milliseconds), and MPFR orbits
in a Web Worker (see "Deep zoom", Web). On the 780M through Chrome/ANGLE, Jan's 3D view runs at the native frame time
(16.7 ms vsync-bound) and renders identically. Not yet: parallel shader compile on the web,
WebGL context loss, touch input, a file picker.

**Threads on the web: measured, not used.** Besides the MPFR worker, nothing on the web
runs in parallel. A reference orbit is sequential (only the primary and critical orbits of
a plane with Z₀ ≠ 0 are independent, at most 2× on a few milliseconds). Of mjmesh's CPU
stages only `check_mesh` is threaded natively (`parallel_chunks`), and it is under half of
the CPU time: single-threaded wasm in Chrome takes 63 ms at 128³, 304 ms at 256³ and
802 ms at 384³ for closing, filling, components, marching cubes, check and STL together,
and a pthreads build with 16 threads brought 256³ to 241 ms and 384³ to 775 ms. Such a
build needs SharedArrayBuffer, i.e. COOP/COEP headers: GitHub Pages cannot send them (the
coi-serviceworker shim reloads the page once; Cloudflare Pages or Netlify can, with a
`_headers` file), and it does not start without them, so it would mean a second build. A
pool of postMessage workers would need the mesh code in a module of its own and copies of
the mesh for each worker. Neither pays for 1.3× on a one-off export; `parallel_chunks` runs
a single chunk inline, so the web build (one thread) never starts a `std::thread`, and a
pthreads build would use it unchanged.

Known issues, and what they force on the design (most also help native):

| Issue | Consequence |
|---|---|
| Browser must regain control every frame | SDL3 callback main loop (`SDL_AppIterate`) on all platforms. No blocking loops: tiled export, reference orbits etc. are incremental jobs. Native benefits too (responsive UI, cancel) |
| GPU watchdog: one long draw kills the WebGL context (Windows TDR ≈ 2 s hits native too) | Every heavy pass is tiled or progressive with a per-dispatch time budget. Handle WebGL context loss |
| Shader compile via ANGLE → HLSL is slow for big shaders with loops | Lean shaders (already a goal); no 4k-line uber-shader |
| No fp64 in WebGL2/WebGPU | Deep zoom via perturbation + floatexp (better than fp64 anyway; consumer fp64 runs at 1/16–1/32 rate). Native may still offer fp64 as an option |
| No compute shaders in WebGL2 | Native uses compute where it measurably helps (histogram colouring, BLA builds, stats); web uses fragment fallbacks or lacks the feature |
| GPU timer queries usually disabled in browsers | Benchmarks are native-only |
| Threads need SharedArrayBuffer → COOP/COEP headers (GitHub Pages can't set them; coi-serviceworker workaround) | CPU work (MPFR orbits) runs behind a job API: `std::thread` native, a Web Worker with its own module on the web (postMessage, no shared memory). GMP/MPFR in wasm: +0.5 MB, fetched only for deep views |
| No filesystem | Save = download, load = drag & drop / file picker; shaders embedded; hot reload via dev-server polling |
| wasm32 memory (≤ 4 GB) | Stream tiles row-wise into the PNG encoder instead of assembling in RAM (also helps native giant exports) |
| Browser owns F1/F5/F11/F12, Ctrl+W, …; pointer lock and fullscreen need a user gesture | Remappable keybindings; web defaults avoid browser keys |
| Float render targets need `EXT_color_buffer_float`; linear filtering of float textures isn't guaranteed | Check in `caps`; nearest-filtering fallback |
| `highp` must be declared in ES fragment shaders | Handled by the version shim |

Alternative considered: WebGPU on both sides (Dawn/wgpu-native + browser WebGPU, WGSL or
Slang → WGSL). It brings compute to the web too and uses one API everywhere. The costs: no
fp64 on native either, a heavy native dependency, and Jan's GLSL needs translating. Worth
reconsidering if web compute becomes important (e.g. deep zoom on the web).

## Deep zoom (2D slice)

Built: perturbation for the 2D slice, on any plane in C², down to a scale of about 1e-300.

- **Origin.** `Frame::origin` is a `Point4` of `Decimal`s (`core/decimal.*`): exact decimal
  numbers, a digit vector and an exponent, with exact +, − and ×. The digits in a state file
  are the number, so JSON round trips are lossless at any depth. Navigation computes its
  offsets in double, relative to the scale, adds them exactly and rounds the result to
  `origin_places(scale) = ceil(−log10 scale) + 20` decimal places, so digits follow the zoom
  without piling up. Paths interpolate the origin in decimal, `a + w (b − a)`, with the
  weight measured from the deeper key, so a zoom's fixed point stays fixed to the last digit.
  Everything else stays double, including the scale; its floor, ~1e-300, is the depth limit.
  The GPU only sees (origin − reference) / scale.
- **Perturbation in C².** A pixel is (z₀, c) = (Z₀, C) + (δz₀, δc), and with the reference
  orbit Zₙ₊₁ = Zₙ² + C: δ₀ = δz₀, δₙ₊₁ = (2Zₙ + δₙ) δₙ + δc. This holds for any two orbits
  of z ↦ z² + c, whatever their starting points.
- **Rebasing in C²** (Zhuoran's rule, generalised). Precision is lost when zₙ passes much
  closer to the critical point 0 than Zₙ does. The rule: if |zₙ| < |δₙ|, or the current
  orbit has no next point, set δ ← zₙ and continue along the critical orbit W (W₀ = 0,
  Wₖ₊₁ = Wₖ² + C) from index 0. In the c-plane through z₀ = 0, Z₀ = 0 and W is the reference
  orbit itself, which is Zhuoran's rule. On Julia planes, the diagonal and tilted planes,
  Z₀ ≠ 0 and restarting the primary orbit would compare zₙ with Z₀ instead of the critical
  point, so W is computed alongside it (`ReferenceOrbit::critical_offset`). There is no
  glitch detection: rebasing makes glitches impossible rather than detectable.
- **Precision rule.** The reference needs `reference_bits(scale) = ceil(−log2 scale) + 24`
  bits (pixel size plus ~14 bits). It is computed in double while that plus 16 bits of
  headroom fits in 50, in double-double (106-bit, counted as 100) up to 100 bits, and with
  MPFR at needed + 16 bits beyond. The headroom lets one reference serve 2¹⁶ more zoom.
  Without MPFR the limit is 100 bits, a scale of ~1.3e-23 (`too_deep_for_build`): deeper
  views are drawn with a double-double reference, blocky and wrong, and the overlay,
  `mjrender` and `mjbench` say so.
- **Which reference is good enough** (`reference_fit`): `exact` if it is within 4 scales of
  the origin and has the precision, iterations and bailout a fresh one would have; `usable`
  (still correct, slower or slightly less precise) within 100 scales and at most 8 bits
  short; otherwise `none`, and the plain fp32 shader draws.
- **GPU** (`slice2d_perturb.frag`). The orbit goes to an RGBA32F texture, 4096 texels per row
  and read with texelFetch: no fp64 and no SSBOs, so it runs on GL 4.1 and ES 3.0. Instead
  of a floatexp per number, each pixel keeps its delta pair rescaled: δ = 2ᵉ w with float
  `w` and one int `e`, renormalised when |w| leaves [2⁻¹⁶, 2¹⁶]. The step is w ← (2Z + 2ᵉw) w
  + δc 2⁻ᵉ, and while |Z| ≥ 2⁻⁶⁰ this is plain fp32 work: a δ too small for fp32 is
  negligible next to Z, and rebasing cannot trigger while |δ| < 2⁻¹⁰⁰. Reference points
  below 2⁻⁶⁰ (next to a nucleus, deep in a minibrot) are stored as mantissa and exponent
  and, like W₀ = 0 right after a rebase, stepped in units of 2ᵉ, so that δ² and δc survive.
  δc 2⁻ᵉ is recomputed from δc whenever e changes; kept as a float it would flush to 0 while
  δ is large and be missing when a rebase makes δ small again. That bug drew minibrots
  below ~1e-76 as discs and is what `tests/render/scenes/deep_minibrot.json` guards.
- **Mode.** `precision`: `auto`, `float`, `double` or `perturbation`. `auto` draws in
  fp32 down to scale 1e-3 (at 1e-4 a pixel of a 1080-line view is only ~3 fp32 ulps of a
  coordinate near 1, at 1e-3 it is ~30), then down to 1e-9 by direct iteration in pairs of
  floats (`slice2d.frag` with `MJ_DOUBLE_FLOAT`: hi + lo, error-free sums and fma products,
  ~44 bits), and with perturbation below. The pairs need `precise`, or the compiler folds
  (a + b) − a into b and the image is fp32 again (llvmpipe does; the render test catches
  it). WebGL 2 has neither `precise` nor fma, so the web build goes from fp32 straight to
  perturbation at 1e-3. Pairs are ~4× the cost of fp32 per iteration, half of perturbation
  with BLA, and need no reference orbit; 1e-9 is the fp32 threshold scaled by the 2⁻²⁰
  between their precisions, and in images against perturbation they match fp32's agreement
  at 1e-3 only at 1e-10. Measurements: [docs/flags.md](docs/flags.md). Shallow
  perturbation images match the fp32 ones; the goldens did not change.
- **Viewer.** `app/reference_job.*` computes references on a background thread whenever the
  current one is not `exact`, and the renderer keeps drawing with a `usable` one meanwhile.
  Until the first one arrives, pairs of floats draw (fp32 on the web), which just past 1e-9
  are still close to exact.
  A running job whose result would not fit at all is cancelled and left to wind down. The
  overlay's status section has two fixed lines: mode, reference length and time, then the
  arithmetic, progress or a warning. Offscreen rendering computes references synchronously.
- **Web.** `cmake/WebMpfr.cmake` compiles GMP 6.3.0 and MPFR 4.2.2 with Emscripten
  (generic C, `--disable-assembly`) into a prefix whose name carries the versions and a
  hash of the flags, so CI can cache it. GMP's configure gives a 32-bit `long` host 32-bit
  limbs; `limb=longlong` gets 64-bit ones, which wasm32 does natively (i64; only 64×64→128
  multiplies are split): references are 2.4-2.6× faster than with 32-bit limbs. Under
  node, MPFR's test suite passes (191 of 198; the rest test aborts or are skipped) and
  GMP's does as well as with 32-bit limbs (174 of 178; the rest fail the same way). Both
  configure scripts need the double format given (IEEE little endian): they cannot detect
  it in a wasm object, and GMP's fallback breaks with 64-bit limbs on a 32-bit `long`.
  They are linked only into `mj_reference.wasm` (`app/reference_worker.cpp`, 0.5 MB) with
  `perturbation.cpp` and `decimal.cpp`; the page's module is compiled with
  `MJ_MPFR_WORKER`, which makes `have_mpfr()` true without MPFR in it. `ReferenceJob`
  posts MPFR jobs (the origin as decimal strings) to the worker and polls for the result
  in `take()`; the orbit comes back as a transferred `Float64Array`. A worker cannot be
  interrupted inside a computation, so cancelling terminates it, and the next job starts a
  new one (the browser has the module cached: 30-50 ms). `anticipate()` creates the worker
  once a view is within 2¹⁶ of needing MPFR, so a zoom never waits for the download; if it
  fails to load, `mpfr_unavailable()` turns the build into one without MPFR. Reference
  times in Chrome's worker against native GMP (with its assembly), 6000 iterations at the
  bench spiral: 1e-50 0.6 / 0.24 ms, 1e-100 1.2 / 0.6 ms, 1e-300 5.7 / 1.4 ms; the first
  job after loading runs on V8's baseline compiler and takes up to 2× longer. F12 needs a
  reference that is exact for the view and computes one in the page otherwise, which there
  means double-double: deeper than 1e-23 a screenshot taken before the worker's reference
  arrived is blocky.
- **GPU timeouts.** A deep view with tens of thousands of iterations takes ~1 s per 1080p
  frame. Drivers reset the GPU when one submission runs over ~2 s (amdgpu), so the renderer
  splits expensive 2D frames into bands of rows, each flushed on its own, at most 4e9
  iteration steps each.
- **Tests.** Unit: decimal arithmetic and JSON round trips, pan and zoom at 1e-40, the path
  fixed point down to 1e-30, reference layout and fit, and CPU perturbation against direct
  MPFR iteration at 1e-20 and 1e-50 in the c-plane, a Julia plane and a tilted plane. Render
  (llvmpipe): every pixel of four deep scenes against the double-precision CPU twin
  (`escape_perturbed`, same reference and rule), and every 16th against direct MPFR
  iteration. fp32 deltas gain ~2⁻²⁴ relative error per step, so above ~5000 iterations per
  pixel only the escape status is compared.
- **Limits.** Scale ≳ 1e-300; 2D only (the raymarcher stays fp32, scale ≳ 1e-5). fp32
  deltas make high-iteration pixels (≳10⁴ steps) noisy at the sub-pixel level, where the
  image is noise anyway.
- **BLA** (bilinear approximation, as in Fraktaler 3; `perturbation.hpp` has the
  mathematics). Where δ is small, l steps are one linear map δ ↦ Aδ + B·dc, valid while
  |δ| < r. A binary tree per orbit (primary and critical) holds steps of 2^l iterations for
  l ≥ 3, merged pairwise on the CPU in doubles with exponents (`build_bla`, a few ms per
  reference, rebuilt when the view's largest |dc| leaves [0.5, 1]× what it was built for)
  and uploaded as a second RGBA32F texture. The shader climbs the tree at each aligned
  iteration while the step is valid and takes the longest one; the radius ε|Z| with
  ε = 2⁻²⁴ keeps the error at fp32 rounding, a step never crosses a rebase (they would need
  |Z| < |δ|, which the radius excludes) and never runs past the iteration limit. Images
  change at the fp32 noise level and are closer to exact iteration than without (deep
  minibrot: 75 of 360 sampled pixels differ from MPFR iteration, against 293), so it is on
  by default; `"bla": false` iterates every step. On the 780M at 1080p: 1e-20 85 → 60 ms,
  1e-50 180 → 62 ms, 1e-100 324 → 57 ms, the 5e-21 minibrot 705 → 212 ms; 1e-10
  (317 it/px) costs 47 → 60 ms, where the climb finds little to skip
  (docs/performance-review.md).
- **Licence.** MPFR and GMP are LGPL-3.0-or-later (GMP also GPL-2.0). Linux and macOS
  builds link the system's copies dynamically. The Windows build links vcpkg's statically,
  which the LGPL allows as long as users can relink, as for FFmpeg (see below). The web
  build links them statically too, but only into `mj_reference.wasm`, a separate file that
  talks to the viewer through messages: it can be rebuilt against a modified GMP/MPFR from
  the published source or swapped in a copy of the site, which is closer to dynamic linking
  than the Windows build is. Their notices
  and the LGPL/GPL texts are in `third_party/licenses/`, compiled into the overlay's licence
  page and installed as `licenses/` in the package.

Next: perturbation for the 3D raymarcher, which would work in the same delta coordinates.

## Tan Lei demo

Since f_c(0) = c, the Mandelbrot set is also {c : the orbit of z₀ = c is bounded}. So in (z₀, c) space:

- the diagonal plane {z₀ = c} is a copy of M;
- the plane {c = c₀} is J_{c₀};
- both pass through (c₀, c₀).

The demo picks a Misiurewicz point c₀ (Newton on f^{k+p}(c) = f^k(c)), zooms in, and rotates the 2D slice plane from the diagonal to the vertical around (c₀, c₀), interpolating the complex scale factor. This needs only the 2D slice mode, SO(4) paths and `misiurewicz.*`. Deep zoom makes it more striking, but it works at fp32 zoom levels first.

## Animations and video

Zooms, rotations and moving the slice through the other dimensions are all paths through
`ViewState` (`core/path.*`). A **path file** is a list of keyframes, each built on the one
before (the first on `base`, a state file):

```json
{"schema": 1, "fps": 30, "base": "../states/jan_default.json",
 "keys": [
   {"t": 0},
   {"t": 8,  "rotate": [[0, 3, 90]], "ease": "in_out"},
   {"t": 12, "move": [0, 0, 0, 0.4]},
   {"t": 20, "zoom": 1000, "state": {"iterations": 2000}}
 ]}
```

A key applies, in order: `state` (any partial state), `rotate` (rotations in the frame's
local planes, in degrees), `move` (along the local axes) and `zoom` (scale divided by it).
Examples in `paths/`.

- **Interpolation per field kind** (`interpolate` in `core/path.cpp`):
  - Scale is geometric, so a zoom runs at a constant speed through the magnitudes.
  - The origin moves in proportion to the change of scale when the scale changes, so a
    zoom towards a point keeps that point fixed on screen all the way (exactly, for a pure
    zoom), otherwise linearly.
  - Axes follow the SO(4) geodesic to the key's axes, followed by the key's own `rotate`
    angles growing linearly. The geodesic comes from the isoclinic factorisation
    R(x) = p·x·q with unit quaternions p, q (read off the rank-one matrix
    (p_a q_b) = ⟨R, C_ab⟩/4, where C_ab is the matrix of x ↦ e_a x e_b), and slerps p and q
    together, taking the sign of (p, q) that is closer. Single-plane and double rotations
    come out exactly. The relative `rotate` part is what makes turns of 180° or more
    possible, since a geodesic always takes the short way.
  - Other numbers are linear and integers are rounded. Enums and booleans switch at the key.
  - `ease` (`linear`, `in`, `out`, `in_out`) shapes the time of the segment ending at the key.
  - Not yet: splines through the keys (Catmull–Rom on origin and log scale, squad on the
    axes), to avoid kinks at keys that are not eased.
- **Moves through the other dimensions** need no new machinery. Translating the origin along
  axis 3 sweeps the 2D plane or the 3D hyperplane through the fourth dimension. Rotating in
  the planes 03, 13 and 23 tilts the slice into it. `paths/mandelbrot_to_julia.path.json` turns the
  c-plane into the z₀-plane, which is the Tan Lei demo's turn in its simplest form.
- **Rendering:** `mjrender --path anim.json --video out.mp4` encodes directly.
  - `--out-dir frames/` also writes `frame_00000.png`, …, each carrying its exact state.
    Frames already there are reused, so an interrupted render continues where it stopped.
  - `--frames 120:240` renders a range, so several machines can split the work.
  - `--shutter N` averages N moments of each frame in linear light. That is motion blur,
    which fast 4D rotations need to avoid strobing, and it works like the spatial `--ss`.
- **Video encoding** (`video/*`) uses FFmpeg's libraries, linked (`MJ_FFMPEG=AUTO|ON|OFF`,
  default AUTO: used when found): libavcodec + libavformat + libswscale. RGBA becomes
  BT.709 limited-range YUV 4:2:0 in swscale, tagged as such. Sources: `pacman -S ffmpeg` /
  `brew install ffmpeg`, the vcpkg feature `video` on Windows (static, like the rest), and for
  the releases `cmake/mingw/build-deps.sh` and `packaging/linux/build-deps.sh` (static, linked
  with `MJ_FFMPEG_PREFIX` on Linux). So the released `mjrender` writes MP4 with nothing else
  installed.

  Without the libraries, `--video` is unavailable and `--out-dir` writes PNG frames, from
  which `ffmpeg -framerate 30 -i frame_%05d.png -pix_fmt yuv420p out.mp4` makes a video.
  An `ffmpeg` process fed on stdin was planned as a middle fallback and dropped. Every
  platform has the libraries, and the process only added shell quoting and pipe handling.

  Encoders are tried best first, and the first that opens wins: software (`libx264`,
  `libsvtav1`, …), then the OS encoders (`*_videotoolbox`, `*_mf`, `*_vaapi`), then the GPU
  vendors' (`*_nvenc`, `*_amf`, `*_qsv`). VAAPI encoders take only GPU surfaces: they get a
  pool of NV12 surfaces on the first render node that works (or `$MJ_VAAPI_DEVICE`), and each
  frame is converted in memory and uploaded (`av_hwframe_transfer_data`). Probing a device
  that is not there, or a driver without an encoder for the codec, fails quietly like any
  encoder that does not open. Vulkan encoders are not used. `--encoder` picks one, and
  `--crf` / `--bitrate` set the quality. The default CRF is 18 for x264 and 30 for SVT-AV1;
  encoders without a CRF get 0.2 bits per pixel (VBR on VAAPI).

  **Licence: LGPL-only FFmpeg in what we distribute.** Enabling `gpl` (x264, x265) would make
  the distributed binary GPL, so the vcpkg feature asks only for LGPL/BSD parts:

  | Codec | Encoder | Licence / note |
  |---|---|---|
  | H.264 / HEVC | `h264_mf`/`hevc_mf` (Windows Media Foundation), `*_videotoolbox` (macOS), `*_vaapi` (Linux: Mesa, Intel's driver), `*_nvenc`/`*_amf` | the OS's or GPU vendor's encoder: no codec library shipped; the H.264/HEVC patent licence is the OS or driver vendor's |
  | AV1 | `libsvtav1` (BSD) | best quality per bit, royalty-free; x86-64/ARM64 |
  | VP9 | `libvpx` (BSD) | not in the vcpkg feature yet; for WebM |
  | H.264 | `libopenh264` (Cisco, BSD) | left out: Cisco's patent coverage applies only to Cisco's prebuilt binary, not to one we compile and ship |

  A Linux or macOS build from source links the system's FFmpeg dynamically, with whatever
  that has (x264 included). That is the user's own combination and does not touch mj's
  licence. Statically linking LGPL code into the released executables is fine as long as
  users can relink them: mj's source is public and builds against any libav\*. FFmpeg's notice
  (with the IJG credit its LICENSE.md asks for), SVT-AV1's, the NVIDIA/AMD headers', libva's
  and libdrm's (both MIT, Linux only) and the LGPL 2.1 text are in `third_party/licenses/`, on
  the licence page and in the package's `licenses/`. Not yet:
  printing the exact FFmpeg configure line (`avcodec_configuration()`) somewhere.
- **In the viewer:** K appends the current view as a key, 3 s after the last one, to
  `<state file>.path.json` (or to the open path), creating it if needed. P opens that file
  and plays it in real time at preview quality; P again pauses and resumes. `mj
  anim.path.json`, or dropping a path file, opens it directly, with `anim.json` as its state
  file. With a path open, R restarts, `,`/`.` step a second (Shift: a frame), and Esc
  returns to the view from before. While paused, the view can be moved freely and appended
  with K. The path file is hot-reloaded and keeps the current time; a broken file keeps the
  last good path playing and shows its error. Not yet: a timeline strip in the overlay.
- **Video export in the viewer** (`app/video_export`, `app/video_overlay`): the open path, or
  the keys recorded with K, rendered into a video while the viewer runs. mjrender's loop and
  the viewer's share `video/path_video`:
  - `PathVideo` turns a path and the options (size, supersampling, shutter, fps, mjrender's
    `--set`, the export's quality overrides) into frames. Each moment of a frame is drawn by
    `gpu/tiled`, whose parts give the pixels of a whole draw whatever their size; a deep
    view's reference stays while it fits the next moment exactly and is otherwise
    `compute_reference(that moment)`. `prepare()` says what the next draw waits for (shaders,
    a reference), the caller provides it: mjrender waits and computes here
    (`render_next_frame`), the viewer's `PathVideoJob` polls the shader build and computes
    references on a thread.
  - The BLA table depends on the references and views drawn before (it is kept while it
    covers the view), so the export draws with a `Renderer` of its own, which sees the path
    alone from its first frame, as mjrender's does. Then the two make the same frames bit
    for bit, and the same file with a deterministic encoder (test `path_video`: mpeg4 into
    MP4, 2D with motion blur, deep zoom with a reference per frame, 3D with quality overrides,
    the viewer's side in slices of 2 ms; and by hand on the 780M: libx264 files byte-identical
    for a zoom to 1e-30).
  - `video/frame_queue` encodes on a thread of its own, which opens the writer, writes and
    finishes the file (VAAPI's device stays on it), fed through a queue of 1 to 4 frames
    (about 100 MB at most). mjrender pushes and waits, the viewer only pushes when there is
    room and otherwise keeps the frame and stops drawing. A cancel drops the queued frames,
    and the thread removes the partial file once the writer is closed; the viewer does not
    wait for that (a cancelled job winds down in the background, and is joined at exit or a
    code reload).
  - Time slices as the image export's: 12 ms per frame or more while the view itself draws
    slowly, half of it per part. The view stops refining after its first sample meanwhile.
  - Natively only: the web build has no FFmpeg and no threads. WebCodecs (`VideoEncoder`, with
    a muxer in JavaScript) could encode in the browser one day.
- **Limits for now:** 2D zoom videos go as deep as deep zoom does
  (`paths/deep_zoom.path.json` zooms 100 decades in 67 s); 3D stays fp32 (scale ≳ 1e-5).
  Frame-to-frame coherence is a later optimisation: reusing
  the previous frame's march distance as the starting t in 3D.
- **Tests:** the path tests check exact endpoints, that zooms are geometric and keep their
  fixed point, that rotations of 360° work, easing, field kinds and error messages. The SO(4)
  tests check the quaternion pair round trip and that single and double rotations are
  interpolated exactly. The video test encodes with FFmpeg's built-in `mpeg4` encoder,
  which every build has.

## 3D mesh export (for 3D printing)

Jan's app exports only PNGs. `mjmesh STATE.json -o out.stl [-o out.ply]` turns the 3D slice
of a state (frame axes 0–2, the same hyperplane `raymarch3d` shows) into a printable mesh.
The pipeline is hybrid, GPU for the field and CPU for the topology, and handles 1024³
(10⁹ voxels) in about 6 s and 0.4 GB on the laptop's integrated GPU (`src/mesh/`).

1. **Field, on the GPU** (`shaders/voxel_field.frag`, slab by slab into tiled targets, read
   back through two pixel-pack buffers so drawing and reading overlap). The field is −1
   where the orbit stays bounded, else the distance estimate. The solid is DE ≤ ε with
   `--thicken ε` (default one voxel), so filaments survive printing. This pass thresholds
   in the shader and returns one byte per voxel, packed into a 1-bit grid on the CPU.
   The escape radius is max(64, `raymarch.bailout`), since the DE is poor at Jan's 2.
2. **Cleanup, on the CPU, on the bit grid** (row-wise flood fills with 64-bit word
   operations, no recursion):
   - optional closing (`--close R`), for a minimum feature size;
   - **cavity fill:** every empty voxel not 6-connected to the box boundary becomes solid.
     That removes trapped voids, which cannot be printed, and the hidden inner shells that
     slicers choke on (`--no-fill` keeps them);
   - only the largest 18-connected component is kept (`--min-component` for others).
   Solid is 18-connected and empty 6-connected: exactly the pair the marching-cubes table
   implements, so the number of surfaces equals the number of components.
3. **Surface.** A second GPU pass recomputes the field only at voxels next to the surface,
   for sub-voxel vertex placement. Voxels the cleanup changed get ±half a voxel. Then comes
   marching cubes, with the case table generated from one face rule matching (18, 6):
   vertices welded by grid edge, and centroid vertices where a triangulation diagonal
   would join two edges of one face. The grid is padded with outside, so the box closes
   the mesh with flat cut faces. The result is a closed, consistently oriented 2-manifold
   by construction.
4. **Write** binary STL or binary PLY (vertex colours from Jan's palette) in millimetres
   (`--size-mm`, longest box side), standing as the 3D view shows it.
5. **Check, every run:** watertight, manifold, oriented, volume, area, Euler
   characteristic and size. A mesh that fails is written anyway, with exit status 1.

Measured (Radeon 780M): Jan's view at 384³ gives 0.73 M triangles in 0.45 s, and at 1024³
5.7 M triangles in 5.9 s. Cavity filling removes about 700–1700 inner shells there, 1–3%
of the triangles.

Open points:
- **Thickening fattens dust.** Where the slice crosses c outside M, the Julia sets are
  Cantor dust that the raymarcher never shows, but DE ≤ ε turns it into solid fins and
  "ears" (real c > 1/4 in Jan's view). `--thicken 0` or a tighter `--box` avoids it. A
  better policy, e.g. thickening only where the dust is near the bounded set, is undecided.
- **In the viewer** (`app/mesh_export`): the overlay runs the same `mesh_slice` in the
  viewer's GL context, natively and on WebGL 2, without stopping the frame loop. The
  pipeline is a stack of C++20 coroutines (`mesh/resumable.hpp`): a lazy `Task<T>` with
  symmetric transfer to the awaiting stage, and a `Budget` the stages `co_await` where they
  may pause; it records the innermost paused frame, which the driver resumes. mjmesh and
  the synchronous wrappers run the same coroutines with an unlimited budget, which never
  pauses, so there is one pipeline. The viewer resumes it once per frame until its slice is
  used up: at least 8 ms on the web and 12 ms natively, more while the view itself takes long
  to draw (up to half the measured frame time, at most 100 ms), so that on llvmpipe the
  export does not crawl at 8 ms per 300 ms frame. `mesh N Nms` overrides the minimum.
  Pause points: each band of 2¹⁸ pixels of a field draw (natively the PBO read-back of a
  slab stays synchronous; on the web each band is read back on its own, since WebGL 2
  cannot map buffers, as RGBA with the red channel kept), every 2048 rows of a flood fill's
  queue (`FloodFill::step`), every z-plane of the dilations and of the fill's final pass,
  every 16384 vertices coloured, and every 32768 triangles written; marching cubes runs per
  slab as the field pass delivers it. Around each step the GL
  state the viewer relies on is saved and restored (framebuffers, program, VAO, texture unit
  0, pack buffer and alignment, viewport, scissor). Without `EXT_color_buffer_float` the
  second pass is skipped and every vertex sits halfway between voxel centres (a terraced
  but still closed surface).

  Cancelling destroys the root task, and with it every stage's frame, its grids and its GL
  objects, at once; a half-written file is removed. A new request while one runs cancels
  it and starts afresh rather than queueing: the newest settings win, and nothing stale
  keeps the GPU busy. Tests run the pipeline with a budget that pauses at every chance and
  compare the mesh with the straight-through one, check the GL state at every pause, and
  cancel at several points (`tests/mesh/resumable_test.cpp`, `mesh_gpu_test.cpp`).

  Measured on jan_default (Chrome on the Radeon 780M; natively under Xvfb on llvmpipe, a
  Debug build):

  | | before: one frame | after: total (working) | frames: median, longest |
  | --- | --- | --- | --- |
  | web 256³ | 0.47 s | 0.88 s (0.51 s) | 16.7 ms, 20 ms |
  | web 1024³ | 22.6 s | 43.2 s (25.8 s) | 16.7 ms, 66 ms |
  | native 256³ | 0.83 s | 0.95 s (0.80 s) | 22 ms, 43 ms |
  | native 1024³ | 37.3 s | 43.4 s (37.3 s) | 22 ms, 154 ms |

  The web's working time grows by 14 %, mostly in the field (7.6 s to 20 s): draws of
  2¹⁸ pixels with a read-back each keep the GPU less busy than draws of 2²⁰. With
  `mesh 1024 12ms` the same export takes 32 s and the frames stay at 16.7 ms on this laptop;
  8 ms is the default for slower devices. The web build has no exceptions, so the
  resolution stops at 1024³ there (470 MB of the 2 GB heap for jan_default); natively,
  running out of memory is reported.
- Mesh settings are not state fields; `mesh.*` fields would let a state file carry them.
- The complex pair's orbit code is a copy of the one in `raymarch3d.frag`; share it as
  `shaders/orbit.glsl` (the R⁴ formulas share `orbit4.glsl` already).
- fp32 field, so zoom depth is limited as in the renderer; 32-bit indices; no decimation
  (MeshLab or Blender).

## Order of work

1. Skeleton: CMake presets, SDL3 + ImGui, GL program with hot reload, `ViewState` + JSON.
   CI from the first commit (build + unit + shader validation).
2. 2D slice of the (z₀, c) formula + headless `mjrender` + unit tests against `core/formulas`;
   render-regression job with the first goldens.
3. 3D raymarch of the same formula, Jan's flags at `jan`, comparison against reference PNGs.
4. Benchmarks, then flip flags one at a time.
   Animation paths and video (`core/path`, `mjrender --path`, `--video` via linked libav*): done.
5. Emscripten build.
6. Quaternion formulas: done. Then Jan's extras as needed.
7. Tan Lei; perturbation (2D deep zoom and BLA: done; 3D not yet).
8. `mjmesh`: 3D slice to STL/PLY for 3D printing: done (hybrid GPU field + CPU cleanup).

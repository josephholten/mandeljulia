# Performance review: where the time goes, what changed, what is left

A review of mj's rendering cost, native and web, with the changes on the `perf` branch and a
comparison with Fraktaler 3 (F3). Every number here was measured on the development laptop.

## How it was measured

- AMD Radeon 780M (integrated, radeonsi, Mesa 26.3.1), AMD Ryzen 7 250, Linux 7.2.
- Native: `mjbench` (median GPU time of 10 frames via `GL_TIME_ELAPSED`, after 2 untimed
  frames), 1920×1080, one sample per pixel. A/B runs interleave old and new shaders
  (`--shaders DIR`) in the same session, two rounds each. The machine was shared with other
  jobs, so single numbers move by ±10%; only differences that held across rounds are
  reported.
- Web: the `web` preset in headless Chrome 149 (`--headless=new`, `--use-angle=gl`, the real
  GPU: `ANGLE (AMD, AMD Radeon 780M ... OpenGL 4.6)`), driven over the DevTools protocol from
  Node. GPU time per draw comes from `EXT_disjoint_timer_query_webgl2`, injected into the
  page; frame gaps come from `requestAnimationFrame`. ANGLE's Vulkan backend does not start
  headless here (no `VK_KHR_surface`), so all web numbers are ANGLE on GL. SwiftShader was
  never used; the harness refuses a software renderer.
- Shader switches were timed with Mesa's and Chrome's shader caches cold
  (`MESA_SHADER_CACHE_DISABLE=true`, a fresh profile). With warm caches every switch looks
  instant, which hides the problem.
- Deep zoom video: `mjrender --path paths/deep_zoom.path.json --size 2560x1440 --ss 1`,
  wall time for 20-frame slices of the 2011-frame path.

## Where the time goes

**2D, fp32** (`slice2d.frag`): one loop of about seven instructions per iteration, so the
cost is iterations × pixels. Interior pixels run to the limit: 13–25% of the pixels in the
bench views, but most of the iterations.

**2D, deep zoom** (`slice2d_perturb.frag`): the same loop with the reference orbit fetched
from a texture, rescaled deltas and the rebasing tests, about 4.5× the fp32 cost per
iteration. Before this branch every pixel ran every iteration: the 1e-100 spiral (3217
iterations per pixel) took 290 ms, the 5e-21 minibrot (5141 per pixel, 30000 limit) 600 ms.
The reference orbit costs 0.6–1 ms (MPFR, 373 bits at 1e-100), negligible next to that.

**3D** (`raymarch3d.frag`): mostly shading, not the primary march. Turning off
shadows saves 15–30% (`3d_close` 40.7 → 28.1 ms); the march itself is 7–10%
(see the preview result below). Normals with orbit derivatives, soft shadows and AO dominate.

**Frame loop**: the viewer draws one accumulation sample per frame. While the view moves,
`update_resolution` holds frames near 33 ms by scaling the pixel count. At rest it goes back
to full resolution and accumulates 64 jittered samples. CPU time per frame is small; nothing
in the loop was a bottleneck.

**Web**: per frame the GPU does the same work as native (see below). The visible cost was
the shader compile on a feature switch: 0.7–1.3 s with the page frozen.

**Video**: before this branch, a frame near 1e-100 took 0.6 s at 2560×1440 (`--ss 1`),
almost all of it GPU iteration. With PNG output, encoding the PNG adds ~0.3 s per frame
on one CPU thread.

## Changes on this branch

One commit per change, all tests passing (`ctest --preset dev`: unit, shaders, render on
llvmpipe, mesh, mesh_gpu, video); the web preset builds.

### 1. Web: background shader compiles and prewarming (`91db47f`)

The web build never enabled `KHR_parallel_shader_compile`, so the first status query after
a build blocked until the compile finished. Now `Program` enables it via
`emscripten_webgl_enable_extension` and polls `COMPLETION_STATUS_KHR`, as on native.

That alone moved the freeze rather than removing it: on ANGLE's GL backend, Chrome's GPU
process still compiles on its main thread. So the viewer also **prewarms**: once the image
is complete (64 samples), it builds the raymarch variants one feature away from the
current one, one at a time. A prewarmed program does not bump `build_generation`, so its
completion does not restart the accumulation.

Feature switch in headless Chrome, cold caches, `jan_look` scene (ms):

| Switch | Before: freeze | Before: new image after | Parallel only: freeze / after | Parallel + prewarm: freeze at switch / new image after |
|---|---|---|---|---|
| AO on | 1133 | 1306 | 33 / (no variant needed) | none¹ / 45 |
| Depth of field | 666 | 786 | 1650 / 3055 | none¹ / 28 |
| Ghost colouring | 1300 | 1475 | 1067 / 2030 | 83 / 237 |
| Metallic material | 1333 | 1442 | 950 / 2185 | 267 / 41 |

¹ The harness still saw an 800 ms (AO) and a 1133 ms (DoF) freeze, but 2.5–3.5 s after the
switch: the prewarm builds of the *next* neighbours, which start once the new image is
complete. The page then shows a finished image, so a pause matters less, but it is not free.

Browsers: Chrome and Edge expose the extension. Safari exposes it, but WebKit bug 251514
reports that compiles still block. Firefox: Mozilla bug 1736076 is open, so behaviour there
is unverified (not tested; no Firefox or Safari on this machine). Where the extension is
missing, `Program` falls back to the blocking path and `prewarm()` does nothing, so nothing
gets worse. Natively, Mesa compiles in its own threads and switches never stalled.

### 2. 2D: periodicity check (`2419109`)

Brent's check with exact equality: an fp32 orbit that returns exactly to an earlier point
cycles forever, so stopping there gives the same result as running all iterations. Images
are **bit for bit unchanged** (goldens). The check runs between blocks of 16 plain
iterations, from iteration 64 on, so the inner loop is as short as before.

| Scene (ms) | Before | After |
|---|---|---|
| 2d_mandelbrot (500 it) | 1.85 | 1.22 |
| 2d_tilted (500 it) | 1.90 | 1.21 |
| 2d_seahorse (2000 it) | 15.8 | 15.0 |
| 2d_mandelbrot at 20000 it | 73 | 26 |
| 2d_seahorse at 20000 it | 129 | 116 |

What did not work (all measured, none committed):
- Checking every iteration: +50% on boundary-heavy views (seahorse 19 → 28.5 ms); the
  compare doubles a seven-instruction loop.
- Checking when `(n & 15) == 15`: still +20% on seahorse. The mask test alone is two more
  instructions per iteration.
- The 3D escape test (`escape_step`), in all three forms: 10–30% slower on every 3D scene.
  Rays end at the surface, where inside points have not settled into an fp32 cycle yet.
- At rebases in the perturbation shader (the state after a rebase is (w, e, branch), so an
  exact repeat means a cycle): never fired measurably, even at 100000 iterations. BLA
  already makes interior pixels of deep views cheap (next section).

### 3. Deep zoom: bilinear approximation, BLA (`7b2dc3f`)

F3's main idea, ported. Where δ is small next to Z, l steps of
δ ← (2Z + δ)δ + dc form one linear map δ ← Aδ + B·dc, valid while |δ| < r. A binary tree
per orbit (primary and critical) holds steps of 2^l iterations for l ≥ 3, built on the CPU
by merging pairs (single step A = 2Z, B = 1, r = 2⁻²⁴|Z|), with doubles plus explicit
exponents so A and B cannot overflow. It goes up as a second RGBA32F texture. At each
aligned iteration the shader climbs the tree while the step is valid and takes the longest
valid step. A step never crosses a rebase or the iteration limit. `escape_perturbed` on the
CPU runs the same algorithm, so unit tests check the table and its agreement with exact
iteration. Building takes 2.6 ms for the minibrot's 30001-point reference and 0.3 ms at
1e-100, so F3's multithreaded build is unnecessary here.

| Scene (ms, 1920×1080) | Before | After | |
|---|---|---|---|
| 2d_deep_minibrot (5e-21, 5141 it/px) | 619 | 215 | 2.9× |
| 2d_deep_spiral_1e-100 (3217 it/px) | 299 | 57 | 5.2× |
| 2d_deep_spiral_1e-50 (1611 it/px) | 172 | 61 | 2.8× |
| 2d_deep_spiral_1e-20 (640 it/px) | 79 | 60 | 1.3× |
| 2d_deep_spiral_1e-10 (317 it/px) | 45 | 59 | **0.76×** |
| 2d_deep_spiral_1e-100 at 1280×800 | 224 | 33 | 6.8× |

The 1e-10 view is slower: with few iterations per pixel the climb (dependent texture
fetches at every 8th iteration) finds little to skip. With `"bla": false` the shader still
carries the BLA code, which costs about 25% over the old shader (1e-10: 45 → 55 ms). See
"remaining opportunities".

**Images change**, deliberately, at the fp32 noise level, and they move *towards* exact
iteration: on the deep minibrot (14879 it/px at the test size) 75 of 360 sampled pixels
differ from direct MPFR iteration, against 293 of 360 without BLA (fewer rounded fp32
steps). Median smooth-count error against the double-precision twin: 0.0004 with BLA,
0.015 without. Three goldens were updated after inspection: deep_minibrot (59% of pixels
changed; the high palette frequency turns a sub-pixel shift into colour noise; shape and
interior identical), deep_julia_rabbit (64 pixels) and deep_misiurewicz_i (1 pixel).
`"bla": false` reproduces the old images bit for bit.

An early version raised the shader from 32 to 48 VGPRs: the per-orbit tree parameters and
a cycle state lived across the loop. That dropped occupancy from 16 to 10 waves and cost
~30% everywhere. Recomputing the tree parameters from `base` each iteration brought it back
to 32 (checked with `AMD_DEBUG=ps,stats`). A "fall-through" variant (BLA step, then a
normal iteration in the same loop pass) was 2.4× slower than the committed one: it
misaligns m for the next seven iterations.

**Deep zoom video** (2560×1440, `--ss 1`, 20 frames, wall time):

| Frames | Before | After |
|---|---|---|
| 1900–1920 (end of the path, near 1e-100), video | 12.0 s (0.60 s/frame) | 3.7 s (0.185 s/frame) |
| 1900–1920, PNG frames | 18.0 s | 10.0 s (PNG encoding now dominates) |
| 1000–1020 (mid-path), video, `bla=false` vs on | 13.5 s | 4.3 s |

For scale, the brief's figures for this zoom: F3 3.2 s/frame on the GPU and 3.8–4.5 s/frame
on the CPU; mj 0.45 s/frame on average over the whole path before this branch. The whole
path was not re-rendered (a multi-minute full-load job on a shared machine). The slices say
the deep half of it got about 3× faster.

**Web, after**: GPU time per frame matches native once the TDR bands are counted
(`k_band_steps` splits a deep frame into 3–15 draws). 1e-100: 3 × 18.4 = 55 ms (native 57);
minibrot: 15 × 13.3 ≈ 200 ms (native 215); 1e-20: 3 × 19.9 = 60 ms (native 60, web
before: 73); fp32 mandelbrot 3.45 ms (web before: 5.2). The coordinator's data point,
1e-100 at 1280×800 at 146 ms native and 183 ms web before BLA, is 33 ms natively now. An
early web measurement had shown 3D frames at twice the native median (50 vs 23 ms for
`3d_jan_default`, minimum 26 ms). That did not reproduce later (22.4 ms), so it was most
likely the GPU clocking down at the browser's light load.

### 4. 3D: coarser steps while moving (`bc7c728`), since removed

Removed later: longer steps jump over thin filaments, so the moving picture had another shape
than the still one. Now only bisection is left out while moving, and a slow view is drawn with
fewer pixels. What was measured at the time:

While the view moves, and for three frames after (so a drag slower than the frame rate
does not alternate), the viewer draws 3D samples with twice the march and shadow step and
without bisection. Iteration counts never change; they define the shape. At rest the
accumulation restarts at full quality, and offscreen rendering never previews, so goldens,
stills and videos are unchanged.

| Scene (ms) | Exact | Preview |
|---|---|---|
| 3d_close | 40.7 | 33.9 |
| 3d_jan_default | 26.2 | 24.2 |
| 3d_rotated | 22.7 | 18.3 |

A modest 8–20%, because shading dominates. Against resolution-only adaptation it buys about
5–10% more pixels per axis at the same 33 ms. The two controllers cannot fight: preview is
a fixed switch on the frames `update_resolution` treats as moving, and only lowers the
frame time it measures.

### 5. Web: F12 at deep zoom (`3fd3c6e`)

On the web, MPFR runs in a worker. A screenshot taken before the worker's reference arrived
made `prepare_reference` compute one in the page, in double-double: blocky. Now it keeps a
usable reference when the page cannot compute the needed precision, and F12 waits for the
worker's exact reference (overlay message) before saving. This was built and checked
natively; the deferred path was not exercised in a browser.

## Fraktaler 3 techniques, with verdicts

| F3 technique | mj before | Verdict |
|---|---|---|
| **BLA** (binary tree, ε = 2⁻²⁴, skip levels < 3, merge with c = max \|dc\|) | none | **Ported.** 3–7× on deep frames. Kept F3's parameters; A and B as complex numbers instead of real 2×2 matrices (z² + c is conformal), and an explicit exponent per entry so the table fits fp32 textures. |
| **Rebasing** (Zhuoran: rebase when \|Z + z\| < \|z\|) | already there, generalised to C² (critical orbit W, Julia planes) | Same rule. Nothing to take. |
| **floatexp** (float mantissa + int exponent per number, renormalised on every op) | one exponent per pixel for the whole delta vector (`δ = 2^e·w`), plain floats while exponents allow | mj's scheme is cheaper on a GPU (one exponent, renormalised only when \|w\| leaves [2⁻¹⁶, 2¹⁶]). Keep. |
| **Type selection ("wisdom")**: float / double / floatexp by exponent range and measured speed | fp32 always; rescaling handles range | Consumer GPUs run fp64 at 1/16–1/64 rate, so fp32 is the only fast type, and mj's fast path is already plain floats when exponents allow. Not useful as such. The useful part of the idea is choosing a variant per view; see the BLA-off variant below. |
| **Reference storage**: complex\<T\> per iteration, no compression | RGBA32F texels, float or mantissa + exponent for tiny Z | Equivalent. |
| **Reference cut at its period**, wrapping by rebase | full orbit to the limit | Not adopted. The orbit costs 1 ms and 0.5 MB at 30000 iterations; the gain would be memory and BLA build time, both already small. |
| **Multithreaded BLA build** | — | Unnecessary: 2.6 ms single-threaded for 30001 points. |
| **128×128 tiles, synchronous per tile** on the GPU | whole frame, split into row bands only to stay under the driver's GPU timeout | Keep mj's. F3's per-tile map/wait leaves the GPU idle between tiles, which is part of why F3 takes 3.2 s/frame on the GPU here. |
| **Derivatives through BLA**, interior early-out when \|dZ\| < 1/1024 (CPU only) | no derivatives in 2D perturbation | Interior early-out is a candidate (below); derivatives would only matter for distance-estimate colouring of deep 2D views. |
| **MPFR reference**: one thread, `(x+y)(x−y)` squaring | one background thread, MPFR (worker on the web) | Same approach; at 0.6–1 ms per reference it is not a bottleneck. |

## Not done, with reasons

**Adaptive iterations (`iterations_mode: fixed | auto`)**: designed, measured, not
implemented. The motion half alone (a lower cap while moving) is unsafe: at a 2000
iteration cap the 5e-21 minibrot is entirely black (every pixel hits the cap), so a moving
deep view would blank out. On fp32 views the cap pays: seahorse at a 30000 limit takes
155 ms per frame, 21 ms at 2000. A safe version needs the content-driven half: the fraction
of pixels at the limit and the escape-count distribution. That means reading back a small
values probe (e.g. 64×36 with `RenderOutput::values`) every few frames. In mj that is a
second program variant per view, which on the web is exactly the compile stall change 1
fought. The cap would then follow KF's rule (raise while more than a small fraction of
pixels sit at the limit and the escape counts near it keep growing), with the per-frame
work budget already enforced by `k_band_steps`. A reference for a raised limit can be
requested through `ReferenceJob::request` with a modified state copy. On the default:
`fixed` should stay the default for 2D, because state files, PNG metadata and paths must
reproduce the same image, and `auto` changes the image with the hardware. As an opt-in for
exploring it is worth having. With BLA, deep views now need it much less: the minibrot at a
100000 limit renders in 290 ms.

Since then implemented as an opt-in, content-driven and without the motion half, with the
probe in the viewer and the count stored in the state: `iterations_mode: adaptive`, measured
in [flags.md](flags.md).

## Remaining opportunities, ranked

1. **A BLA-free shader variant** chosen per view (as the raymarcher's feature variants
   are): `"bla": false` and views where the table is ineffective (few iterations per
   pixel, e.g. 1e-10) would get the old speed back, +25–30% there. Cheap to do with the
   existing `ProgramFeature` machinery. The choice could use the table itself (the share
   of level-3 entries whose radius covers the view's |dc|).
2. **Content-driven adaptive iterations**, as above: up to ~7× on high-limit fp32 views
   while moving. Needs a values probe and care on the web.
3. **3D shading cost**: shadows are 15–30% of a frame and soft shadows/AO more. Candidates:
   shadow and AO rays at half resolution, upsampled with depth; fewer shadow steps while
   moving (the preview already doubles their length). The march itself is only 7–10%.
4. **Video and PNG output**: with BLA, PNG encoding (one thread, ~0.3 s per 2560×1440
   frame) now costs more than rendering (0.185 s). Encoding frame k while rendering k + 1,
   or compressing with a faster zlib level, would roughly halve PNG paths. CPU-heavy, so
   it needs a measurement window of its own.
5. **Perturbation interior early-out** (F3's |dZ| test, or KF's "maximum perturbation
   iterations"): interior pixels of deep views. BLA already removes most of that cost, so
   probably small.
6. **Web prewarm pauses**: the prewarm compiles themselves still freeze Chrome briefly at
   rest. Scheduling them in `requestIdleCallback` slices would not help, since one compile
   is one blocking task in the GPU process. Better candidates: prewarm only the one or two
   features most often switched, or shrink the variant count by moving rarely used features
   to uniforms.

## Lessons

- Render goldens are llvmpipe images: run them through `ctest` (which sets
  `LIBGL_ALWAYS_SOFTWARE=1`), not by starting `mj_render_tests` directly. On the Radeon
  every fp32 2D golden "fails" by up to 19% of pixels without anything being wrong.
- Shader cache state decides switch-stall measurements: with Mesa's disk cache warm, the
  old web build's 1.1 s freeze measured 117 ms.
- In loops of a handful of instructions, any extra per-iteration test costs 20–50%. Checks
  belong between blocks of iterations.

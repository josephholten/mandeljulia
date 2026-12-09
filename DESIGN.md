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
| Language | C++20, CMake + presets | |
| Window/input | SDL3 | Same code on Linux, Windows, Emscripten |
| Graphics | Native: OpenGL 4.6 core (4.1 core on macOS). Web: WebGL2 | One API family. Native uses compute, SSBOs and timer queries where they pay off; macOS and web get a capability-gated subset (see "Web build") |
| Shaders | GLSL + small `#include`/`#define` preprocessor, version shim (`330 core` / `300 es`) | Runtime-compilable, so hot reload needs no extra toolchain. Slang remains an option later |
| UI | Dear ImGui, inside the render window | Replaces the separate tkinter window |
| PNG | libspng or stb_image_write, plus our own iTXt chunk | State embedded as JSON |
| Tests | doctest | Small, fast compile |
| Precision | double now; MPFR later (optional dependency) | Deep zoom |

Dependencies are fetched with FetchContent and pinned. MPFR comes from `find_package`, with vcpkg on Windows.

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
      perturb/       (later) MPFR reference orbit, BLA tables
    gpu/           # GL 4.6 core native, ES 3.0 web; features gated by a caps struct
      caps.*         queried once: compute, SSBO, timer queries, float RT formats, fp64
      program.*      compile with includes/defines, capture log, keep last good program
      renderer.*     passes: slice2d, raymarch3d, accumulate, present; tiled offscreen render
                     (each pass picks its best path from caps; the web path is a fallback,
                     never the native default)
      timer.*        GPU timer queries for frame/pass timings
    app/           # SDL3 + ImGui, thin
      main.cpp  input.cpp  ui.cpp  hotreload.cpp
    cli/
      mjrender.cpp   state.json -> PNG + timings, no window (tests, benchmarks, batch renders)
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
- the hand-off for hot restart.

## 2D and 3D slices share one camera

Space is R⁴ ≅ C² as (z₀, c), or the quaternions. The camera is an affine frame: an origin plus an orthonormal 4×4 matrix.

- **2D slice:** the plane spanned by frame axes 0 and 1. This gives escape-time images; deep zoom and Tan Lei live here.
- **3D slice:** the hyperplane spanned by axes 0–2, raymarched. This is what Jan's app does.

Switching between them keeps the camera, so it is a view mode, not a separate program.

## Behaviour flags (Jan heuristics vs. exact)

Each flag has a value `jan`, which reproduces the original, and one or more alternatives. Every flag starts at `jan` so reference images match. We switch a default only after comparing images and benchmarks. Flags are uniforms: uniform branches are coherent and nearly free. A flag becomes a `#define` variant only if measurements say so.

Candidates found so far. None is confirmed as a bug yet.

| Flag | Jan | Alternative | Expected effect |
|---|---|---|---|
| `bailout` | R = 2 (`dot(z,z) > 4`) | R ≫ 2 (e.g. 2⁸), or max(2, R_c) | R = 2 makes `\|z\| log\|z\| / \|z'\|` and smooth colouring inaccurate. Fixed R = 2 is also not a valid escape test for \|c\| > 2 in (z₀,c) mode. Changes the shape of the iteration-limit surface slightly |
| `de_norm` | Frobenius norm of the full Jacobian | \|Jᵀẑ\|, the gradient already computed for the normal | Frobenius overestimates \|∇\|z\|\| (up to 2× for a conformal 4×4 map), so DE steps are too short. Likely fewer steps, same image |
| `de_scale` | 0.5 · DE, then 0.9 · step | explicit factor | Speed/safety trade-off made visible |
| `hit_eps` | fixed world-space (`STEP_SIZE` = 0.005) | pixel-footprint cone, ε ∝ t · pixel angle | Detail stays constant with distance; fewer wasted steps far away |
| `march_no_de` | step = max(h, 1/(n + 75)) | — | Escape-count heuristic; keep as-is behind the flag |
| `mid_guard` | extra full-iteration orbit at the midpoint for steps > 0.02 | off / cheaper test | Costs one extra orbit per long step. Catches thin features — measure both |

Checked and correct: the Jacobian normal uses Jᵀẑ (the true gradient of \|z_n\|), and the derivative recurrences for quaternion Mandelbrot and Julia are right. Still to check: the sign convention of the normal for interior hits, and the smooth-colouring formula.

## Performance plan

- A lean shader per mode: a few hundred lines, not Jan's ~4k. Compile in under a second, which also makes hot reload pleasant.
- DE marching with a pixel-cone ε. Bounding-sphere clip, as Jan does.
- Normal from the same orbit pass (Jacobian reuse — Jan already does this).
- Progressive rendering: reduced resolution while moving, accumulate when still, cancel on input.
- Adaptive iteration limit from zoom level.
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

## Formulas: no expression parser

Jan's expression compiler only serves his complex-function-graph mode, which is unrelated to the fractals. A parser for user formulas isn't worth it:

- **Built-in formulas are GLSL files with a fixed interface:** `formula_<name>.glsl` defines the iteration step and its Jacobian, and is selected by a define. A new formula means a new file, hot-reloaded like any shader. GLSL *is* the expression language, and you write it anyway.
- **DE, normals and perturbation need more than the expression.** They need the derivative, which a GLSL file provides by hand or via a small dual-number helper. Perturbation needs a formula-specific delta recurrence, and the CPU oracle needs a C++ twin. A parser would provide none of these.
- **The cost:** a custom formula has no CPU oracle, so it is covered only by image tests. Built-in formulas get a hand-written C++ reference.
- **Revisit** only if the web version should accept user formulas, since web users can't drop in files.

## Headless rendering

`mjrender` links only `core/` and `gpu/` — no SDL, no ImGui, no window, no display server.

- **Linux:** EGL with `EGL_MESA_platform_surfaceless` (or `EGL_EXT_platform_device` on NVIDIA), a GL 4.6 core context, rendering into an FBO. Works on the laptop's radeonsi and on Mesa llvmpipe in CI.
- **Windows:** WGL needs a device context, so a never-shown 1×1 window. No interaction, works in a service or CI session. Without a GPU, Mesa llvmpipe from mesa-dist-win (an `opengl32.dll` next to the exe).
- A small context abstraction: `gpu/context_egl.cpp`, `gpu/context_wgl.cpp`. The interactive app keeps using SDL's context.
- Tiled rendering and row-streamed PNG writing, so the output size is bounded by time, not by VRAM or RAM.
- Output: PNG with the state in iTXt, plus timings and stats (march steps, iterations) as JSON.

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

**The overlay is a fixed strip along one edge**, toggled with a key and drawn with ImGui. It shows:

- the state file name, its reload status and any errors;
- the current state, by default only values that differ from the defaults (formula, slice frame, zoom, iterations, palette, flags);
- the 4D cursor coordinates, needed to pick c for a Julia view;
- timings: ms per pass, march steps per ray, iterations per pixel.

Simple edits happen in the overlay: iterations, exposure, palette, and flag toggles. Overlay edits stay in memory and are marked as unsaved until Ctrl+S writes the file. A file change on disk with unsaved edits shows a conflict instead of overwriting silently.

**What text files can't do, and the window does:**

- navigation (keyboard and mouse);
- picking with the mouse: c from the M view, the light position;
- A/B toggling a flag with one key, `jan` vs. the alternative, for comparing heuristics.

**Web:** there are no files to edit there, so the overlay is the whole UI and the URL hash holds the state. The overlay's edit features must therefore cover the basics, but nothing more.

## Hot reload

- **Shaders:** in dev builds, load `shaders/` from the source tree and poll file modification times (~4 Hz). Polling is portable — no inotify vs. ReadDirectoryChangesW split — and negligible in cost. On a compile error, keep the old program and show the log in an ImGui overlay. Release and web builds embed the shaders.
- **Host code ("hot restart"):** on rebuild, or a key press, serialise `ViewState`, `exec` the new binary with `--state`, and restore window geometry. This is portable and robust. Reloading code as a DLL (cr.h-style) is fragile on Windows (file locking, PDBs), so it's not planned unless restart proves too slow.
- **Web:** a reload keeps the state via the URL hash; the dev server triggers a reload on shader change.

## Web build: a subset, never a constraint

Rule: the shared code is the core math (`core/`, `shaders/formula_*`, march/shade). Anything
where native can do better goes behind `caps`, so it never sinks to the web's level. The web
build gets the 2D slice, the basic 3D raymarch, state links and PNG download. Deep zoom and
Tan Lei come to the web later, if at all.

Known issues, and what they force on the design (most also help native):

| Issue | Consequence |
|---|---|
| Browser must regain control every frame | SDL3 callback main loop (`SDL_AppIterate`) on all platforms. No blocking loops: tiled export, reference orbits etc. are incremental jobs. Native benefits too (responsive UI, cancel) |
| GPU watchdog: one long draw kills the WebGL context (Windows TDR ≈ 2 s hits native too) | Every heavy pass is tiled or progressive with a per-dispatch time budget. Handle WebGL context loss |
| Shader compile via ANGLE → HLSL is slow for big shaders with loops | Lean shaders (already a goal); no 4k-line uber-shader |
| No fp64 in WebGL2/WebGPU | Deep zoom via perturbation + floatexp (better than fp64 anyway; consumer fp64 runs at 1/16–1/32 rate). Native may still offer fp64 as an option |
| No compute shaders in WebGL2 | Native uses compute where it measurably helps (histogram colouring, BLA builds, stats); web uses fragment fallbacks or lacks the feature |
| GPU timer queries usually disabled in browsers | Benchmarks are native-only |
| Threads need SharedArrayBuffer → COOP/COEP headers (GitHub Pages can't set them; coi-serviceworker workaround) | CPU work (MPFR orbits) runs behind a job API: `std::thread` native, a worker or chunked on web. MPFR/GMP in wasm works, but slower and +~1 MB |
| No filesystem | Save = download, load = drag & drop / file picker; shaders embedded; hot reload via dev-server polling |
| wasm32 memory (≤ 4 GB) | Stream tiles row-wise into the PNG encoder instead of assembling in RAM (also helps native giant exports) |
| Browser owns F1/F5/F11/F12, Ctrl+W, …; pointer lock and fullscreen need a user gesture | Remappable keybindings; web defaults avoid browser keys |
| Float render targets need `EXT_color_buffer_float`; linear filtering of float textures isn't guaranteed | Check in `caps`; nearest-filtering fallback |
| `highp` must be declared in ES fragment shaders | Handled by the version shim |

Alternative considered: WebGPU on both sides (Dawn/wgpu-native + browser WebGPU, WGSL or
Slang → WGSL). It brings compute to the web too and uses one API everywhere. The costs: no
fp64 on native either, a heavy native dependency, and Jan's GLSL needs translating. Worth
reconsidering if web compute becomes important (e.g. deep zoom on the web).

## Deep zoom readiness (built in from day one, implemented later)

The shader never sees absolute coordinates. It gets the frame orientation and positions relative to a CPU-held origin (double now, MPFR later). That is exactly where perturbation plugs in:

- a reference orbit at the origin, computed on the CPU and uploaded as a float texture;
- the shader iterates deltas, δₙ₊₁ = 2Zₙδₙ + δₙ² + δc, valid on tilted planes in C²;
- glitch detection and rebasing, BLA, then floatexp beyond 1e-308.

The 3D raymarcher works in the same delta coordinates.

## Tan Lei demo

Since f_c(0) = c, the Mandelbrot set is also {c : the orbit of z₀ = c is bounded}. So in (z₀, c) space:

- the diagonal plane {z₀ = c} is a copy of M;
- the plane {c = c₀} is J_{c₀};
- both pass through (c₀, c₀).

The demo picks a Misiurewicz point c₀ (Newton on f^{k+p}(c) = f^k(c)), zooms in, and rotates the 2D slice plane from the diagonal to the vertical around (c₀, c₀), interpolating the complex scale factor. This needs only the 2D slice mode, SO(4) paths and `misiurewicz.*`. Deep zoom makes it more striking, but it works at fp32 zoom levels first.

## Order of work

1. Skeleton: CMake presets, SDL3 + ImGui, GL program with hot reload, `ViewState` + JSON.
   CI from the first commit (build + unit + shader validation).
2. 2D slice of the (z₀, c) formula + headless `mjrender` + unit tests against `core/formulas`;
   render-regression job with the first goldens.
3. 3D raymarch of the same formula, Jan's flags at `jan`, comparison against reference PNGs.
4. Benchmarks, then flip flags one at a time.
5. Emscripten build.
6. Quaternion formulas, then Jan's extras as needed.
7. Tan Lei; perturbation.

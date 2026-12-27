# A tour of mj

mj draws one object: the set of pairs (z₀, c) ∈ ℂ² whose orbit under z ↦ z² + c, started at
z₀, stays bounded. Every picture is a **slice** of that four-dimensional set. A 2D view is a
plane through it, and a 3D view is a hyperplane, raymarched as a solid. The Mandelbrot set,
all Julia sets and Jan's 3D objects are different slices of the same thing.

World coordinates are (Re z₀, Im z₀, Re c, Im c). A state file says where the slice is:
`frame.origin` is a point in ℂ², `frame.axes` are four orthonormal columns (the first two
span the screen; in 3D the third points into it), and `frame.scale` is half the view
height. Every image below comes with its state file in [`tour/`](tour/), so it can be
opened, explored and re-rendered.

The first half is a walk through the tools as I use them: the viewer, headless renders,
Jan's heuristics and the benchmarks, animations and video, and 3D printing. The second half
is a gallery of views worth knowing, with the mathematics behind each.

## The viewer

```sh
./build/release/mj docs/tour/mandelbrot.json
```

- **Navigation.** Drag to pan and scroll to zoom about the cursor, in 2D; the right button turns
  the slice out of its plane. In 3D, drag orbits the centre and the wheel dollies towards it; the
  right button pans, carrying the centre along, and M flies: the mouse turns the view about the
  eye. A double click makes the point under it the centre. When the view rests, frames are
  averaged into a smoother image (up to 64 samples, shown in the overlay). W/A/S/D and Space/C
  move, the arrows and Q/E turn, +/− change their speed, and Ctrl makes the mouse 10 times finer.
  Shift is the interesting key: with it, moving and turning go through the fourth dimension, so
  the slice can be moved and turned anywhere in ℂ². Ctrl+Z undoes. In 3D the axes in the bottom
  left corner show how the view is turned, which axis it faces and which one is hidden.
- **Commands.** Enter opens the console: `center c=-0.75+0.1i scale=0.01` goes to a point,
  `look c=1` faces along an axis, `turn yaw4=90` turns exactly, `where` prints the view as such
  commands. A name without a value, `set fov` or `center c.im`, puts the mouse wheel on it until
  Esc.
- **The state file is the UI.** Ctrl+S writes the view into the file, R jumps back to the
  view the file holds, and Ctrl+R reloads it. The file is watched, so editing it in an
  editor next to the window updates the picture on every save. The backtick shows the overlay: switches for 2D/3D and
  Mandelbrot/Julia, the common sliders, every field of the state under *fields*, the
  console and the log, the frame time and every key.
- **Screenshots remember their view.** F12 writes a PNG next to the state file, 2×2
  supersampled, with the state embedded in it. Dropping that PNG, or any state file, onto
  the window opens its view.
- **Errors go to stderr too.** A state or path file that doesn't load, a failed save or
  screenshot and shader compile errors appear in the overlay and are printed, so they can
  be read in the terminal mj was started from.
- **Shaders are hot-reloaded too.** A development build reads the GLSL from its source tree
  and recompiles on save, keeping the last working program while a broken one shows its
  error in the overlay. A release build does the same with
  `mj --export-shaders DIR` followed by `mj --shaders DIR view.json`.

## Headless renders

`mjrender` renders without a window. On Linux it uses EGL, so it works over SSH and in CI.

```sh
./build/release/mjrender --size 3840x2160 --ss 3 --out-dir renders docs/tour/*.json
./build/release/mjrender -o print.png --size 7680x4320 --ss 3 screenshot.png
./build/release/mjrender --set raymarch.normal=escape --set iterations=1000 view.json
```

The second line re-renders a screenshot from the state embedded in it. `--set` overrides any
field for one run, written as in the state file, so nothing has to be edited to try a
variation.

## Jan's heuristics, measured

Every place where Jan's renderer uses a heuristic that could be done more exactly is a
behaviour flag under `raymarch`. The default is always Jan's behaviour, so mj reproduces his
images. [flags.md](flags.md) compares each alternative, with images and timings from
`mjbench`:

```sh
./build/release/mjbench bench/3d_*.json
./build/release/mjbench --set raymarch.normal=escape bench/3d_*.json
```

`mjbench` reports the median GPU time per frame and the work behind it (march steps per
ray, or iterations per pixel). The clearest result is the surface normal:

| Jan's `normal: shading_limit` | `normal: escape` |
|---|---|
| ![](images/flags-close-jan.jpg) | ![](images/flags-close-escape.jpg) |

Jan takes the gradient of |z₁₆₀| at the first sample that stays bounded. Inside the set,
z₁₆₀ sits on an attracting cycle, and which point of the cycle it is flips the gradient's
sign from region to region: those are the dark blotches. The gradient at the last escaping
sample, just outside the surface, points away from the set as a normal should, at the same
cost. Bisection (`refine: bisect`) costs 25–80% for little visible gain, and the distance
estimate march (`march: distance`) is 2–3× faster but draws a fattened object. That makes
it a candidate for the preview while moving.

## Animations and video

Press K in the viewer to append the current view as a keyframe to `<state>.path.json`, and
P to play it back in real time. P pauses and resumes, R restarts, `,` and `.` step a second
back or forward (Shift: one frame), and Esc leaves the path and returns to the view from
before. While paused, you can move the view and append it with K. `mj anim.path.json`
opens a path directly, and so does dropping one onto the window. The file is hot-reloaded,
so retiming a key in the editor shows up at once. The path file is plain JSON. Each key builds on the one
before, with any partial state or relative steps:

```json
{"schema": 1, "fps": 30, "base": "../states/jan_default.json",
 "keys": [
   {"t": 0},
   {"t": 8,  "rotate": [[0, 2, 360]]},
   {"t": 14, "rotate": [[2, 3, 180]], "ease": "in_out"},
   {"t": 20, "move": [0, 0, 0, 0.3], "zoom": 2}]}
```

Between keys the zoom runs at constant speed, the target of a zoom stays put on screen, the
axes take the shortest rotation in SO(4) plus any relative `rotate` (so a full 360° turn
works), and other fields interpolate by kind. Then:

```sh
./build/release/mjrender --path view.path.json --size 1920x1080 --shutter 4 \
    --out-dir frames --video view.mp4
```

- `--video` encodes through FFmpeg's libraries, linked into mjrender, taking the best
  encoder available (x264, SVT-AV1, or the operating system's or GPU vendor's).
  `--codec av1` and `--crf` choose the format and quality.
- `--out-dir` also writes every frame as a PNG carrying its state. Frames already there are
  reused, so an interrupted render continues where it stopped. `--frames 300:600` renders a
  range.
- `--shutter 4` averages four moments of each frame: motion blur, which fast 4D rotations
  need to avoid strobing.

`paths/` has three examples: a 3D turntable followed by a turn through the fourth dimension
(`jan_turntable.path.json`), the rotation from the Mandelbrot set into a Julia set
(`mandelbrot_to_julia.path.json`), and the Tan Lei demo (`tan_lei.path.json`). The last two appear in
the gallery below.

## 3D printing

`mjmesh` turns the 3D slice of a state into a mesh that slicers accept without repair:

```sh
./build/release/mjmesh docs/tour/mesh_mandelbrot_mountain.json --resolution 384 \
    --box -2.1,0.6,0,2.05,-1.3,1.3 --size-mm 100 -o mountain.stl
```

1. The GPU evaluates the distance estimate on a voxel grid over the box (default: a cube
   of half-size `raymarch.bound_radius`). The solid is where the distance is at most
   `--thicken` (default one voxel), so filaments thinner than a voxel survive printing.
2. The CPU cleans the 1-bit grid. It fills every enclosed cavity, which can't be printed
   and leaves hidden inner surfaces that confuse slicers, and keeps only the largest
   connected piece. `--close R` also bridges gaps of up to R voxels.
3. A second GPU pass refines the field next to the surface, and marching cubes extracts a
   closed, consistently oriented mesh, with flat faces where the box cuts the object.
4. The result is binary STL, or PLY with Jan's colours, in millimetres. Every run reports
   whether the mesh is watertight, manifold and oriented, plus its volume and size.

The print stands as the 3D view shows it: screen right is X, into the screen is Y, screen up
is Z. So the view's axes decide what lies on the build plate.

### Two prints, checked with PrusaSlicer

Both meshes below loaded into PrusaSlicer 2.9.7 (open source, AGPL) and sliced from its
command line with generic settings: 0.4 mm nozzle, 0.2 mm layers, automatic supports.
PrusaSlicer reported each one as **manifold, one part**, with nothing to repair. The
renders are from `f3d`, and the layers below them are drawn from the G-code PrusaSlicer
wrote.

| The Mandelbrot mountain | Jan's solid, cut at c = 1/4 |
|---|---|
| ![](images/tour/mesh_mountain.jpg) | ![](images/tour/mesh_julia_family.jpg) |
| [`mesh_mandelbrot_mountain.json`](tour/mesh_mandelbrot_mountain.json) with `--box -2.1,0.6,0,2.05,-1.3,1.3`: the slice Im z₀ = 0 cut at Re z₀ = 0, standing on its cut face. The solid is symmetric under z₀ ↦ −z₀ (both give the same z₁), so the cut loses nothing. 1.49 M triangles, 96 × 84 × 76 mm. | [`real_julia_family.json`](tour/real_julia_family.json) with `--box -1.9,1.9,-1.3,1.3,-2.05,0.25`, which ends the box at c = 1/4 and removes the dust beyond it. It prints standing on that cut face (`--rotate-x -90` in PrusaSlicer). 0.77 M triangles, 100 × 60 × 57 mm. |
| 394 layers, about 9 h 13 min, 33 m of filament (≈ 98 g PLA); supports only under the overhang towards c = −2 | 302 layers, about 3 h 26 min, 13.7 m of filament (≈ 41 g PLA); supports only at the two narrow sides of the base |

![](images/tour/mesh_mountain_layers.jpg)

The mountain's first layer (left) is the Mandelbrot set, as a filled toolpath, with
supports in blue. At 30 mm (right), z₀ ≈ 0.8: the section is the set of c for which the
orbit of 0.8 stays bounded, a smaller and rougher relative of M.

![](images/tour/mesh_julia_family_layers.jpg)

The Julia solid's first layer is the cauliflower K_{1/4}, the face it stands on. Every
layer above it is another real Julia set K_c, here at 20 mm.

```sh
./build/release/mjmesh docs/tour/real_julia_family.json --resolution 384 \
    --box -1.9,1.9,-1.3,1.3,-2.05,0.25 -o julia_family.stl
prusa-slicer --info julia_family.stl
prusa-slicer --export-gcode --layer-height 0.2 --support-material --support-material-auto \
    --rotate-x -90 julia_family.stl -o julia_family.gcode
```

One thing still to decide: thickening by the distance estimate also turns Cantor dust into
solid. Where the slice passes through values of c outside M, the Julia sets are dust that the
raymarcher never shows, but within one voxel of it everything becomes solid, which gives fins
and "ears". Cutting the box at the edge of M, as above, or `--thicken 0` avoids it.

## Gallery

The rest of the tour is a collection of views, each with its state file and the
mathematics that explains it.

### The Mandelbrot set and its valleys

![](images/tour/mandelbrot.jpg)

[`mandelbrot.json`](tour/mandelbrot.json): the plane z₀ = 0, with c on screen. Colour is
the smooth escape count outside, black inside. The big cardioid is where z ↦ z² + c has an
attracting fixed point. Each bulb attached to it is where an attracting cycle of one period
takes over.

![](images/tour/seahorse_valley.jpg)

[`seahorse_valley.json`](tour/seahorse_valley.json): the gap between the cardioid and the
period-2 bulb, around c = −0.75 + 0.1i. At the bottom of the valley, c = −3/4, the fixed
point's multiplier is exactly −1, a parabolic point. Approaching it, orbits spiral more and
more slowly, and the boundary curls into seahorse tails. The escape count grows like 1/distance: for
c = −3/4 + iε it is about π/ε, the famous appearance of π found by Dave Boll.

![](images/tour/seahorse.jpg)

[`seahorse.json`](tour/seahorse.json): one seahorse, at the well-known coordinates
c ≈ −0.743645 + 0.131825i, about 500× magnified. Double spirals inside spirals: the
boundary near points whose orbits rotate slowly.

![](images/tour/elephant_valley.jpg)

[`elephant_valley.json`](tour/elephant_valley.json): the same thing on the other side of the
cardioid, near the cusp c = 1/4, where the fixed point's multiplier is +1. The
"elephants" are bulbs of increasing period, with trunks that are their decorations.

![](images/tour/minibrot.jpg)

[`minibrot.json`](tour/minibrot.json): a small copy of the whole set on the needle, at the
period-3 centre c ≈ −1.7549, about 57× magnified. These copies are everywhere in the
boundary (renormalisation: near such a c, the third iterate f³ behaves like a quadratic map
again). The spikes radiating from it are its own decorations.

### Julia sets: the same set, the other plane

Rotating the screen from the c-plane to the z₀-plane, with c fixed, gives the filled Julia
set K_c. In mj that is the default axes (identity), with the origin's c-coordinates set.

| | |
|---|---|
| ![](images/tour/douady_rabbit.jpg) | ![](images/tour/dendrite.jpg) |
| [`douady_rabbit.json`](tour/douady_rabbit.json): c ≈ −0.1226 + 0.7449i, centre of the period-3 bulb. The attracting 3-cycle's basins form the "ears", meeting three at a time at every pinch point. | [`dendrite.json`](tour/dendrite.json): c = i. The critical orbit 0 → i → −1+i → −i → −1+i … lands on a repelling 2-cycle, so there is no interior: K_c is a tree (dendrite). |
| ![](images/tour/siegel_disk.jpg) | ![](images/tour/seahorse_julia.jpg) |
| [`siegel_disk.json`](tour/siegel_disk.json): c = e^{2πiθ}/2 − e^{4πiθ}/4 with θ the golden mean, so the fixed point's multiplier is e^{2πiθ}. Siegel's theorem gives a disk around it on which f is conjugate to that irrational rotation: the big black regions are the disk and its preimages, foliated by invariant circles on which orbits rotate forever. | [`seahorse_julia.json`](tour/seahorse_julia.json): c from seahorse valley (−0.7453 + 0.1127i). The Julia set repeats the spirals of the parameter plane around c. |

The path [`paths/mandelbrot_to_julia.path.json`](../paths/mandelbrot_to_julia.path.json) makes the
link visible. It zooms into seahorse valley, then rotates the screen plane by 90° in the
planes 0–2 and 1–3, from the c-plane into the z₀-plane, ending on the Julia set of the
point it zoomed into:

![](images/tour/mandelbrot_to_julia_path.jpg)

### Tan Lei: where the two planes agree

At a **Misiurewicz point** c₀ (the critical orbit lands on a repelling cycle), Tan Lei proved
that M near c₀ and J_{c₀} near c₀ are asymptotically similar. Zoom in on both, and they
become the same picture up to a complex scale factor λ. For c₀ = i it can be computed by
hand. One step sends c₀ to the repelling 2-cycle point a = −1 + i, and with
a(c) = (−1 − √(−3 − 4c))/2 its continuation,

  λ = (f_{c₀})′(c₀) / (d/dc)[f_c(c) − a(c)]|_{c₀} = 2i / ((4/5)(1 + 2i)) = 1 + i/2.

So M − i ≈ λ (J_i − i): show J_i around i at scale 0.01, and M around i at scale
0.01 · |λ| ≈ 0.0112 with the screen axes rotated by arg λ ≈ 26.57°:

| J_i near i | M near i, scaled and rotated by λ |
|---|---|
| ![](images/tour/tan_lei_julia.jpg) | ![](images/tour/tan_lei_mandelbrot.jpg) |
| [`tan_lei_julia.json`](tour/tan_lei_julia.json) | [`tan_lei_mandelbrot.json`](tour/tan_lei_mandelbrot.json) |

The two renders agree branch for branch, which also checks the arithmetic.

In ℂ² both sets are planes through the single point (c₀, c₀): the diagonal z₀ = c (a copy of
M, see below) and the vertical c = c₀ (J_{c₀}). The same linearisation works for every
complex line through that point, (c₀ + αt, c₀ + βt). The point is roughly bounded iff
κt ∈ J − a with κ = 2iα + (4 − 2i)β/5, so every such plane shows the same picture up to
a similarity. [`paths/tan_lei.path.json`](../paths/tan_lei.path.json) zooms into i on the diagonal,
turns the plane 90° into the Julia plane, and zooms out. The rotation between the two
planes is unitary, so the SO(4) geodesic stays among complex lines all the way. During the
turn the picture hardly changes:

![](images/tour/tan_lei_path.jpg)

### Planes nobody draws

![](images/tour/diagonal.jpg)

[`diagonal.json`](tour/diagonal.json): the plane z₀ = c. It is the Mandelbrot set again,
because f_c(0) = c: the orbit from z₀ = c is the orbit from 0 one step later. It is larger
by √2 only because the plane's unit vectors are (1, 1)/√2.

![](images/tour/conjugate_plane.jpg)

[`conjugate_plane.json`](tour/conjugate_plane.json): the plane z₀ = c̄. On the real axis it
agrees with M (the needle on the left is the same). Off the real axis, conjugation breaks
holomorphy, and with it the conformal self-similarity. The bulbs fuse into a smooth
cusped body, and the decorations are stretched instead of round. Most planes through ℂ² look
like this: holomorphic planes (complex lines) are the exception, real planes the rule.

### 3D: hyperplanes

A 3D view is a hyperplane through ℂ², rendered as a solid. These images use
`"normal": "escape"`. The images in [flags.md](flags.md) show why Jan's original normal gives
dark blotches.

![](images/tour/real_julia_family.jpg)

[`real_julia_family.json`](tour/real_julia_family.json): Jan's startup slice, the hyperplane
Im c = 0, seen along the Re c axis. Each cross-section at a fixed real c is the filled Julia
set K_c. The solid is all of them stacked from c = −2 to c = 1/4, the real extent of M.
Seen end-on, the silhouette is their union: K_{−2} = [−2, 2] gives the horizontal needles,
and the round K_c of c between −3/4 and 1/4, with their large attracting basins, give
the body.

| | |
|---|---|
| ![](images/tour/cauliflower_end.jpg) | ![](images/tour/needle_end.jpg) |
| [`cauliflower_end.json`](tour/cauliflower_end.json): the same solid from the c = 1/4 end. The scalloped end face is K_{1/4}, the cauliflower. Beyond 1/4 the critical orbit escapes, and K_c falls apart into dust, which is why the solid ends there with a flat cut. | [`needle_end.json`](tour/needle_end.json): from the other end. Towards c = −2 the Julia sets thin out to the segment [−2, 2], and the solid narrows to a blade. |

![](images/tour/mandelbrot_mountain.jpg)

[`mandelbrot_mountain.json`](tour/mandelbrot_mountain.json): a different hyperplane,
Im z₀ = 0, seen along Re c, with Re z₀ horizontal and Im c roughly vertical. The section at
Re z₀ = 0 is the Mandelbrot set itself. Moving z₀ along the real axis shrinks the set of
c whose orbit stays bounded, until nothing is left at |z₀| = 2. So from the side the solid
is a mountain with M as its core.

### Colours that mean something

Jan's palettes colour by the angles of z₀ and c. Three colourings instead show the
mathematics (all off by default; DESIGN.md, "Colourings").

| | |
|---|---|
| ![](images/tour/period_mandelbrot.jpg) | ![](images/tour/period_lines.jpg) |
| [`period_mandelbrot.json`](tour/period_mandelbrot.json): `surface.color_mode: period` in the c-plane. Inside M the colour is the period of the attracting cycle: 1 in the cardioid (blue), 2 in the big bulb (orange), 3 in the top and bottom bulbs (green), then 4, 5, … in the smaller ones, each bulb of the cardioid at internal angle p/q having period q. | [`period_lines.json`](tour/period_lines.json): the same colouring on the distance-estimated view of the slice Im c = 0, with lines at Re c = k/8 (`surface.lines`). |

**Period.** For c in a hyperbolic component of M, z ↦ z² + c has one attracting cycle, and by
Fatou's theorem it attracts the critical point 0. So mj iterates the critical orbit past a
burn-in and looks for the smallest p with |z_{n+p} − z_n| < ε whose multiplier λ = (fᵖ)′ =
∏ 2z_k has |λ| < 1. The rings are the circles |λ| = k/6: the multiplier maps each component
conformally onto the unit disk (Douady–Hubbard), with λ = 0 at its centre, where 0 itself is
periodic. Light grey means no attracting cycle was found (c on or near the boundary, or in the
chaotic part of the real axis), dark grey that the critical orbit escapes, c ∉ M.

The period depends only on c, so in a 3D slice the hyperbolic components become solid blocks,
crossed by the Julia direction. In the slice Im c = 0 they are slabs between planes of
constant Re c: period 1 for c ∈ (−3/4, 1/4), 2 down to −5/4, 4 down to −1.368, then 8, 16, …,
the period-doubling cascade of the real quadratic family, which accumulates at the Feigenbaum
point −1.4012. Beyond it lies the chaotic region, light grey, crossed by thin windows of
attracting cycles: period 3 (green) around −1.75, 5 around −1.63, 6 around −1.47. Read along
Re c, the colours are the periods of the bifurcation diagram.

**Lines.** `surface.lines` draws where the c-coordinates (or z₀'s, or all four) cross
multiples of a spacing. In the slice Im c = 0, the line Re c = k/8 is the cross-section of the
solid at that c, the outline of the filled Julia set K_c, so the lines show how the solid is
stacked out of Julia sets. Two of the lines run exactly along colour changes, at the
bifurcations c = −3/4 and c = −5/4, where the cycle's multiplier passes through −1.

**Orbit traps** (`surface.color_mode: trap`) colour a point by how close its orbit z₁, z₂, …
comes to a point, circle, line or cross in the z-plane (`surface.trap`), through the palette's
colours, or by the iteration of the closest approach. Unlike the period, this depends on z₀
too, and shows the dynamics inside each K_c.

### Jan's rendering

Jan's MandelJulia has a renderer with materials, a floor, a cutaway plane, lens effects,
projections and an overlay of the neighbouring slices. mj has all of it, off by default (DESIGN.md, "Jan's look", has the formulas and
where mj differs). These views are his oblique view of his startup slice Im c = 0, with his
key light.

![](images/tour/jan_look.jpg)

[`jan_look.json`](tour/jan_look.json): his reference look, smooth colouring and half a stop of
exposure (`surface.smooth`, `camera.exposure`).

![](images/tour/distance_estimation.jpg)

[`distance_estimation.json`](tour/distance_estimation.json): the same view with Jan's
distance estimation (`raymarch.march: distance`) and his parameter-dependent escape radius
(`raymarch.escape_radius: parameter`, |z| > √(4|c| + 1) + 1). The default march stops at
the first sample whose orbit stays bounded for all iterations, which wraps the set in a
smooth hull. The distance march instead steps by the distance estimate and takes everything
within the threshold (`raymarch.step`) of the set as surface. That shows the fibres the
hull hides, the Julia sets breaking up as c leaves M, and it renders faster. The radius
that grows with |c| makes the estimate smoother where |c| is large. The web version opens
here.

![](images/tour/ghost_rays.jpg)

[`ghost_rays.json`](tour/ghost_rays.json): Jan's ghost-ray overlay (`ghost_rays`). The view is
a 3D slice of the 4D set. For each pixel, more rays leave the eye tilted by up to 8° towards
either side of the fourth axis, the one the slice leaves out, and see the set in the
neighbouring slices. What they hit is mixed in faintly, the more the closer it lies to what
the pixel shows: the soft, shifted echoes along the lower edge are the set just outside the
slice. Here with 4 rays per side and strength 0.8; his default is 1 ray at 5.75° and 0.5.

| | |
|---|---|
| ![](images/tour/metallic_mirror_floor.jpg) | ![](images/tour/glass.jpg) |
| [`metallic_mirror_floor.json`](tour/metallic_mirror_floor.json): a metallic surface over a mirror floor, which carries the fractal's shadow. Reflections are traced against the fractal and, as in Jan's screen-space reflections, show only what the camera itself sees, hence the faint, streaky image in the floor. | [`glass.json`](tour/glass.json): glass, with the refracted ray traced through the solid and coloured by the length it travels inside. |
| ![](images/tour/cutaway.jpg) | ![](images/tour/depth_of_field.jpg) |
| [`cutaway.json`](tour/cutaway.json): the divider removes the half Im z₀ < 0. The flat face is the plane Im z₀ = 0 inside the slice, real starting points with real c, coloured with the prismatic palette. | [`depth_of_field.json`](tour/depth_of_field.json): a thin lens (`lens.depth_of_field`, focus distance 1.9) with chromatic aberration and lens distortion, through ACES tone mapping and a vignette. In the viewer the blur builds up while the view rests. |
| ![](images/tour/isometric.jpg) | ![](images/tour/ghost.jpg) |
| [`isometric.json`](tour/isometric.json): one of the parallel projections (`lens.projection`: orthographic, isometric, oblique, also curvilinear, reverse and morph), here with the ocean palette. | [`ghost.json`](tour/ghost.json): ghost mode, an unlit glow from the escape counts along each ray, as if the set were a translucent gas; Jan's neon palette. |

### Jan's quaternions

Jan's other fractals iterate q ↦ q² + c on the quaternions q = w + x i + y j + z k, with the
world point (x, y, z, w), w the real part. `formula: quaternion_mandelbrot` takes the point
as c and starts from the fixed `fixed.z0`; `formula: quaternion_julia` starts from the point
with the fixed `fixed.c`. Everything else is as for the complex pair: the march, his
distance estimate (with the Frobenius norm of the 4×4 Jacobian), his normals and colourings.
Deep zoom is the complex pair's only. Both views are reference scenes rendered with his
program too (`reference/scenes`), and match it.

| | |
|---|---|
| ![](images/tour/quaternion_mandelbrot.jpg) | ![](images/tour/quaternion_julia.jpg) |
| [`quaternion_mandelbrot.json`](tour/quaternion_mandelbrot.json): with z₀ = 0 the orbit of c stays in the plane of 1 and c's imaginary part, where it is the orbit of the complex number Re c + \|Im c\| i. So the set is M spun about the real axis, here the slice z = 0 with the real axis across the screen: the discs are M's bulbs, the rings its filaments. Electric palette, smooth colouring. | [`quaternion_julia.json`](tour/quaternion_julia.json): the Julia set of c = −0.2 + 0.36 i + 0.48 j in the slice z = 0, Icebox palette. Jan's default c (−0.2 i + 0.7 j + 0.3) gives nothing to see: its complex counterpart 0.3 + 0.73 i lies outside M, so the set is dust. |

### Other formulas

The same machinery draws more orbit maps; each has an example in `states/`, opened from the
overlay's *examples* list.

- **Higher powers**, z ↦ zⁿ + c on the complex pair's (z₀, c): `"power": 3` with any
  formula of the complex pair (the overlay's *power* slider). [`multibrot3.json`](../states/multibrot3.json)
  is the c plane of z³ + c, the Multibrot set, with its two-fold symmetry. Deep zoom needs
  power 2; other powers draw in fp32 at every depth.
- **The Burning Ship**, z ↦ (|Re z| + |Im z| i)ⁿ + c, and **the Tricorn** (Mandelbar),
  z ↦ conj(z)ⁿ + c, on (z₀, c) as well. [`burning_ship.json`](../states/burning_ship.json)
  is the ship itself near c = −1.76 − 0.03 i, with Im c pointing down so that it stands
  upright; [`tricorn.json`](../states/tricorn.json) is the Tricorn's c plane. Neither map is
  holomorphic, so their distance estimate uses the largest singular value of the real 2×4
  Jacobian (for zⁿ it is the complex pair's own). In 3D, prefer `raymarch.march: distance`
  for the Burning Ship: off the real axis its z₀ slices are mostly dust, which the
  escape-count march samples by chance.
- **Bicomplex numbers** (tessarines), w + x i + y j + z k with i² = j² = −1 and k = i j = j i,
  so k² = +1: commutative, unlike the quaternions, and mapped like them
  (`bicomplex_mandelbrot`, `bicomplex_julia`). In the idempotent coordinates z₁ ∓ i z₂ the
  map is two complex z² + c side by side, so the sets are products of two complex ones and
  look boxy: [`bicomplex_mandelbrot.json`](../states/bicomplex_mandelbrot.json) is the slice
  z = 0, the "Tetrabrot". The Julia set of c = −0.56 + 0.375 i − 0.375 j + 0.44 k is the
  rabbit's filled Julia set times the basilica's.
- **The Bristorbrot** (Bristorbrot / Doug Bristor, [bristorbrot.org](https://bristorbrot.org)):
  his 3D map (x, y, z) ↦ (x² − y² − z², y (2x − z), z (2x + y)) + c, as it is widely quoted
  (the formula has not been checked against his site, which refuses automated fetches).
  `bristorbrot_mandelbrot` and `bristorbrot_julia` map it as the quaternions, with w carried
  by c alone, so his 3D set is the slice w = 0; away from it w only adds w² to |z|², and the
  set thins out as |w| grows. [`bristorbrot.json`](../states/bristorbrot.json) shows that slice at 12
  iterations, where the x axis carries the Mandelbrot set's spine. The map is far from
  conformal, so its distance estimate stops well short of the surface: view it with the
  escape-count march (the default), lit by the Jacobian normal.

## Complex functions

mj can also draw a complex function instead of the fractal (`"formula": "surface"`). The
view is a parametric surface in the same ℂ²: a parameter u runs over a rectangle of ℂ
(`function.domain`, [Re min, Re max, Im min, Im max]) and the surface is the set of points
(z(u), w(u)). With z = u and w = f(u) that is the graph of f, a real surface in ℝ⁴. A
picture of it needs one dimension less than ℂ² has:

- In **3D** the surface is projected along the view's fourth axis (`frame.axes[3]`) and drawn
  as a lit mesh with the camera of the 3D view, so navigation and the orbit/dolly controls
  work as for the fractal. The projection drops one coordinate, s, which can colour the
  surface (`function.color: fourth`) or pick out a band of it (`function.band`).
- In **2D** the view is the enhanced phase portrait of w over the u-plane (Wegert): the hue
  is arg w, and the brightness steps once per doubling of |w| (`modulus_bands`) and, if
  asked, in `phase_bands` sectors of the phase. u is the frame's own plane,
  u = (⟨origin, axes₀⟩, ⟨origin, axes₁⟩) + scale · (x, y), with (x, y) the screen
  position, y from −1 at the bottom to 1 at the top. Pan and zoom move u as they move the
  fractal view.

`function.target` says which coordinates of w become the third and fourth world
coordinates: `cartesian` (Re w, Im w), `polar` (|w|, arg w) or `log_polar` (log |w|, arg w).
With `log_polar`, axes (Re z, Im z, log |w|) and arg w dropped, the 3D view is the analytic
landscape, the classical picture of |f| over the plane. `clip` clamps the moduli (or Re w and
Im w) to ±clip and flattens the spikes at poles. Both expressions are typed in the overlay's
edit section (the overlay) or in the file, with u, x = Re u, y = Im u, i, pi, e, + − * / ^, implicit
products (2u, u(u+1)) and exp, log, sqrt, sin, cos, tan, sinh, cosh, tanh, conj, abs, arg,
re, im and gamma. A broken expression is reported with its column, in the overlay and on
stderr, and the last good one keeps drawing.

| | |
|---|---|
| ![](images/tour/function_gamma_landscape.jpg) | ![](images/tour/function_gamma_phase.jpg) |
| [`function_gamma_landscape.json`](tour/function_gamma_landscape.json): the landscape of Γ, log \|Γ(u)\| over −4.5 ≤ Re u ≤ 4, clipped at 3, coloured by the phase. Poles at 0, −1, …, −4 rise into spikes; along the positive real axis the surface dips at the minimum near 1.46 and climbs like (u − 1)!. | [`function_gamma_phase.json`](tour/function_gamma_phase.json): the phase portrait of Γ. Each pole is a point where all colours meet, turning the other way round than at a zero; Γ has no zeros, so all such points sit on the negative real axis. The modulus bands crowd at the poles. |
| ![](images/tour/function_sqrt_riemann.jpg) | ![](images/tour/function_log_helicoid.jpg) |
| [`function_sqrt_riemann.json`](tour/function_sqrt_riemann.json): the Riemann surface of the square root, the points (u², u), seen with Re z to the right, Im z into the screen and Re w up, coloured by the dropped Im w. Parametrising by u instead of z removes the branch cut: the surface is one smooth sheet, and the line where it passes through itself is only an artefact of dropping Im w. | [`function_log_helicoid.json`](tour/function_log_helicoid.json): the Riemann surface of the logarithm, (exp u, u): a helicoid winding up once per 2πi, with phase bands showing the angle. |
| ![](images/tour/function_poles.jpg) | ![](images/tour/function_blaschke.jpg) |
| [`function_poles.json`](tour/function_poles.json): log \|1/(u² + 1)\| with its poles at ±i, the phase turning once around each. | [`function_blaschke.json`](tour/function_blaschke.json): a Blaschke product with zeros at 0, 0.5, 0.3 + 0.6i and −0.7 − 0.2i. \|w\| = 1 on the unit circle, so the colours cycle four times along it; outside, the poles mirror the zeros in the circle. |
| ![](images/tour/function_exp.jpg) | ![](images/tour/function_sqrt_band.jpg) |
| [`function_exp.json`](tour/function_exp.json): Re exp u over two periods in Im u, dropping Im exp u: waves that grow towards Re u > 0 and flatten out towards Re u < 0. | [`function_sqrt_band.json`](tour/function_sqrt_band.json): the square root again with `band: highlight`: only the points whose dropped coordinate s = −Im w lies in [0.225, 0.375] keep their colour. `band: only` leaves just that strip, which is what slicing a thickened graph with a hyperplane gives, as Jan's graph mode does. |

## Rendering all of it

```sh
./build/release/mjrender --size 1920x1080 --ss 3 --out-dir tour docs/tour/*.json
./build/release/mjrender --path paths/tan_lei.path.json --size 1280x720 --video tan_lei.mp4
./build/release/mjrender --path paths/mandelbrot_to_julia.path.json --size 1280x720 --video m2j.mp4
```

Deep 2D zooms switch to perturbation automatically (README, "Deep zoom").

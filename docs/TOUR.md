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

## How I'd use it

1. **Start from a state file** and explore:

   ```sh
   ./build/release/mj docs/tour/mandelbrot.json
   ```

   Drag to pan, scroll to zoom about the cursor. A/D, Space/C, W/S and E/Q move along the
   four axes. E/Q is the interesting one in 2D: it moves the plane through the fourth
   dimension. 1–6 rotate in the six planes spanned by pairs of the view's axes, so the slice
   can be turned anywhere in ℂ². Tab shows the overlay with all keys, the state fields that differ from the
   defaults, and a few sliders.

2. **The state file is the UI.** Ctrl+S writes the view into the file, R jumps back to it,
   and Ctrl+R reloads it. The file is watched, so editing it in an editor next to the window
   updates the picture on every save. Precise things, like typing in a coordinate, rotating
   exactly 90°, or setting a behaviour flag, are easier in the file than through sliders.

3. **Screenshots remember their view.** F12 writes a PNG next to the state file, with the
   state embedded. Dropping that PNG back onto the window restores the view. `mjrender`
   re-renders it at any size:

   ```sh
   ./build/release/mjrender -o print.png --size 7680x4320 --ss 3 screenshot.png
   ```

4. **Try alternatives without editing anything.** `--set` overrides any field for one
   render or benchmark:

   ```sh
   ./build/release/mjrender --set raymarch.normal=escape --set iterations=1000 view.json
   ./build/release/mjbench --set raymarch.march=distance bench/3d_*.json
   ```

5. **Animations.** K appends the current view as a keyframe to `<state>.path.json`, and P
   plays it back. The path file is plain JSON. Retime it, or swap absolute keys for
   relative steps (`"rotate": [[0, 3, 360]]`, `"zoom": 1000`, `"move": [0, 0, 0, 0.5]`), then
   render:

   ```sh
   ./build/release/mjrender --path view.path.json --size 1920x1080 --shutter 4 \
       --out-dir frames --video view.mp4
   ```

   `--out-dir` makes the render resumable, and `--shutter` adds motion blur, which fast 4D
   rotations need.

## The Mandelbrot set and its valleys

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

## Julia sets: the same set, the other plane

Rotating the screen from the c-plane to the z₀-plane, with c fixed, gives the filled Julia
set K_c. In mj that is the default axes (identity), with the origin's c-coordinates set.

| | |
|---|---|
| ![](images/tour/douady_rabbit.jpg) | ![](images/tour/dendrite.jpg) |
| [`douady_rabbit.json`](tour/douady_rabbit.json): c ≈ −0.1226 + 0.7449i, centre of the period-3 bulb. The attracting 3-cycle's basins form the "ears", meeting three at a time at every pinch point. | [`dendrite.json`](tour/dendrite.json): c = i. The critical orbit 0 → i → −1+i → −i → −1+i … lands on a repelling 2-cycle, so there is no interior: K_c is a tree (dendrite). |
| ![](images/tour/siegel_disk.jpg) | ![](images/tour/seahorse_julia.jpg) |
| [`siegel_disk.json`](tour/siegel_disk.json): c = e^{2πiθ}/2 − e^{4πiθ}/4 with θ the golden mean, so the fixed point's multiplier is e^{2πiθ}. Siegel's theorem gives a disk around it on which f is conjugate to that irrational rotation: the big black regions are the disk and its preimages, foliated by invariant circles on which orbits rotate forever. | [`seahorse_julia.json`](tour/seahorse_julia.json): c from seahorse valley (−0.7453 + 0.1127i). The Julia set repeats the spirals of the parameter plane around c. |

The path [`paths/mandelbrot_to_julia.json`](../paths/mandelbrot_to_julia.json) makes the
link visible. It zooms into seahorse valley, then rotates the screen plane by 90° in the
planes 0–2 and 1–3, from the c-plane into the z₀-plane, ending on the Julia set of the
point it zoomed into:

![](images/tour/mandelbrot_to_julia_path.jpg)

## Tan Lei: where the two planes agree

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
a similarity. [`paths/tan_lei.json`](../paths/tan_lei.json) zooms into i on the diagonal,
turns the plane 90° into the Julia plane, and zooms out. The rotation between the two
planes is unitary, so the SO(4) geodesic stays among complex lines all the way. During the
turn the picture hardly changes:

![](images/tour/tan_lei_path.jpg)

## Planes nobody draws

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

## 3D: hyperplanes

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

## Rendering all of it

```sh
./build/release/mjrender --size 1920x1080 --ss 3 --out-dir tour docs/tour/*.json
./build/release/mjrender --path paths/tan_lei.json --size 1280x720 --video tan_lei.mp4
./build/release/mjrender --path paths/mandelbrot_to_julia.json --size 1280x720 --video m2j.mp4
```

The 2D views are limited to scales above about 1e-5 by single-precision floats on the GPU.
Deep zooms (perturbation) are next.

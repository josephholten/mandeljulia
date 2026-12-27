#pragma once

// The complete, serialisable view state. One state file is one preset; partial files layer
// on top of a full state (apply_json only touches the keys it contains).

#include "core/compat.hpp"
#include "core/decimal.hpp"
#include "core/function_view.hpp"
#include "core/so4.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mj {

struct Error {
    std::string message;
};

template <class T> using Result = mj::expected<T, Error>;

inline constexpr int k_state_schema = 1;

enum class Formula {
    complex_pair, // z <- z^2 + c on (z0, c) in C^2 = R^4: (x, y, z, w) = (Re z0, Im z0, Re c, Im c)
    surface,      // a complex function u -> (z(u), w(u)) in C^2, see core/function_view.hpp
    // z <- z^2 + c on R^4 with the product of an algebra (Algebra below): the world point is
    // c and z0 = fixed.z0 (*_mandelbrot), or z0 with c = fixed.c (*_julia).
    // Jan's quaternions, q = (x, y, z, w) = w + x i + y j + z k (w is the real part, his order).
    quaternion_mandelbrot,
    quaternion_julia,
    // Variants of the complex pair on the same (z0, c), z <- f(z)^power + c with f(z) =
    // |Re z| + |Im z| i (the Burning Ship) or conj(z) (the Tricorn, or Mandelbar).
    burning_ship,
    tricorn,
    // Bicomplex numbers (tessarines), commutative: w + x i + y j + z k with i^2 = j^2 = -1 and
    // k = i j = j i, so k^2 = +1. Mapped as the quaternions.
    bicomplex_mandelbrot,
    bicomplex_julia,
    // The Bristorbrot (Bristorbrot / Doug Bristor, bristorbrot.org), a 3D map: (x, y, z) <-
    // (x^2 - y^2 - z^2, y (2x - z), z (2x + y)) + c, with w carried by c alone. Mapped as the
    // quaternions; his 3D set is the slice w = 0.
    bristorbrot_mandelbrot,
    bristorbrot_julia,
};

// The orbit maps z <- f(z) + c besides the complex pair's z^2 + c, each with a block of shader
// programs (gpu/shader_source.hpp). A new one is an enum value here and in Formula, its f and
// derivative in core/formulas.cpp and a shaders/algebra_<name>.glsl. Two kinds:
// - R^4 algebras: z in R^4, the world point is c or z0 (Formula's *_mandelbrot, *_julia);
// - complex pair variants: z in C, the world point is (z0, c) as for complex_pair.
enum class Algebra {
    none, // complex_pair with power 2, and surface
    quaternion,
    bicomplex,
    power,        // complex_pair with power != 2: z^n + c
    burning_ship, // with any power
    tricorn,      // with any power
    bristorbrot,
};

inline Algebra algebra(Formula formula, int power = 2) {
    switch (formula) {
    case Formula::complex_pair:
        return power == 2 ? Algebra::none : Algebra::power;
    case Formula::surface:
        return Algebra::none;
    case Formula::quaternion_mandelbrot:
    case Formula::quaternion_julia:
        return Algebra::quaternion;
    case Formula::burning_ship:
        return Algebra::burning_ship;
    case Formula::tricorn:
        return Algebra::tricorn;
    case Formula::bicomplex_mandelbrot:
    case Formula::bicomplex_julia:
        return Algebra::bicomplex;
    case Formula::bristorbrot_mandelbrot:
    case Formula::bristorbrot_julia:
        return Algebra::bristorbrot;
    }
    return Algebra::none;
}

// A complex pair variant: z in C on the world point (z0, c), and the state's `power` applies.
inline bool is_pair(Algebra a) {
    return a == Algebra::power || a == Algebra::burning_ship || a == Algebra::tricorn;
}

inline bool is_julia(Formula formula) {
    return formula == Formula::quaternion_julia || formula == Formula::bicomplex_julia ||
           formula == Formula::bristorbrot_julia;
}

// Whether `power` (ViewState) applies to the formula.
inline bool has_power(Formula formula) {
    return formula == Formula::complex_pair || formula == Formula::burning_ship ||
           formula == Formula::tricorn;
}

// The fixed point of each R^4 formula, in the world point's coordinates (quaternions: Jan's
// QUATERNION_Z0 and QUATERNION_C, w the real part).
struct OrbitFixed {
    Vec4 z0{0.0, 0.0, 0.0, 0.0};    // *_mandelbrot: the orbit's start
    Vec4 c{-0.20, 0.70, 0.0, 0.30}; // *_julia: the parameter

    bool operator==(const OrbitFixed&) const = default;
};

// An affine frame in R^4. The slice is spanned by the first `slice_dim` axes through `origin`.
// 2D: `origin` is the centre of the view. 3D: `origin` is the point looked at; the eye is at
// origin - d * axes[2] with d = scale / tan(fov / 2), so both modes show the same region.
// The origin is decimal, exact beyond double (deep zoom); to_vec4(origin) for everything else.
struct Frame {
    Point4 origin{0.0, 0.0, -0.5, 0.0};
    Mat4 axes = {Vec4{0, 0, 1, 0}, Vec4{0, 0, 0, 1}, Vec4{1, 0, 0, 0}, Vec4{0, 1, 0, 0}};
    double scale = 1.25; // half the view height, in world units

    // Translate the origin by `offset` (world units), keeping origin_places(scale) decimals.
    void move(const Vec4& offset);
    // Divide the scale by 1 / factor about the slice point origin + scale (u axes[0] + v
    // axes[1]), which stays where it is on screen (wheel zoom about the cursor).
    void zoom(double factor, double u, double v);

    bool operator==(const Frame&) const = default;
};

// Decimal places an origin keeps at `scale` after navigation: 20 digits below the scale's
// leading digit, i.e. about 1e-20 of the view height (beyond double at any depth).
long origin_places(double scale);

struct Palette {
    double frequency = 0.03; // palette cycles per smooth iteration
    double phase = 0.0;

    bool operator==(const Palette&) const = default;
};

// Behaviour of the 3D raymarcher where Jan's choices are heuristics. Every flag defaults to
// Jan's behaviour (see DESIGN.md, "Behaviour flags"), so reference images match.
enum class MarchStep {
    escape_count, // Jan (DE off): step = max(step, 1 / (n + 75)), n = escape count
    distance,     // Jan (DE on): 0.9 * the escape-time distance estimate, capped
};
enum class HitRefine {
    none,   // Jan: the first bounded sample is the surface
    bisect, // bisect between the last escaping and the first bounded sample
};
enum class SurfaceNormal {
    shading_limit, // Jan: gradient of |z_N| at the hit, N = shading_iterations (smoothed)
    escape,        // gradient of |z_n| at the last escaping sample, n = its escape count
};

enum class EscapeRadius {
    fixed,     // Jan's default: |z| > bailout
    parameter, // Jan's "parameter-dependent": |z| > sqrt(4|c| + 1) + 1, an escape bound
};

struct Raymarch {
    double fov = 60.0;         // vertical field of view, degrees
    double max_distance = 8.0; // ray length from the eye
    double bound_radius = 2.5; // the set is searched inside this sphere about 0
    int max_steps = 600;
    double step = 0.005;          // smallest step; also the DE hit threshold (0: fp32's limit)
    double bailout = 2.0;         // escape radius in 3D (Jan: 2)
    int shading_iterations = 160; // iterations for normals and shadows
    bool shadows = true;
    int shadow_steps = 24;
    double shadow_bias = 0.02;
    double detail_scale = 0.75; // palette band frequency
    double surface_glow = 0.18; // unlit share of the surface colour
    MarchStep march = MarchStep::escape_count;
    HitRefine refine = HitRefine::none;
    bool mid_guard = true; // Jan: test the midpoint of long steps
    SurfaceNormal normal = SurfaceNormal::shading_limit;
    EscapeRadius escape_radius = EscapeRadius::fixed;

    bool operator==(const Raymarch&) const = default;
};

// Surface colouring of the 3D view: Jan's palette styles and colour modes. Defaults are
// his (Classic palette, no smooth colouring).
enum class SurfacePalette {
    classic,
    electric,
    fire,
    ocean,
    prismatic,
    ice,
    icebox,          // from the hit point's angles
    normal,          // the 4D normal as RGB
    point_distance,  // distance from palette_point, banded
    travel_distance, // the ray's length to the hit, banded
};
// ghost: Jan's volumetric tint by the escape counts along the primary ray (smooth colouring off).
// trap, period: the orbit trap and the attracting cycle's period (`Surface::trap`, `period`).
enum class ColorMode { palette, monochrome, ghost, trap, period };
enum class GhostPalette { neon, fire, ocean, aurora, monochrome, ice };
using Color = std::array<double, 3>; // linear RGB

// Orbit trap colouring (color_mode trap): the smallest distance of the hit point's orbit
// z_1 .. z_n to a trap in the z-plane, through the palette's colours.
enum class TrapShape {
    point,  // |z - centre|
    circle, // ||z - centre| - radius|
    line,   // |Im(z - centre)|: the horizontal line through the centre
    cross,  // min(|Re(z - centre)|, |Im(z - centre)|)
};

struct Trap {
    TrapShape shape = TrapShape::point;
    double center_re = 0.0, center_im = 0.0;
    double radius = 0.5;    // circle
    double scale = 0.25;    // the colour is halfway at this distance
    int iterations = 96;    // orbit points tested
    bool iteration = false; // hue from the iteration of the closest approach instead
    double mix = 1.0;       // share of the trap colour over Jan's palette

    bool operator==(const Trap&) const = default;
};

// Interior period colouring (color_mode period): the period p of the attracting cycle of
// z^2 + c, found on the critical orbit of the hit point's c (so it depends only on c), a hue
// per period, shaded by rings of the cycle's multiplier |(f^p)'|.
enum class PeriodFallback {
    palette, // Jan's palette where no period is found
    grey,    // dark grey where c is outside M, light grey where no cycle closed
};

struct Period {
    int iterations = 1000; // burn-in on the critical orbit before the cycle is looked for
    int max_period = 32;
    double epsilon = 1e-3; // |z_{n+p} - z_n| below this closes the cycle
    int rings = 6;         // rings of the multiplier modulus per component; 0: flat
    PeriodFallback fallback = PeriodFallback::grey;

    bool operator==(const Period&) const = default;
};

// Lines of a grid on the surface where world coordinates cross multiples of `spacing`:
// for c, the Julia sets K_c that the slice is stacked from. Coordinates that are constant
// in the slice draw nothing.
enum class LineCoordinates { c, z0, all };

struct Lines {
    bool enabled = false;
    LineCoordinates coordinates = LineCoordinates::c;
    double spacing = 0.1;
    double width = 1.5; // pixels
    Color color{0.02, 0.02, 0.025};

    bool operator==(const Lines&) const = default;
};

struct Surface {
    SurfacePalette palette = SurfacePalette::classic;
    ColorMode color_mode = ColorMode::palette;
    // Jan's smooth escape colouring: a continuous orbit value over 96 iterations at the hit
    // (escaped: smooth iteration count; bounded: mean |z|^2 / R^2), mixed into the palette.
    bool smooth = false;
    double smooth_scale = 1.2;
    Color mono_color{0.30, 0.68, 1.00};
    Vec4 palette_point{0.0, 0.0, 0.0, 0.0};
    GhostPalette ghost_palette = GhostPalette::neon;
    Trap trap;
    Period period;
    Lines lines;

    bool operator==(const Surface&) const = default;
};

// Jan's camera colour pipeline, applied to the 3D image: exposure, saturation, contrast
// about 0.18, tone mapping, vignette. The defaults leave the image unchanged.
enum class ToneMapping { off, reinhard, aces };

struct Camera {
    double exposure = 0.0; // EV: the image is multiplied by 2^exposure
    double contrast = 1.0;
    double saturation = 1.0;
    ToneMapping tone_mapping = ToneMapping::off;
    double vignette = 0.0;

    bool operator==(const Camera&) const = default;
};

// Jan's materials (MATERIAL_MODE and friends), as his deferred renderer shades them: a
// Blinn-Phong highlight, Schlick Fresnel from the IOR, and reflections traced against the
// fractal and the floor, ending in his studio environment. Glass also traces the refracted
// path through the set. Defaults are his; `standard` is the plain look.
enum class MaterialMode { standard, metallic, dielectric, glass, mirror };

struct Material {
    MaterialMode mode = MaterialMode::standard;
    double roughness = 0.18;    // 0 sharp highlight and environment, 1 broad
    double ior = 1.46;          // Fresnel f0 = ((ior - 1) / (ior + 1))^2; glass refraction
    double reflection = 1.7;    // reflection strength, 0..3 (Jan's METALLIC_REFLECTION_STRENGTH)
    double transmission = 0.78; // glass: less absorption, less reflection inside
    int bounces = 3;            // reflected rays traced after the primary hit (0: environment)

    bool operator==(const Material&) const = default;
};

// Jan's optional floor: the hyperplane y = height (x, z, w span it), lit like the surface,
// with the fractal's shadow on it; metallic and mirror floors reflect the fractal.
enum class FloorMode { standard, metallic, mirror };

struct Floor {
    bool enabled = false;
    double height = -1.15;
    Color color{0.32, 0.34, 0.38};
    FloorMode mode = FloorMode::standard;
    double roughness = 0.32;
    double reflection = 1.0; // 0..3, as material.reflection
    bool shadows = true;

    bool operator==(const Floor&) const = default;
};

// Jan's divider: a half-space clip. Only points p with dot(p - point, normal) >= 0 are drawn
// (<= 0 without keep_positive); where a ray enters the kept side inside the set, the cut
// face shows the interior.
// Section mode (follow_camera, mj's): the cut moves with the camera (place_section), at
// `depth` times the eye's distance to the point looked at and facing the eye, so that flying
// into the solid shows a cross-section instead of a screen of one colour.
enum class CutFace {
    orbit, // Jan: lit by the orbit's gradient there, like the surface (chaotic inside the set)
    flat,  // lit as the plane it is
};

struct Divider {
    bool enabled = false;
    Vec4 point{0.0, 0.0, 0.0, 0.0};
    Vec4 normal{0.0, 1.0, 0.0, 0.0};
    bool keep_positive = true;
    bool follow_camera = false;
    double depth = 1.0; // section mode: 1 cuts through frame.origin, 0 at the eye
    CutFace face = CutFace::orbit;

    bool operator==(const Divider&) const = default;
};

// Jan's lens: projections, radial distortion, depth of field and chromatic aberration. His
// depth of field blurs the finished image by depth; mj traces a thin lens (rays through a
// disk meet on the focus plane), `samples` per pixel in mjrender and F12, one more per frame
// while the viewer accumulates. The disk is sized so that the blur circle has Jan's radius,
// aperture * |d - F| / d * height / 4 pixels at distance d.
enum class Projection {
    perspective,
    orthographic,
    isometric,
    oblique,
    curvilinear,
    reverse,
    morph
};

// A point of the image: x from its left edge (0) to its right (1), y from the bottom (0) to
// the top (1) (Jan's normalised OpenGL UV).
struct ScreenPoint {
    double x = 0.5, y = 0.5;

    bool operator==(const ScreenPoint&) const = default;
};

struct Lens {
    Projection projection = Projection::perspective;
    double morph = 0.0;      // morph: 0 perspective, 1 parallel, 2 reverse
    double distortion = 0.0; // > 0 barrel, < 0 pincushion (Jan: -0.25..0.25)
    bool depth_of_field = false;
    double focus_distance = 3.0;       // from the eye along the view axis
    double aperture = 0.07;            // blur strength (Jan's aperture radius)
    int samples = 4;                   // lens samples per pixel (offscreen renders)
    double chromatic_aberration = 0.0; // red/blue shift, a fraction of the image height
                                       // (Jan: 0..0.006)
    // Jan's autofocus, locked on: with depth of field, focus_distance follows what
    // focus_point shows as the view changes (apply_autofocus, core/formulas.hpp).
    bool autofocus = false;
    ScreenPoint focus_point;

    bool operator==(const Lens&) const = default;
};

// Jan's ghost-ray overlay (GHOST_OVERLAY_*): per pixel, `count` more rays on each side tilt
// from the camera ray by angle * k / count towards +-axes[3], the direction the 3D slice
// leaves out. What they hit (unlit) is mixed into the pixel, the more the closer it lies to
// what the camera ray hit: faint copies of the neighbouring slices.
struct GhostRays {
    bool enabled = false;
    double strength = 0.5; // 0..1
    double angle = 5.75;   // degrees
    int count = 1;         // rays per side

    bool operator==(const GhostRays&) const = default;
};

struct Light {
    Vec4 position{0.0, 0.0, -1.5, 0.0}; // world coordinates
    double radius = 0.005;              // drawn as a small glowing sphere

    bool operator==(const Light&) const = default;
};

// Lighting beyond Jan's, all off by default (DESIGN.md, "Lighting"): ambient occlusion and
// soft shadows from the distance estimate, and a progressive diffuse bounce (global
// illumination) that the viewer accumulates at rest and offscreen renders take `gi_samples`
// of per pixel.
struct Lighting {
    bool ao = false;           // ambient occlusion: darkens the ambient share in crevices
    double ao_strength = 1.0;  // 0..
    double ao_radius = 0.12;   // world units along the normal
    bool soft_shadows = false; // penumbrae from min(k d / t) along the shadow ray
    double softness = 24.0;    // k: smaller is softer (and darker)
    bool gi = false;           // a random diffuse bounce per sample, lit by the light and sky
    int gi_samples = 16;       // bounces per pixel offscreen (the viewer: one per frame)
    Color sky_color{0.80, 0.88, 1.00};
    double sky_strength = 1.6; // times the ambient share it replaces
    double bounce = 1.0;       // strength of the light bounced off the set

    bool operator==(const Lighting&) const = default;
};

// Atmosphere of the 3D view, all off by default: a glow where rays pass close to the set,
// depth fog, and bloom (bright parts bleed into their surroundings).
enum class GlowColor {
    palette, // the surface colouring where the ray passes closest, at full brightness
    color,   // glow_color
};

struct Atmosphere {
    // glow_strength times the sum of exp(-d / glow_radius) * step over the primary ray's march
    // steps, d the distance estimate (march = escape_count: from the escape count): about
    // the length of the ray within glow_radius of the set.
    bool glow = false;
    double glow_strength = 0.3;
    double glow_radius = 0.06; // world units
    GlowColor glow_color_mode = GlowColor::palette;
    Color glow_color{0.30, 0.55, 1.00};
    // Exponential fog towards fog_color (with the background's vertical gradient), over the
    // depth beyond frame.scale / 2 in front of the point looked at.
    bool fog = false;
    double fog_density = 1.5;              // per frame.scale of depth
    Color fog_color{0.014, 0.020, 0.0455}; // the background's mean: the set fades into it
    // Bright parts bleed: what exceeds the threshold (soft knee) of the finished image,
    // blurred over up to bloom_radius of its height, is added to it.
    bool bloom = false;
    double bloom_strength = 1.0;
    double bloom_threshold = 0.3; // Jan's look stays below 1, his light aside
    double bloom_radius = 0.08;

    bool operator==(const Atmosphere&) const = default;
};

// Arithmetic of the 2D slice. `automatic` uses fp32 while the pixels are well above fp32's
// resolution, then pairs of floats while those resolve them, and perturbation below (see
// perturbation.hpp, slice_path); goldens are rendered with it.
enum class Precision {
    automatic,
    float32,      // absolute fp32 coordinates on the GPU: fastest, fine down to scale ~1e-3
    perturbation, // reference orbit in high precision (CPU), fp32 deltas with rescaling (GPU)
    double_float, // absolute coordinates as pairs of floats (~44 bits), down to scale ~1e-9;
                  // perturbation where the GPU path lacks them (WebGL)
};

// Where `iterations` comes from in the viewer: the state (Jan), or the view's content
// (core/iterations.hpp; 2D slices of z^2 + c only).
enum class IterationMode { fixed, adaptive };

struct ViewState {
    Formula formula = Formula::complex_pair;
    ComplexFunction function; // formula surface
    OrbitFixed fixed;         // the R^4 formulas (quaternion_*, bicomplex_*)
    int power = 2; // z^power + c: complex_pair (deep zoom only for 2), burning_ship, tricorn
    int slice_dim = 2;
    Precision precision = Precision::automatic;
    // Deep zoom: skip the iterations where the deltas are linear (bilinear approximation,
    // perturbation.hpp), within fp32's rounding; false iterates every step.
    bool bla = true;
    Frame frame;
    int max_iterations = 500;
    IterationMode iterations_mode = IterationMode::fixed;
    double bailout = 256.0; // escape radius (2D)
    Palette palette;
    Raymarch raymarch;
    Surface surface;
    Camera camera;
    Material material;
    Floor floor;
    Divider divider;
    Lens lens;
    GhostRays ghost_rays;
    Light light;
    Lighting lighting;
    Atmosphere atmosphere;

    bool operator==(const ViewState&) const = default;
};

inline Algebra algebra(const ViewState& state) {
    return algebra(state.formula, state.power);
}

// Apply the keys present in `json` to `state`. Unknown keys and invalid values are errors;
// on error `state` is left unchanged.
Result<void> apply_json(ViewState& state, std::string_view json);

// Command-line override "dotted.path=value", e.g. "raymarch.march=distance" or
// "light.position=[0,1,-2,0]". The value is JSON; a bare word is taken as a string.
Result<void> apply_setting(ViewState& state, std::string_view setting);

// Full state as JSON, with a stable key order and layout (diff-friendly).
std::string to_json(const ViewState& state);

// Every field as (dotted path, display text), in description order. For the overlay.
struct FieldText {
    std::string path;
    std::string value;
};
std::vector<FieldText> list_fields(const ViewState& state);

// The JSON value of one field or object by its dotted path ("raymarch.step", "lighting"), as
// a state file writes it; nothing for an unknown path. apply_setting(path=value) restores it.
std::optional<std::string> field_json(const ViewState& state, std::string_view path);

// Section mode: with divider.follow_camera, puts the divider at divider.depth along the view
// axis, keeping what lies beyond it; otherwise does nothing. The viewer calls it every
// frame, mjrender for every image.
void place_section(ViewState& state);

// Read a state file and apply it on top of `base`.
Result<ViewState> load_state_file(const std::filesystem::path& path, ViewState base = {});
Result<void> save_state_file(const std::filesystem::path& path, const ViewState& state);

std::string_view formula_name(Formula formula);

} // namespace mj

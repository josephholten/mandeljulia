#include "core/field_catalogue.hpp"

#include "core/compat.hpp"
#include "core/fields.hpp"

#include <algorithm>
#include <vector>

namespace mj {
namespace {

// --- the choices of the enumerations, in the order of core/state_fields.hpp's names ----------

constexpr std::string_view k_formula_meanings[] = {
    "the Mandelbrot and Julia sets of z^power + c together: a point is (z0, c)",
    "the graph of a complex function (the group function)",
    "z^2 + c for quaternions: a point is c, z0 is fixed.z0",
    "z^2 + c for quaternions: a point is z0, c is fixed.c",
    "as complex_pair, but with |Re z| + |Im z| i in place of z",
    "as complex_pair, but with the conjugate of z in place of z",
    "z^2 + c for bicomplex numbers, which commute: a point is c",
    "z^2 + c for bicomplex numbers: a point is z0",
    "Doug Bristor's 3D square plus c: a point is c, his set is the slice w=0",
    "Doug Bristor's 3D square plus c: a point is z0"};
constexpr std::string_view k_target_meanings[] = {"Re w and Im w", "|w| and arg w",
                                                  "log |w| and arg w: the analytic landscape"};
constexpr std::string_view k_function_color_meanings[] = {
    "the hue is arg w (a phase portrait)", "the hue is the coordinate the 3D view leaves out"};
constexpr std::string_view k_band_meanings[] = {
    "the whole surface", "the band in full colour, the rest dimmed", "the band alone"};
constexpr std::string_view k_precision_meanings[] = {
    "the fastest that resolves the pixels at this zoom",
    "single precision: fast, blocky below a scale of about 1e-3",
    "differences to one exact orbit: works at any depth",
    "pairs of floats: down to a scale of about 1e-9 (in the browser: perturbation)"};
constexpr std::string_view k_iterations_mode_meanings[] = {
    "iterations stays as set", "mj sets iterations to what the view needs, as it changes"};
constexpr std::string_view k_march_meanings[] = {
    "steps by how fast the orbit escapes: solid shapes, but it steps over thin filaments",
    "steps by the estimated distance to the set: 2 to 3 times faster, filaments show, "
    "thickened to raymarch.step"};
constexpr std::string_view k_refine_meanings[] = {
    "the first sample inside the set is the surface",
    "the surface to half a pixel, at 25 to 80 % more time"};
constexpr std::string_view k_normal_meanings[] = {
    "from the orbit inside the set: large dark blotches (Jan's look)",
    "from the last point outside the set: shading that follows the shape"};
constexpr std::string_view k_escape_radius_meanings[] = {"raymarch.bailout everywhere",
                                                         "sqrt(4|c| + 1) + 1, which grows with c"};
constexpr std::string_view k_palette_meanings[] = {
    "blue, pink and gold, by the angles of z0 and c",
    "dark blue, cyan and violet",
    "dark red, orange and yellow",
    "deep blue and turquoise",
    "the whole rainbow",
    "glacial blue with bright glints",
    "icy bands with sharp facets",
    "the direction the surface faces, as red, green and blue",
    "rainbow bands by the distance from surface.palette_point",
    "rainbow bands by the distance from the camera"};
constexpr std::string_view k_color_mode_meanings[] = {
    "the colours of surface.palette", "one colour, surface.mono_color",
    "the palette under a haze from the space in front of the surface",
    "by how close the orbit comes to a shape (surface.trap)",
    "by the period of the cycle the orbit settles into (surface.period)"};
constexpr std::string_view k_ghost_palette_meanings[] = {
    "the rainbow, tinted with surface.mono_color",
    "dark red to orange",
    "dark blue to cyan",
    "dark blue to green",
    "grey, tinted with surface.mono_color",
    "dark blue to icy white"};
constexpr std::string_view k_trap_shape_meanings[] = {
    "the centre", "a circle about the centre", "the horizontal line through the centre",
    "the horizontal and the vertical line through the centre"};
constexpr std::string_view k_fallback_meanings[] = {
    "the colours of surface.palette (2D: black)",
    "dark grey where c is outside the Mandelbrot set, light grey where no cycle was found"};
constexpr std::string_view k_line_meanings[] = {"Re c and Im c: each line is part of one Julia set",
                                                "Re z0 and Im z0", "all four"};
constexpr std::string_view k_tone_meanings[] = {
    "none: what is too bright is cut off", "soft: bright parts are compressed, all gets darker",
    "filmic: more contrast, bright parts roll off"};
constexpr std::string_view k_material_meanings[] = {
    "matt, no reflections", "metal: reflections in the surface's colour",
    "polished plastic or lacquer: reflects most at grazing angles",
    "glass: light is refracted through the set", "a mirror in the surface's colour"};
constexpr std::string_view k_floor_meanings[] = {"matt", "metal: a dimmer, tinted reflection",
                                                 "a mirror tinted by floor.color"};
constexpr std::string_view k_face_meanings[] = {
    "lit by the orbit there, like the surface: speckled", "lit as the flat plane it is"};
constexpr std::string_view k_projection_meanings[] = {
    "as an ordinary camera",
    "parallel rays: no foreshortening",
    "parallel rays along a diagonal of all four view axes",
    "parallel rays, slanted sideways",
    "a fisheye",
    "far parts look larger than near ones",
    "between perspective, parallel and reverse, by lens.morph"};
constexpr std::string_view k_glow_color_meanings[] = {
    "the surface's colour where the ray passes closest", "atmosphere.glow_color"};

// --- the conditions that several fields share ------------------------------------------------

constexpr std::string_view k_deep = "slice=2 formula=complex_pair power=2";
constexpr std::string_view k_fractal = "formula!=surface";
constexpr std::string_view k_fractal_3d = "slice=3 formula!=surface";
constexpr std::string_view k_shadow_ray =
    "raymarch.shadows=true or lighting.ao=true or lighting.gi=true";
constexpr std::string_view k_has_period =
    "formula=complex_pair power=2 or formula=quaternion_mandelbrot|quaternion_julia";
constexpr std::string_view k_reflects = "material.mode!=standard";
constexpr std::string_view k_glows = "formula!=surface atmosphere.glow=true";
constexpr std::string_view k_foggy = "formula!=surface atmosphere.fog=true";

constexpr FieldInfo k_catalogue[] = {
    {.path = "formula", .summary = "which set is drawn", .meanings = k_formula_meanings},

    {.path = "function",
     .summary = "the graph of a complex function: its formula, domain and colours",
     .when = "formula=surface",
     .detail = "The surface u -> (z(u), w(u)) in four dimensions; z = u gives the graph of w."},
    {.path = "function.z",
     .summary = "z as a function of u, the surface's first two coordinates",
     .detail = "u gives the graph of w; with anything else both z and w move with u.",
     .example = "u^2"},
    {.path = "function.w",
     .summary = "w as a function of u: the function that is drawn",
     .example = "sin(u)"},
    {.path = "function.domain",
     .summary = "the rectangle of u that is drawn: Re from, Re to, Im from, Im to",
     .when = "slice=3",
     .example = "[-3, 3, -3, 3]"},
    {.path = "function.resolution",
     .summary = "how finely the surface is meshed",
     .useful = {64, 2048, true},
     .unit = "cells on the longer side",
     .when = "slice=3"},
    {.path = "function.target",
     .summary = "what the surface's last two coordinates show of w",
     .detail = "In 2D it only decides where function.clip takes the brightness bands away.",
     .meanings = k_target_meanings},
    {.path = "function.clip",
     .summary = "cuts off the spikes at poles at this height; 0: off",
     .useful = {0, 10}},
    {.path = "function.color",
     .summary = "what the hue shows",
     .when = "slice=3",
     .meanings = k_function_color_meanings},
    {.path = "function.modulus_bands",
     .summary = "brightness bands, one per doubling of |w|",
     .when = "slice=2 or function.color=phase"},
    {.path = "function.phase_bands",
     .summary = "brightness bands around the colour circle; 0: none",
     .useful = {0, 36},
     .when = "slice=2 or function.color=phase"},
    {.path = "function.band",
     .summary = "picks out the points near one value of the coordinate the 3D view leaves out",
     .when = "slice=3",
     .meanings = k_band_meanings},
    {.path = "function.band_center",
     .summary = "the value of the hidden coordinate in the middle of the band",
     .useful = {-5, 5},
     .when = "slice=3 function.band=highlight|only"},
    {.path = "function.band_width",
     .summary = "how thick the band is",
     .useful = {0.01, 5, true},
     .when = "slice=3 function.band=highlight|only"},

    {.path = "fixed",
     .summary = "the z0 or c that quaternion, bicomplex and bristorbrot sets hold fixed",
     .when = "formula!=complex_pair|surface|burning_ship|tricorn"},
    {.path = "fixed.z0",
     .summary = "where every orbit starts, as x, y, z, w",
     .when = "formula=quaternion_mandelbrot|bicomplex_mandelbrot|bristorbrot_mandelbrot",
     .detail = "0 gives the Mandelbrot set. For quaternions and bicomplex numbers w is the real "
               "part.",
     .example = "[0.2, 0, 0, 0.1]"},
    {.path = "fixed.c",
     .summary = "which Julia set: its c, as x, y, z, w",
     .when = "formula=quaternion_julia|bicomplex_julia|bristorbrot_julia",
     .detail = "For quaternions and bicomplex numbers w is the real part.",
     .example = "[0.4, 0.5, 0, -0.1]"},

    {.path = "power",
     .summary = "the n of z^n + c: n - 1 fold symmetry in the c-plane",
     .useful = {2, 8},
     .when = "formula=complex_pair|burning_ship|tricorn",
     .detail = "Deep zooms, below a scale of about 1e-3, need 2."},
    {.path = "slice",
     .summary = "2 draws a plane of the four-dimensional set, 3 a space seen by a camera",
     .useful = {2, 3}},
    {.path = "precision",
     .summary = "the arithmetic of 2D zooms: how deep they stay sharp",
     .when = k_deep,
     .meanings = k_precision_meanings},
    {.path = "bla",
     .summary = "deep zooms skip iterations that change nothing: the same picture, faster",
     .when = k_deep,
     .detail = "It matters where precision is perturbation, which auto takes below a scale of "
               "about 1e-9."},

    {.path = "frame",
     .summary = "where the view is, which way it faces and how far it is zoomed in",
     .detail = "The commands center, look and turn change it more easily."},
    {.path = "frame.origin",
     .summary = "the point in the middle of the view, exact to every digit",
     .detail = "Four coordinates: Re z0, Im z0, Re c, Im c, or x, y, z, w. The command center sets "
               "them by name."},
    {.path = "frame.axes",
     .summary = "four perpendicular directions: right, up, into the picture, and the hidden one",
     .detail = "The commands look and turn change them."},
    {.path = "frame.scale",
     .summary = "the zoom: half the height of the view; smaller is closer",
     .useful = {1e-12, 2, true},
     .detail = "2D goes far deeper with formula complex_pair and power 2; 3D gets noisy below "
               "about 1e-3."},

    {.path = "iterations",
     .summary = "steps before a point counts as inside the set; more give finer edges, slower",
     .useful = {100, 100000, true},
     .when = k_fractal,
     .detail = "Too few make small copies of the set and spirals run together into black."},
    {.path = "iterations_mode",
     .summary = "whether mj picks the number of iterations",
     .when = k_deep,
     .meanings = k_iterations_mode_meanings},
    {.path = "bailout",
     .summary = "2D: an orbit beyond this |z| has escaped; larger gives smoother colours",
     .useful = {2, 1000, true},
     .when = "slice=2 formula!=surface",
     .detail = "The 3D view has its own, raymarch.bailout."},

    {.path = "palette",
     .summary = "the colours of the 2D picture outside the set",
     .when = "slice=2 formula!=surface",
     .detail = "The named palettes, fire, ocean and so on, are the 3D surface's: surface.palette."},
    {.path = "palette.frequency",
     .summary = "how quickly the colours repeat; larger gives narrower bands",
     .useful = {0.001, 0.3, true},
     .unit = "cycles per iteration"},
    {.path = "palette.phase",
     .summary = "shifts the colours along the palette; 1 is once around",
     .useful = {0, 1},
     .unit = "cycles"},

    {.path = "raymarch",
     .summary = "how the 3D view finds the surface, and its basic shading",
     .when = "slice=3"},
    {.path = "raymarch.fov",
     .summary = "how wide the camera sees, top to bottom; small is a telephoto lens",
     .useful = {20, 120},
     .unit = "degrees",
     .detail = "The centre keeps its size: the camera moves closer as the angle grows."},
    {.path = "raymarch.max_distance",
     .summary = "how far from the camera the set is drawn",
     .useful = {2, 30},
     .unit = "world units",
     .when = k_fractal},
    {.path = "raymarch.bound_radius",
     .summary = "the set is drawn only inside a sphere of this radius about 0",
     .useful = {0.5, 4},
     .unit = "world units",
     .when = k_fractal},
    {.path = "raymarch.max_steps",
     .summary = "steps a ray may take; too few leave holes and cut off what is far",
     .useful = {50, 5000, true},
     .when = k_fractal},
    {.path = "raymarch.step",
     .summary = "the finest detail of the march; smaller shows thinner filaments, slower",
     .useful = {0, 0.05},
     .unit = "world units",
     .when = k_fractal,
     .detail = "With march=distance it is how close to the set a ray must come to hit it; 0 is as "
               "fine as single precision allows. With march=escape_count it is the shortest step, "
               "and below about 0.005 it changes nothing."},
    {.path = "raymarch.bailout",
     .summary = "an orbit beyond this |z| has escaped; larger makes distances more accurate",
     .useful = {2, 1000, true},
     .when = "formula!=surface raymarch.escape_radius=fixed"},
    {.path = "raymarch.shading_iterations",
     .summary = "iterations for shading and shadows; fewer are faster, more follow finer detail",
     .useful = {10, 1000, true},
     .when = k_fractal,
     .detail = "Never more than iterations; shadows use at most 96."},
    {.path = "raymarch.shadows", .summary = "the set casts shadows on itself", .when = k_fractal},
    {.path = "raymarch.shadow_steps",
     .summary = "steps from the surface to the light; too few miss thin parts",
     .useful = {8, 200},
     .when = "formula!=surface raymarch.shadows=true",
     .detail = "With march=distance or soft shadows at least 64 and at most 192 are taken."},
    {.path = "raymarch.shadow_bias",
     .summary = "how far off the surface shadow rays start; too small gives dark specks",
     .useful = {0, 0.1},
     .unit = "world units",
     .when = k_shadow_ray},
    {.path = "raymarch.detail_scale",
     .summary = "how closely the colour bands of the surface follow each other",
     .useful = {0, 5},
     .when = k_fractal,
     .detail = "For the colours of surface.palette and surface.mono_color, not for trap and period "
               "colours."},
    {.path = "raymarch.surface_glow",
     .summary = "how much of its own colour the surface shows without light; brightens shadows",
     .useful = {0, 1},
     .when = k_fractal},
    {.path = "raymarch.march",
     .summary = "how a ray steps towards the set",
     .when = k_fractal,
     .meanings = k_march_meanings},
    {.path = "raymarch.refine",
     .summary = "whether the hit is moved onto the exact surface",
     .when = k_fractal,
     .detail = "The picture while moving goes without.",
     .meanings = k_refine_meanings},
    {.path = "raymarch.mid_guard",
     .summary = "also looks for the set halfway along long steps",
     .when = "formula!=surface raymarch.march=distance",
     .detail = "Rarely changes the picture, and costs a few percent of the time."},
    {.path = "raymarch.normal",
     .summary = "where the direction the surface faces is measured, which decides its shading",
     .when = k_fractal,
     .detail = "With march=distance most points use escape in either case.",
     .meanings = k_normal_meanings},
    {.path = "raymarch.escape_radius",
     .summary = "when an orbit counts as escaped",
     .when = k_fractal,
     .meanings = k_escape_radius_meanings},

    {.path = "surface",
     .summary = "the colours of the 3D surface (and the period colours of the 2D inside)",
     .when = k_fractal},
    {.path = "surface.palette",
     .summary = "the colours of the 3D surface",
     .when = "slice=3 surface.color_mode=palette|ghost|trap or slice=3 surface.color_mode=period "
             "surface.period.fallback=palette",
     .detail = "In 3D, palette is short for it.",
     .meanings = k_palette_meanings},
    {.path = "surface.color_mode",
     .summary = "what the surface's colour shows",
     .detail = "In 2D only period matters: it colours the inside of the set, down to a scale of "
               "about 1e-3.",
     .meanings = k_color_mode_meanings},
    {.path = "surface.smooth",
     .summary = "smooth bands that follow the orbits, over most of the palette",
     .when = "slice=3 surface.color_mode!=ghost",
     .detail = "Not for the palettes normal, point_distance and travel_distance."},
    {.path = "surface.smooth_scale",
     .summary = "how closely the bands of the smooth colours follow each other",
     .useful = {0, 5},
     .when = "slice=3 surface.color_mode!=ghost surface.smooth=true"},
    {.path = "surface.mono_color",
     .summary = "the single colour of color_mode monochrome",
     .when = "slice=3 surface.color_mode=monochrome|ghost or slice=3 material.mode=glass",
     .detail = "It also tints glass and two of the ghost palettes.",
     .example = "[1, 0.5, 0.2]"},
    {.path = "surface.palette_point",
     .summary = "the point that the palette point_distance measures from",
     .when = "slice=3 surface.palette=point_distance surface.color_mode!=monochrome",
     .example = "[0, 0, -1, 0]"},
    {.path = "surface.ghost_palette",
     .summary = "the colours of the haze of color_mode ghost",
     .when = "slice=3 surface.color_mode=ghost",
     .meanings = k_ghost_palette_meanings},

    {.path = "surface.trap",
     .summary = "colours by how close the orbit comes to a point, circle or line",
     .when = "slice=3 surface.color_mode=trap"},
    {.path = "surface.trap.shape",
     .summary = "what the orbit is measured against",
     .meanings = k_trap_shape_meanings},
    {.path = "surface.trap.center_re",
     .summary = "the trap's centre, real part",
     .useful = {-2, 2},
     .when = "surface.trap.shape!=line"},
    {.path = "surface.trap.center_im",
     .summary = "the trap's centre, imaginary part",
     .useful = {-2, 2}},
    {.path = "surface.trap.radius",
     .summary = "the radius of the circle",
     .useful = {0, 2},
     .when = "surface.trap.shape=circle"},
    {.path = "surface.trap.scale",
     .summary = "how far from the trap its colour reaches: half as strong at this distance",
     .useful = {0.01, 2, true}},
    {.path = "surface.trap.iterations",
     .summary = "how many points of the orbit are looked at",
     .useful = {8, 1000, true}},
    {.path = "surface.trap.iteration",
     .summary = "colours by when the orbit comes closest instead of how close"},
    {.path = "surface.trap.mix",
     .summary = "0 shows surface.palette, 1 the trap's colours",
     .useful = {0, 1}},

    {.path = "surface.period",
     .summary = "one colour for each period of the cycle that the orbit settles into",
     .when = "surface.color_mode=period",
     .detail = "The bulbs of the Mandelbrot set each have a period; it depends on c only."},
    {.path = "surface.period.iterations",
     .summary = "steps for the orbit to settle; too few leave the edges of bulbs grey",
     .useful = {100, 20000, true},
     .when = k_has_period},
    {.path = "surface.period.max_period",
     .summary = "the longest cycle looked for",
     .useful = {1, 128},
     .when = k_has_period},
    {.path = "surface.period.epsilon",
     .summary = "how closely the orbit must return to count as a cycle",
     .useful = {1e-5, 0.1, true},
     .when = k_has_period,
     .detail = "Larger finds cycles sooner, but may take a long one for a shorter one."},
    {.path = "surface.period.rings",
     .summary = "brightness rings in every bulb, from its centre to its edge; 0: flat colours",
     .useful = {0, 20},
     .when = k_has_period},
    {.path = "surface.period.fallback",
     .summary = "the colour where there is no cycle",
     .meanings = k_fallback_meanings},

    {.path = "surface.lines",
     .summary = "grid lines on the surface where coordinates cross even values",
     .when = "slice=3"},
    {.path = "surface.lines.enabled", .summary = "draws the lines"},
    {.path = "surface.lines.coordinates",
     .summary = "the coordinates that have lines",
     .when = "surface.lines.enabled=true",
     .detail = "In formulas with x, y, z, w, z0 stands for x and y and c for z and w. A coordinate "
               "that the slice holds fixed has none.",
     .meanings = k_line_meanings},
    {.path = "surface.lines.spacing",
     .summary = "the distance from one line to the next",
     .useful = {0.01, 1, true},
     .unit = "world units",
     .when = "surface.lines.enabled=true"},
    {.path = "surface.lines.width",
     .summary = "how thick the lines are",
     .useful = {0.5, 5},
     .unit = "pixels of an image 1080 high",
     .when = "surface.lines.enabled=true"},
    {.path = "surface.lines.color",
     .summary = "the colour of the lines",
     .when = "surface.lines.enabled=true",
     .example = "[1, 1, 1]"},

    {.path = "camera",
     .summary = "brightness, contrast and colour of the finished picture",
     .when = "slice=3 or formula=surface"},
    {.path = "camera.exposure",
     .summary = "brightness: 1 more is twice as bright",
     .useful = {-5, 5},
     .unit = "stops"},
    {.path = "camera.contrast",
     .summary = "pulls light and dark apart; 1 leaves the picture as it is",
     .useful = {0.5, 2}},
    {.path = "camera.saturation",
     .summary = "how strong the colours are: 0 grey, 1 as they are",
     .useful = {0, 2}},
    {.path = "camera.tone_mapping",
     .summary = "what happens to parts that are too bright",
     .meanings = k_tone_meanings},
    {.path = "camera.vignette",
     .summary = "darkens the corners; 1 turns them black",
     .useful = {0, 1}},

    {.path = "material",
     .summary = "what the 3D surface is made of: matt, metal, glass, mirror",
     .when = k_fractal_3d},
    {.path = "material.mode", .summary = "the kind of material", .meanings = k_material_meanings},
    {.path = "material.roughness",
     .summary = "0 is polished with a sharp highlight, 1 dull with a wide one",
     .useful = {0, 1},
     .when = k_reflects},
    {.path = "material.ior",
     .summary = "the refractive index: more reflection, and glass that bends light more",
     .useful = {1, 2.5},
     .when = "material.mode=metallic|dielectric|glass",
     .detail = "Water has 1.33, glass 1.5, diamond 2.4."},
    {.path = "material.reflection",
     .summary = "how strong reflections and the highlight are",
     .useful = {0, 3},
     .when = k_reflects},
    {.path = "material.transmission",
     .summary = "how clear the glass is; less tints and darkens what is seen through it",
     .useful = {0, 1},
     .when = "material.mode=glass"},
    {.path = "material.bounces",
     .summary = "reflections within reflections, each slower; 0 reflects only the surroundings",
     .useful = {0, 8},
     .when = "material.mode!=standard or floor.enabled=true floor.mode=metallic|mirror"},

    {.path = "floor", .summary = "a floor below the set, matt or reflecting", .when = k_fractal_3d},
    {.path = "floor.enabled", .summary = "shows the floor"},
    {.path = "floor.height",
     .summary = "where the floor lies, as a value of Im z0 (or y)",
     .useful = {-3, 1},
     .unit = "world units",
     .when = "floor.enabled=true",
     .detail = "It is seen from above only."},
    {.path = "floor.color",
     .summary = "the colour of the floor",
     .when = "floor.enabled=true",
     .example = "[0.6, 0.5, 0.4]"},
    {.path = "floor.mode",
     .summary = "what the floor is made of",
     .when = "floor.enabled=true",
     .meanings = k_floor_meanings},
    {.path = "floor.roughness",
     .summary = "blurs the surroundings reflected in the floor, not the set itself",
     .useful = {0, 1},
     .when = "floor.enabled=true floor.mode=metallic|mirror"},
    {.path = "floor.reflection",
     .summary = "how strongly the floor reflects; 3 is a full mirror",
     .useful = {0, 3},
     .when = "floor.enabled=true floor.mode=metallic|mirror"},
    {.path = "floor.shadows",
     .summary = "the set casts its shadow on the floor",
     .when = "floor.enabled=true raymarch.shadows=true"},

    {.path = "divider",
     .summary = "cuts the set open along a plane and shows its inside",
     .when = k_fractal_3d,
     .detail = "The command cut does it in one step: help cut."},
    {.path = "divider.enabled", .summary = "makes the cut"},
    {.path = "divider.point",
     .summary = "a point the cut goes through",
     .when = "divider.enabled=true divider.follow_camera=false",
     .example = "[0, 0, -0.5, 0]"},
    {.path = "divider.normal",
     .summary = "the direction the cut faces, towards the half that stays",
     .when = "divider.enabled=true divider.follow_camera=false",
     .example = "[1, 0, 0, 0]"},
    {.path = "divider.keep_positive",
     .summary = "which half stays: the one the normal points to, or the other",
     .when = "divider.enabled=true divider.follow_camera=false"},
    {.path = "divider.follow_camera",
     .summary = "the cut moves with the camera and faces it, so flying in shows cross-sections",
     .when = "divider.enabled=true"},
    {.path = "divider.depth",
     .summary = "where the moving cut lies: 0 at the camera, 1 through the centre of the view",
     .useful = {0, 2},
     .when = "divider.enabled=true divider.follow_camera=true"},
    {.path = "divider.face",
     .summary = "how the cut face is lit",
     .when = "divider.enabled=true",
     .meanings = k_face_meanings},

    {.path = "lens",
     .summary = "the camera's lens: projection, distortion and depth of field",
     .when = k_fractal_3d},
    {.path = "lens.projection",
     .summary = "how space is projected onto the picture",
     .meanings = k_projection_meanings},
    {.path = "lens.morph",
     .summary = "0 is perspective, 1 parallel, 2 reverse, and everything between",
     .useful = {0, 2},
     .when = "lens.projection=morph"},
    {.path = "lens.distortion",
     .summary = "bends straight lines near the edges: above 0 outwards (barrel), below 0 inwards",
     .useful = {-0.25, 0.25}},
    {.path = "lens.depth_of_field", .summary = "blurs what is nearer or farther than the focus"},
    {.path = "lens.focus_distance",
     .summary = "how far from the camera the picture is sharp",
     .useful = {0.05, 20, true},
     .unit = "world units",
     .when = "lens.depth_of_field=true lens.autofocus=false",
     .detail = "The command focus sets it to what lens.focus_point shows, the middle of the view "
               "unless picked."},
    {.path = "lens.autofocus",
     .summary = "keeps the focus on what lens.focus_point shows as the view moves",
     .when = "lens.depth_of_field=true"},
    {.path = "lens.focus_point",
     .summary = "the place in the picture that the autofocus looks at",
     .detail = "The command focus uses it too. The overlay's pick point, then a click, moves it."},
    {.path = "lens.focus_point.x",
     .summary = "from the left edge, 0, to the right one, 1",
     .useful = {0, 1}},
    {.path = "lens.focus_point.y",
     .summary = "from the bottom, 0, to the top, 1",
     .useful = {0, 1}},
    {.path = "lens.aperture",
     .summary = "how strong the blur is",
     .useful = {0, 0.3},
     .when = "lens.depth_of_field=true"},
    {.path = "lens.samples",
     .summary = "rays per pixel for the blur in exported images; more is less grainy, slower",
     .useful = {1, 64},
     .when = "lens.depth_of_field=true",
     .detail = "The window takes one per frame and averages them while the view rests."},
    {.path = "lens.chromatic_aberration",
     .summary = "red and blue fringes along edges, as from a cheap lens",
     .useful = {0, 0.01},
     .unit = "of the image height"},

    {.path = "ghost_rays",
     .summary = "faint copies of the neighbouring slices, from the direction 3D leaves out",
     .when = k_fractal_3d},
    {.path = "ghost_rays.enabled", .summary = "shows the copies"},
    {.path = "ghost_rays.strength",
     .summary = "how clearly the copies show",
     .useful = {0, 1},
     .when = "ghost_rays.enabled=true"},
    {.path = "ghost_rays.angle",
     .summary = "how far the rays tilt into the hidden direction: how distant the slices are",
     .useful = {0, 30},
     .unit = "degrees",
     .when = "ghost_rays.enabled=true"},
    {.path = "ghost_rays.count",
     .summary = "copies on each side, each slower",
     .useful = {1, 8},
     .when = "ghost_rays.enabled=true"},

    {.path = "light", .summary = "where the light of the 3D view is", .when = "slice=3"},
    {.path = "light.position",
     .summary = "the light's place, in all four coordinates",
     .detail = "The command light puts it in front of the camera.",
     .example = "[1, 1, -1, 0]"},
    {.path = "light.radius",
     .summary = "the size of the small sphere that shows the light; 0 hides it",
     .useful = {0, 0.1},
     .unit = "world units",
     .when = k_fractal,
     .detail = "Shadows and the halo around the light do not depend on it."},

    {.path = "lighting",
     .summary = "softer, more natural light: darker crevices, soft shadows, light from the sky",
     .when = k_fractal_3d},
    {.path = "lighting.ao", .summary = "ambient occlusion: darkens crevices and corners"},
    {.path = "lighting.ao_strength",
     .summary = "how dark the crevices get",
     .useful = {0, 3},
     .when = "lighting.ao=true or lighting.gi=true",
     .detail = "With lighting.gi it only shows while the view moves."},
    {.path = "lighting.ao_radius",
     .summary = "how far away parts of the set still darken a point",
     .useful = {0.01, 0.5, true},
     .unit = "world units",
     .when = "lighting.ao=true or lighting.gi=true"},
    {.path = "lighting.soft_shadows",
     .summary = "shadows with soft edges",
     .when = "raymarch.shadows=true"},
    {.path = "lighting.softness",
     .summary = "smaller gives softer and darker shadows, larger sharper ones",
     .useful = {4, 100, true},
     .when = "raymarch.shadows=true lighting.soft_shadows=true"},
    {.path = "lighting.gi",
     .summary = "global illumination: light from the sky and off the set itself, slower",
     .detail = "Grainy at first; it clears up while the view rests."},
    {.path = "lighting.gi_samples",
     .summary = "light paths per pixel in exported images; more is less grainy, slower",
     .useful = {1, 256, true},
     .when = "lighting.gi=true",
     .detail = "The window takes one per frame and averages them while the view rests."},
    {.path = "lighting.sky_color",
     .summary = "the colour of the light from the sky",
     .when = "lighting.gi=true",
     .example = "[1, 0.8, 0.6]"},
    {.path = "lighting.sky_strength",
     .summary = "how bright the sky's light is",
     .useful = {0, 5},
     .when = "lighting.gi=true"},
    {.path = "lighting.bounce",
     .summary = "how much light the set throws back onto itself",
     .useful = {0, 3},
     .when = "lighting.gi=true"},

    {.path = "atmosphere",
     .summary = "glow around the set, fog, and bloom around bright parts",
     .when = "slice=3"},
    {.path = "atmosphere.glow", .summary = "the space close to the set glows", .when = k_fractal},
    {.path = "atmosphere.glow_strength",
     .summary = "how bright the glow is",
     .useful = {0, 2},
     .when = k_glows},
    {.path = "atmosphere.glow_radius",
     .summary = "how far from the set the glow reaches",
     .useful = {0.005, 0.5, true},
     .unit = "world units",
     .when = k_glows},
    {.path = "atmosphere.glow_color_mode",
     .summary = "where the glow's colour comes from",
     .when = k_glows,
     .meanings = k_glow_color_meanings},
    {.path = "atmosphere.glow_color",
     .summary = "the colour of the glow",
     .when = "formula!=surface atmosphere.glow=true atmosphere.glow_color_mode=color",
     .example = "[1, 0.4, 0.1]"},
    {.path = "atmosphere.fog", .summary = "distant parts fade into fog", .when = k_fractal},
    {.path = "atmosphere.fog_density",
     .summary = "how thick the fog is; it looks the same at every zoom",
     .useful = {0, 5},
     .when = k_foggy},
    {.path = "atmosphere.fog_color",
     .summary = "the colour that distant parts fade to",
     .when = k_foggy,
     .detail = "The default is the background's, so the set fades into it.",
     .example = "[0.3, 0.3, 0.35]"},
    {.path = "atmosphere.bloom", .summary = "bright parts bleed light into their surroundings"},
    {.path = "atmosphere.bloom_strength",
     .summary = "how much light bleeds",
     .useful = {0, 3},
     .when = "atmosphere.bloom=true"},
    {.path = "atmosphere.bloom_threshold",
     .summary = "how bright a part must be to bleed; lower takes in more of the picture",
     .useful = {0, 1},
     .when = "atmosphere.bloom=true"},
    {.path = "atmosphere.bloom_radius",
     .summary = "how far the light bleeds",
     .useful = {0, 0.3},
     .unit = "of the image height",
     .when = "atmosphere.bloom=true"},
};

constexpr FieldInfo k_speeds[] = {
    {.path = "speed", .summary = "how fast the keys move and turn (a setting of mj, not the view)"},
    {.path = "speed.move",
     .summary = "how fast the keys move",
     .useful = {0.01, 20, true},
     .unit = "view heights per second"},
    {.path = "speed.turn",
     .summary = "how fast the keys turn the view",
     .useful = {0.05, 4, true},
     .unit = "radians per second"},
};

// --- conditions ------------------------------------------------------------------------------

std::vector<std::string_view> split(std::string_view text, std::string_view separator) {
    std::vector<std::string_view> parts;
    while (!text.empty()) {
        const size_t at = text.find(separator);
        parts.push_back(text.substr(0, at));
        if (at == std::string_view::npos) break;
        text.remove_prefix(at + separator.size());
    }
    return parts;
}

struct Term {
    std::string_view path, values;
    bool equal = true;
};

Term parse_term(std::string_view term) {
    const size_t at = term.find('=');
    const bool equal = term[at - 1] != '!';
    return {term.substr(0, equal ? at : at - 1), term.substr(at + 1), equal};
}

bool term_holds(const ViewState& state, std::string_view text) {
    const Term term = parse_term(text);
    const auto field = number_field(state, term.path);
    if (!field) return false;
    const std::string value = number_text(*field);
    const auto values = split(term.values, "|");
    return (std::ranges::find(values, value) != values.end()) == term.equal;
}

bool terms_hold(const ViewState& state, std::string_view terms) {
    return std::ranges::all_of(split(terms, " "),
                               [&](std::string_view t) { return term_holds(state, t); });
}

bool condition_holds(const ViewState& state, std::string_view when) {
    return when.empty() || std::ranges::any_of(split(when, " or "), [&](std::string_view terms) {
               return terms_hold(state, terms);
           });
}

std::string term_text(std::string_view text) {
    if (text == "slice=3") return "3D";
    if (text == "slice=2") return "2D";
    const Term term = parse_term(text);
    const auto values = split(term.values, "|");
    std::string list;
    for (size_t i = 0; i < values.size(); ++i)
        list += mj::format("{}{}", i == 0 ? "" : i + 1 < values.size() ? ", " : " or ", values[i]);
    return mj::format("{}{}{}", term.path, term.equal ? "=" : " other than ", list);
}

} // namespace

std::span<const FieldInfo> field_catalogue() {
    return k_catalogue;
}

const FieldInfo* field_info(std::string_view path) {
    const auto found = std::ranges::find(k_catalogue, path, &FieldInfo::path);
    return found == std::end(k_catalogue) ? nullptr : &*found;
}

const FieldInfo* speed_info(std::string_view name) {
    const auto found = std::ranges::find(k_speeds, name, &FieldInfo::path);
    return found == std::end(k_speeds) ? nullptr : &*found;
}

bool field_applies(const ViewState& state, std::string_view path) {
    for (size_t end = path.find('.');; end = path.find('.', end + 1)) {
        const FieldInfo* info = field_info(path.substr(0, end));
        if (info && !condition_holds(state, info->when)) return false;
        if (end == std::string_view::npos) return true;
    }
}

std::string field_condition(std::string_view path, const ViewState* state, bool own) {
    std::vector<std::string> parts; // each once, though a group and its field may both name it
    const auto add = [&](std::string part) {
        if (std::ranges::find(parts, part) == parts.end()) parts.push_back(std::move(part));
    };
    for (size_t end = own ? std::string_view::npos : path.find('.');;
         end = path.find('.', end + 1)) {
        const FieldInfo* info = field_info(path.substr(0, end));
        if (info && !info->when.empty() && !(state && condition_holds(*state, info->when))) {
            const auto alternatives = split(info->when, " or ");
            if (alternatives.size() == 1) {
                for (const std::string_view term : split(info->when, " "))
                    if (!state || !term_holds(*state, term)) add(term_text(term));
            } else {
                std::string any;
                for (const std::string_view terms : alternatives) {
                    std::string all;
                    for (const std::string_view term : split(terms, " "))
                        if (!state || !term_holds(*state, term))
                            all += mj::format("{}{}", all.empty() ? "" : " and ", term_text(term));
                    any += mj::format("{}{}", any.empty() ? "" : ", or ", all);
                }
                add(std::move(any));
            }
        }
        if (end == std::string_view::npos) break;
    }
    std::string out;
    for (const std::string& part : parts) out += (out.empty() ? "" : "; ") + part;
    return out;
}

} // namespace mj

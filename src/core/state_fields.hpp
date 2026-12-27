#pragma once

// The serialisable fields of the state structs, described once. Visitors walk these
// descriptions: JSON reading and writing (state.cpp) and the overlay's field listing.
// Adding a field to a state struct means adding one line here and one in field_catalogue.cpp.
//
// A visitor provides:
//   number(name, double&, Bounds)           JSON number
//   coordinate(name, double&, Bounds)       decimal string, read as a double
//   coordinates(name, Vec4&)                four decimal strings, read as doubles
//   point(name, Point4&)                    four decimal strings, kept exactly
//   columns(name, Mat4&)                    four columns of four numbers
//   color(name, Color&)                     three numbers, linear RGB
//   integer(name, int&, int min, int max)
//   boolean(name, bool&)
//   enumeration(name, E&, names)            string; names[i] is the name of value i
//   text(name, std::string&)                string
//   object(name, T&)                        nested struct, described by describe(visitor, T&)
// `Self` may be const-qualified, so one description serves readers and writers.

#include "core/state.hpp"

#include <concepts>
#include <limits>
#include <string_view>
#include <type_traits>

namespace mj {

struct Bounds {
    double min = -std::numeric_limits<double>::infinity();
    double max = std::numeric_limits<double>::infinity();
};

inline constexpr std::string_view k_formula_names[] = {
    "complex_pair",           "surface",          "quaternion_mandelbrot", "quaternion_julia",
    "burning_ship",           "tricorn",          "bicomplex_mandelbrot",  "bicomplex_julia",
    "bristorbrot_mandelbrot", "bristorbrot_julia"};
inline constexpr std::string_view k_precision_names[] = {"auto", "float", "perturbation", "double"};
inline constexpr std::string_view k_iterations_mode_names[] = {"fixed", "adaptive"};
inline constexpr std::string_view k_march_step_names[] = {"escape_count", "distance"};
inline constexpr std::string_view k_hit_refine_names[] = {"none", "bisect"};
inline constexpr std::string_view k_surface_normal_names[] = {"shading_limit", "escape"};
inline constexpr std::string_view k_escape_radius_names[] = {"fixed", "parameter"};
inline constexpr std::string_view k_surface_palette_names[] = {
    "classic", "electric", "fire",   "ocean",          "prismatic",
    "ice",     "icebox",   "normal", "point_distance", "travel_distance"};
inline constexpr std::string_view k_color_mode_names[] = {"palette", "monochrome", "ghost", "trap",
                                                          "period"};
inline constexpr std::string_view k_trap_shape_names[] = {"point", "circle", "line", "cross"};
inline constexpr std::string_view k_period_fallback_names[] = {"palette", "grey"};
inline constexpr std::string_view k_line_coordinates_names[] = {"c", "z0", "all"};
inline constexpr std::string_view k_ghost_palette_names[] = {"neon",   "fire",       "ocean",
                                                             "aurora", "monochrome", "ice"};
inline constexpr std::string_view k_tone_mapping_names[] = {"off", "reinhard", "aces"};
inline constexpr std::string_view k_material_mode_names[] = {"standard", "metallic", "dielectric",
                                                             "glass", "mirror"};
inline constexpr std::string_view k_floor_mode_names[] = {"standard", "metallic", "mirror"};
inline constexpr std::string_view k_projection_names[] = {
    "perspective", "orthographic", "isometric", "oblique", "curvilinear", "reverse", "morph"};
inline constexpr std::string_view k_glow_color_names[] = {"palette", "color"};
inline constexpr std::string_view k_cut_face_names[] = {"orbit", "flat"};

template <class Self, class T>
concept same_or_const = std::same_as<std::remove_const_t<Self>, T>;

template <class V, same_or_const<Palette> Self> void describe(V& v, Self& palette) {
    v.number("frequency", palette.frequency, {0.0, 1e3});
    v.number("phase", palette.phase, {});
}

// The complex function view (core/function_view.hpp).
inline constexpr std::string_view k_function_target_names[] = {"cartesian", "polar", "log_polar"};
inline constexpr std::string_view k_function_color_names[] = {"phase", "fourth"};
inline constexpr std::string_view k_slice_band_names[] = {"off", "highlight", "only"};

template <class V, same_or_const<ComplexFunction> Self> void describe(V& v, Self& f) {
    v.text("z", f.z);
    v.text("w", f.w);
    v.coordinates("domain", f.domain);
    v.integer("resolution", f.resolution, 2, 2048);
    v.enumeration("target", f.target, k_function_target_names);
    v.number("clip", f.clip, {0.0, 1e30});
    v.enumeration("color", f.color, k_function_color_names);
    v.boolean("modulus_bands", f.modulus_bands);
    v.integer("phase_bands", f.phase_bands, 0, 360);
    v.enumeration("band", f.band, k_slice_band_names);
    v.number("band_center", f.band_center, {-1e30, 1e30});
    v.number("band_width", f.band_width, {1e-9, 1e30});
}

template <class V, same_or_const<OrbitFixed> Self> void describe(V& v, Self& f) {
    v.coordinates("z0", f.z0);
    v.coordinates("c", f.c);
}

template <class V, same_or_const<Frame> Self> void describe(V& v, Self& frame) {
    v.point("origin", frame.origin);
    v.columns("axes", frame.axes);
    v.coordinate("scale", frame.scale, {std::numeric_limits<double>::min(), 1e6});
}

template <class V, same_or_const<Raymarch> Self> void describe(V& v, Self& r) {
    v.number("fov", r.fov, {1.0, 179.0});
    v.number("max_distance", r.max_distance, {1e-3, 1e6});
    v.number("bound_radius", r.bound_radius, {1e-3, 1e6});
    v.integer("max_steps", r.max_steps, 1, 1'000'000);
    v.number("step", r.step, {0.0, 10.0});
    v.number("bailout", r.bailout, {2.0, 1e300});
    v.integer("shading_iterations", r.shading_iterations, 1, 100'000'000);
    v.boolean("shadows", r.shadows);
    v.integer("shadow_steps", r.shadow_steps, 1, 100'000);
    v.number("shadow_bias", r.shadow_bias, {0.0, 10.0});
    v.number("detail_scale", r.detail_scale, {0.0, 1e3});
    v.number("surface_glow", r.surface_glow, {0.0, 10.0});
    v.enumeration("march", r.march, k_march_step_names);
    v.enumeration("refine", r.refine, k_hit_refine_names);
    v.boolean("mid_guard", r.mid_guard);
    v.enumeration("normal", r.normal, k_surface_normal_names);
    v.enumeration("escape_radius", r.escape_radius, k_escape_radius_names);
}

template <class V, same_or_const<Trap> Self> void describe(V& v, Self& t) {
    v.enumeration("shape", t.shape, k_trap_shape_names);
    v.number("center_re", t.center_re, {-1e3, 1e3});
    v.number("center_im", t.center_im, {-1e3, 1e3});
    v.number("radius", t.radius, {0.0, 1e3});
    v.number("scale", t.scale, {1e-6, 1e3});
    v.integer("iterations", t.iterations, 1, 4096);
    v.boolean("iteration", t.iteration);
    v.number("mix", t.mix, {0.0, 1.0});
}

template <class V, same_or_const<Period> Self> void describe(V& v, Self& p) {
    v.integer("iterations", p.iterations, 0, 100'000);
    v.integer("max_period", p.max_period, 1, 1024);
    v.number("epsilon", p.epsilon, {1e-7, 1.0});
    v.integer("rings", p.rings, 0, 100);
    v.enumeration("fallback", p.fallback, k_period_fallback_names);
}

template <class V, same_or_const<Lines> Self> void describe(V& v, Self& l) {
    v.boolean("enabled", l.enabled);
    v.enumeration("coordinates", l.coordinates, k_line_coordinates_names);
    v.number("spacing", l.spacing, {1e-6, 1e3});
    v.number("width", l.width, {0.0, 100.0});
    v.color("color", l.color);
}

template <class V, same_or_const<Surface> Self> void describe(V& v, Self& s) {
    v.enumeration("palette", s.palette, k_surface_palette_names);
    v.enumeration("color_mode", s.color_mode, k_color_mode_names);
    v.boolean("smooth", s.smooth);
    v.number("smooth_scale", s.smooth_scale, {0.0, 1e3});
    v.color("mono_color", s.mono_color);
    v.coordinates("palette_point", s.palette_point);
    v.enumeration("ghost_palette", s.ghost_palette, k_ghost_palette_names);
    v.object("trap", s.trap);
    v.object("period", s.period);
    v.object("lines", s.lines);
}

template <class V, same_or_const<Camera> Self> void describe(V& v, Self& c) {
    v.number("exposure", c.exposure, {-20.0, 20.0});
    v.number("contrast", c.contrast, {0.0, 10.0});
    v.number("saturation", c.saturation, {0.0, 10.0});
    v.enumeration("tone_mapping", c.tone_mapping, k_tone_mapping_names);
    v.number("vignette", c.vignette, {0.0, 1.0});
}

template <class V, same_or_const<Material> Self> void describe(V& v, Self& m) {
    v.enumeration("mode", m.mode, k_material_mode_names);
    v.number("roughness", m.roughness, {0.0, 1.0});
    v.number("ior", m.ior, {1.0, 4.0});
    v.number("reflection", m.reflection, {0.0, 3.0});
    v.number("transmission", m.transmission, {0.0, 1.0});
    v.integer("bounces", m.bounces, 0, 8);
}

template <class V, same_or_const<Floor> Self> void describe(V& v, Self& f) {
    v.boolean("enabled", f.enabled);
    v.number("height", f.height, {-1e3, 1e3});
    v.color("color", f.color);
    v.enumeration("mode", f.mode, k_floor_mode_names);
    v.number("roughness", f.roughness, {0.0, 1.0});
    v.number("reflection", f.reflection, {0.0, 3.0});
    v.boolean("shadows", f.shadows);
}

template <class V, same_or_const<Divider> Self> void describe(V& v, Self& d) {
    v.boolean("enabled", d.enabled);
    v.coordinates("point", d.point);
    v.coordinates("normal", d.normal);
    v.boolean("keep_positive", d.keep_positive);
    v.boolean("follow_camera", d.follow_camera);
    v.number("depth", d.depth, {0.0, 1e3});
    v.enumeration("face", d.face, k_cut_face_names);
}

template <class V, same_or_const<ScreenPoint> Self> void describe(V& v, Self& p) {
    v.number("x", p.x, {0.0, 1.0});
    v.number("y", p.y, {0.0, 1.0});
}

template <class V, same_or_const<Lens> Self> void describe(V& v, Self& l) {
    v.enumeration("projection", l.projection, k_projection_names);
    v.number("morph", l.morph, {0.0, 2.0});
    v.number("distortion", l.distortion, {-1.0, 1.0});
    v.boolean("depth_of_field", l.depth_of_field);
    v.number("focus_distance", l.focus_distance, {0.0, 1e3});
    v.boolean("autofocus", l.autofocus);
    v.object("focus_point", l.focus_point);
    v.number("aperture", l.aperture, {0.0, 10.0});
    v.integer("samples", l.samples, 1, 256);
    v.number("chromatic_aberration", l.chromatic_aberration, {0.0, 0.1});
}

template <class V, same_or_const<GhostRays> Self> void describe(V& v, Self& g) {
    v.boolean("enabled", g.enabled);
    v.number("strength", g.strength, {0.0, 1.0});
    v.number("angle", g.angle, {0.0, 90.0});
    v.integer("count", g.count, 1, 8);
}

template <class V, same_or_const<Light> Self> void describe(V& v, Self& light) {
    v.coordinates("position", light.position);
    v.number("radius", light.radius, {0.0, 1e3});
}

template <class V, same_or_const<Lighting> Self> void describe(V& v, Self& l) {
    v.boolean("ao", l.ao);
    v.number("ao_strength", l.ao_strength, {0.0, 10.0});
    v.number("ao_radius", l.ao_radius, {1e-4, 10.0});
    v.boolean("soft_shadows", l.soft_shadows);
    v.number("softness", l.softness, {0.1, 1e3});
    v.boolean("gi", l.gi);
    v.integer("gi_samples", l.gi_samples, 1, 1024);
    v.color("sky_color", l.sky_color);
    v.number("sky_strength", l.sky_strength, {0.0, 100.0});
    v.number("bounce", l.bounce, {0.0, 10.0});
}

template <class V, same_or_const<Atmosphere> Self> void describe(V& v, Self& a) {
    v.boolean("glow", a.glow);
    v.number("glow_strength", a.glow_strength, {0.0, 100.0});
    v.number("glow_radius", a.glow_radius, {1e-6, 100.0});
    v.enumeration("glow_color_mode", a.glow_color_mode, k_glow_color_names);
    v.color("glow_color", a.glow_color);
    v.boolean("fog", a.fog);
    v.number("fog_density", a.fog_density, {0.0, 1e3});
    v.color("fog_color", a.fog_color);
    v.boolean("bloom", a.bloom);
    v.number("bloom_strength", a.bloom_strength, {0.0, 10.0});
    v.number("bloom_threshold", a.bloom_threshold, {0.0, 100.0});
    v.number("bloom_radius", a.bloom_radius, {0.0, 1.0});
}

template <class V, same_or_const<ViewState> Self> void describe(V& v, Self& state) {
    v.enumeration("formula", state.formula, k_formula_names);
    v.object("function", state.function);
    v.object("fixed", state.fixed);
    v.integer("power", state.power, 2, 16);
    v.integer("slice", state.slice_dim, 2, 3);
    v.enumeration("precision", state.precision, k_precision_names);
    v.boolean("bla", state.bla);
    v.object("frame", state.frame);
    v.integer("iterations", state.max_iterations, 1, 100'000'000);
    v.enumeration("iterations_mode", state.iterations_mode, k_iterations_mode_names);
    v.number("bailout", state.bailout, {2.0, 1e300});
    v.object("palette", state.palette);
    v.object("raymarch", state.raymarch);
    v.object("surface", state.surface);
    v.object("camera", state.camera);
    v.object("material", state.material);
    v.object("floor", state.floor);
    v.object("divider", state.divider);
    v.object("lens", state.lens);
    v.object("ghost_rays", state.ghost_rays);
    v.object("light", state.light);
    v.object("lighting", state.lighting);
    v.object("atmosphere", state.atmosphere);
}

} // namespace mj

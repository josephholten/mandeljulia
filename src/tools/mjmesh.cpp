// mjmesh: the 3D slice of a state file as a closed, printable mesh (binary STL or PLY).
// The field runs on the GPU without a window (EGL on Linux); cleanup and marching cubes run
// on the CPU. See src/mesh/slice_mesh.hpp for the pipeline.

#include "core/compat.hpp"
#include "core/decimal.hpp"
#include "core/image.hpp"
#include "gpu/headless.hpp"
#include "mesh/mesh_io.hpp"
#include "mesh/slice_mesh.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace mj;

constexpr const char* k_usage = R"(usage: mjmesh [options] STATE.json -o OUT.stl

  STATE.json can also be a PNG from mj or mjrender, or a built-in example (mjstate --list).
  Meshes the 3D slice of a state (frame axes 0-2, the hyperplane the 3D view shows) for
  3D printing. Print orientation: X = screen right, Y = into the screen, Z = screen up.

  -o FILE             output: .stl (binary) or .ply (binary, indexed, vertex colours);
                      repeat to write both
  --resolution N      voxels along the longest box side (default 256)
  --box X0,X1,Y0,Y1,Z0,Z1
                      box in slice coordinates (default: cube of half-size
                      raymarch.bound_radius about the frame origin)
  --thicken L         solid where the distance estimate is at most L, which fattens
                      filaments so they survive printing; world units, or with the suffix
                      "vox" or "mm" (default 1vox)
  --close R           morphological closing by R voxels (default 0)
  --no-fill           keep enclosed cavities (default: fill them; they cannot be printed
                      and only add hidden triangles)
  --min-component V   drop solid components under V voxels, or under V% of the solid;
                      0 keeps all (default: keep only the largest)
  --size-mm L         longest box side in millimetres (default 100)
  --bailout R         escape radius for the distance estimate (default 64)
  --no-colors         PLY without vertex colours
  --dense             second pass evaluates every voxel (default: only next to the surface)
  --set KEY=VALUE     override a state field, e.g. --set iterations=200 (repeatable)
  --shaders DIR       read shaders from DIR (default: source tree in development builds,
                      else built in)
  -q                  only report errors and warnings
)";

struct Options {
    std::filesystem::path input, shader_dir;
    std::vector<std::filesystem::path> outputs;
    std::vector<std::string> settings;
    SliceMeshOptions mesh;
    bool quiet = false;
};

template <class T> bool parse_number(std::string_view text, T& out) {
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size();
}

// Decimal::parse rather than std::from_chars, which Apple's libc++ lacks for floating point.
bool parse_number(std::string_view text, double& out) {
    const std::optional<Decimal> parsed = Decimal::parse(text);
    if (parsed) out = parsed->to_double();
    return parsed.has_value();
}

bool parse_length(std::string_view text, Length& out) {
    Length::Unit unit = Length::Unit::world;
    if (text.ends_with("vox")) {
        unit = Length::Unit::voxels;
        text.remove_suffix(3);
    } else if (text.ends_with("mm")) {
        unit = Length::Unit::mm;
        text.remove_suffix(2);
    }
    double value = 0.0;
    if (!parse_number(text, value) || !(value >= 0.0) || !std::isfinite(value)) return false;
    out = {value, unit};
    return true;
}

bool parse_box(std::string_view text, std::array<double, 6>& box) {
    for (int i = 0; i < 6; ++i) {
        const auto comma = text.find(',');
        if ((comma == std::string_view::npos) != (i == 5)) return false;
        if (!parse_number(text.substr(0, comma), box[i])) return false;
        text.remove_prefix(i == 5 ? text.size() : comma + 1);
    }
    return box[0] < box[1] && box[2] < box[3] && box[4] < box[5];
}

Result<Options> parse(int argc, char** argv) {
    Options o;
    auto fail = [](std::string message) { return mj::unexpected(Error{std::move(message)}); };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "-h" || arg == "--help") return fail("");
        if (arg == "-q")
            o.quiet = true;
        else if (arg == "--no-fill")
            o.mesh.fill_cavities = false;
        else if (arg == "--no-colors")
            o.mesh.colors = false;
        else if (arg == "--dense")
            o.mesh.skip_unneeded = false;
        else if (arg == "-o" && has_value)
            o.outputs.emplace_back(argv[++i]);
        else if (arg == "--shaders" && has_value)
            o.shader_dir = argv[++i];
        else if (arg == "--set" && has_value)
            o.settings.emplace_back(argv[++i]);
        else if (arg == "--resolution" && has_value) {
            if (!parse_number(std::string_view(argv[++i]), o.mesh.resolution) ||
                o.mesh.resolution < 2 || o.mesh.resolution > 16384)
                return fail("--resolution: expected an integer from 2 to 16384");
        } else if (arg == "--box" && has_value) {
            std::array<double, 6> box{};
            if (!parse_box(argv[++i], box))
                return fail("--box: expected X0,X1,Y0,Y1,Z0,Z1 with X0 < X1 etc.");
            o.mesh.box = box;
        } else if (arg == "--thicken" && has_value) {
            if (!parse_length(argv[++i], o.mesh.thicken))
                return fail("--thicken: expected a length >= 0, e.g. 0.01, 1.5vox or 0.4mm");
        } else if (arg == "--close" && has_value) {
            if (!parse_number(std::string_view(argv[++i]), o.mesh.close_radius) ||
                o.mesh.close_radius < 0)
                return fail("--close: expected a number of voxels >= 0");
        } else if (arg == "--min-component" && has_value) {
            std::string_view value = argv[++i];
            if (value.ends_with('%')) {
                value.remove_suffix(1);
                double percent = 0.0;
                if (!parse_number(value, percent) || !(percent > 0.0 && percent <= 100.0))
                    return fail("--min-component: expected a percentage in (0, 100]");
                o.mesh.min_component_fraction = percent / 100.0;
            } else if (!parse_number(value, o.mesh.min_component) || o.mesh.min_component < 0) {
                return fail("--min-component: expected a voxel count >= 0 or a percentage");
            }
        } else if (arg == "--size-mm" && has_value) {
            if (!parse_number(std::string_view(argv[++i]), o.mesh.size_mm) ||
                !(o.mesh.size_mm > 0.0))
                return fail("--size-mm: expected a positive number");
        } else if (arg == "--bailout" && has_value) {
            if (!parse_number(std::string_view(argv[++i]), o.mesh.bailout) ||
                !(o.mesh.bailout >= 2.0 && o.mesh.bailout <= 1e9))
                return fail("--bailout: expected a number from 2 to 1e9");
        } else if (arg.starts_with("-"))
            return fail(mj::format("unknown option {}", arg));
        else if (o.input.empty())
            o.input = arg;
        else
            return fail("exactly one state file expected");
    }
    if (o.input.empty()) return fail("no state file");
    if (o.outputs.empty()) return fail("no output (-o FILE.stl or FILE.ply)");
    for (const auto& output : o.outputs) {
        const std::string extension = output.extension().string();
        if (extension != ".stl" && extension != ".ply" && extension != ".STL" &&
            extension != ".PLY")
            return fail(mj::format("{}: unknown mesh format (use .stl or .ply)", output.string()));
    }
    return o;
}

std::string with_commas(std::size_t n) {
    std::string digits = std::to_string(n), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    auto options = parse(argc, argv);
    if (!options) {
        if (!options.error().message.empty())
            std::fprintf(stderr, "mjmesh: %s\n", options.error().message.c_str());
        std::fputs(k_usage, stderr);
        return 2;
    }
    const Options& o = *options;
    const auto fail = [](const std::string& message) {
        std::fprintf(stderr, "mjmesh: %s\n", message.c_str());
        return 1;
    };

    auto state = load_view(o.input);
    for (const auto& setting : o.settings)
        if (state)
            if (auto applied = apply_setting(*state, setting); !applied)
                state = mj::unexpected(applied.error());
    if (!state) return fail(mj::format("{}: {}", o.input.string(), state.error().message));

    auto context = HeadlessContext::create();
    if (!context) return fail(context.error().message);
    const ShaderFiles shaders = ShaderFiles::find(o.shader_dir);
    auto field = VoxelField::create(shaders, (*context)->target());
    if (!field) return fail(field.error().message);

    const auto log = [&](std::string_view line) {
        if (!o.quiet) std::printf("%.*s\n", static_cast<int>(line.size()), line.data());
    };
    log(mj::format("{}; shaders {}", (*context)->description(), shaders.description()));

    SliceMeshStats stats;
    const auto start = std::chrono::steady_clock::now();
    auto mesh = mesh_slice(*state, o.mesh, **field, stats);
    if (!mesh) return fail(mesh.error().message);

    const VoxelBox& box = stats.box;
    const double mm = stats.mm_per_unit;
    const double total = static_cast<double>(box.n[0]) * box.n[1] * box.n[2];
    const Vec3 hi = box.max();
    log(mj::format("box [{:.4g}, {:.4g}] x [{:.4g}, {:.4g}] x [{:.4g}, {:.4g}], {} x {} x {} "
                   "voxels of {:.4g} ({:.3f} mm), thicken {:.4g} ({:.3f} mm), {} iterations",
                   box.min[0], hi[0], box.min[1], hi[1], box.min[2], hi[2], box.n[0], box.n[1],
                   box.n[2], box.h, box.h * mm, stats.thicken, stats.thicken * mm,
                   state->max_iterations));
    log(mj::format("  field (GPU)        {:7.2f} s  solid {} voxels ({:.2f}%)", stats.field_seconds,
                   with_commas(stats.solid_voxels),
                   100.0 * static_cast<double>(stats.solid_voxels) / total));
    if (o.mesh.close_radius > 0)
        log(mj::format("  close              {:7.2f} s  added {} voxels", stats.close_seconds,
                       with_commas(stats.closed_voxels)));
    if (o.mesh.fill_cavities)
        log(mj::format("  fill cavities      {:7.2f} s  filled {} voxels", stats.fill_seconds,
                       with_commas(stats.filled_voxels)));
    log(mj::format("  components         {:7.2f} s  {} found, {} kept (largest {} voxels), "
                   "removed {} voxels",
                   stats.components_seconds, with_commas(stats.components.components),
                   with_commas(stats.components.kept), with_commas(stats.components.largest),
                   with_commas(stats.components.removed_voxels)));
    log(mj::format("  surface (GPU + MC) {:7.2f} s  marching cubes {:.2f} s, field at {:.2f}% "
                   "of voxels",
                   stats.surface_seconds, stats.marching_cubes_seconds,
                   100.0 * static_cast<double>(stats.needed_voxels) / total));

    auto check_start = std::chrono::steady_clock::now();
    const MeshReport report = check_mesh(*mesh);
    const double check_seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - check_start).count();
    log(mj::format("  check              {:7.2f} s", check_seconds));
    const auto yes = [](bool b) { return b ? "yes" : "NO"; };
    log(mj::format("mesh: {} triangles, {} vertices, {} component(s), Euler characteristic {}",
                   with_commas(report.triangles), with_commas(report.vertices),
                   with_commas(report.components), report.euler));
    log(mj::format("  watertight {}, manifold {}, oriented {} (boundary edges {}, non-manifold "
                   "edges {}, misoriented edges {}, non-manifold vertices {}, degenerate "
                   "triangles {})",
                   yes(report.watertight()), yes(report.manifold()), yes(report.oriented()),
                   report.boundary_edges, report.nonmanifold_edges, report.misoriented_edges,
                   report.nonmanifold_vertices, report.degenerate_triangles));
    log(mj::format("  volume {:.2f} cm^3, area {:.1f} cm^2, size {:.1f} x {:.1f} x {:.1f} mm",
                   report.volume / 1000.0, report.area / 100.0, report.max[0] - report.min[0],
                   report.max[1] - report.min[1], report.max[2] - report.min[2]));

    for (const auto& output : o.outputs) {
        const auto write_start = std::chrono::steady_clock::now();
        if (auto written = write_mesh(output, *mesh); !written)
            return fail(written.error().message);
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(output, ec);
        log(mj::format(
            "wrote {} ({:.1f} MB, {:.2f} s)", output.string(),
            ec ? 0.0 : static_cast<double>(bytes) / 1e6,
            std::chrono::duration<double>(std::chrono::steady_clock::now() - write_start).count()));
    }
    log(mj::format(
        "total {:.2f} s",
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()));
    if (!report.manifold() || report.volume <= 0.0) {
        std::fprintf(stderr, "mjmesh: warning: the mesh failed its checks (see above)\n");
        return 1;
    }
    return 0;
}

#pragma once

// The viewer's image export: the view as a large PNG (Jan's high-resolution screenshot, 8000 x
// 6000 by default), drawn in parts by gpu/tiled as mjrender draws it, and compressed into the
// file as the rows come (core/image.hpp's PngWriter), so neither the GPU nor memory limits the
// size. It works a few milliseconds per frame: the view keeps responding, the overlay shows
// the progress, and a cancel or a reload of the code drops it with its half-written file.
// The file goes next to the state file, named as F12's screenshots; on the web it is
// downloaded. The PNG carries the view's state, as F12's does (not the export's framing or
// quality overrides).

#include "core/export_settings.hpp"
#include "gpu/renderer.hpp"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace mj {

// The largest image the export makes. On the web the PNG is assembled in the browser's
// memory (the in-memory file system, then a download), so it stays at Jan's 8000 x 6000.
#ifdef __EMSCRIPTEN__
inline constexpr double k_max_export_pixels = 48e6;
inline constexpr int k_max_export_side = 16384;
#else
inline constexpr double k_max_export_pixels = 1e9;
inline constexpr int k_max_export_side = 32768;
#endif
inline constexpr int k_max_export_supersample = 4;

struct ImageExportOptions {
    int width = 8000, height = 6000; // Jan's SCREENSHOT_WIDTH, SCREENSHOT_HEIGHT
    int supersample = 2;             // per axis (Jan: 2 with his anti-aliasing on)
    Framing framing = Framing::fit;
    ExportQuality quality; // none set: the view's own
};

// Why `options` cannot be exported, or empty.
std::string export_limits(const ImageExportOptions& options);

class ImageExport {
public:
    ImageExport();
    ~ImageExport();
    ImageExport(const ImageExport&) = delete;
    ImageExport& operator=(const ImageExport&) = delete;

    // Exports `view`, as the window shows it at window_width x window_height pixels, to
    // `file`, cancelling a running export first.
    void start(const ViewState& view, int window_width, int window_height,
               const ImageExportOptions& options, std::filesystem::path file);
    void cancel();
    // Once per frame, with the GL context current: works on for slice_ms, more while the
    // view itself takes long to draw (as the mesh export does). Returns whether the export
    // ended (saved or failed) in it.
    bool update(Renderer& renderer);
    // Drops a running export; call while the GL context is still there.
    void shutdown();

    bool busy() const { return job_ != nullptr; }
    bool failed() const { return failed_; }
    double progress() const; // 0 to 1, while busy
    std::string_view stage() const;
    const std::string& status() const { return status_; } // the last result or error
    // While a deep view's export waits for its reference orbit: the state to compute it for
    // (the viewer's reference job does). Null otherwise.
    const ViewState* wants_reference() const;

private:
    struct Job;
    void fail(const std::string& message);
    void finish(Job& job);

    std::unique_ptr<Job> job_;
    std::string status_;
    bool failed_ = false;
};

} // namespace mj

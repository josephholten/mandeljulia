#pragma once

// The overlay's "export image" section (quick tab): size, supersampling, framing and quality
// overrides of the image export (app/image_export.hpp), its progress and its cancel button.
// The export_image action (Shift+F12) shows the section, or starts the export when it is
// already in view.

#include "app/image_export.hpp"
#include "core/state.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace mj {

struct ImageExportInfo {
    int window_width = 0, window_height = 0; // in pixels
    bool busy = false, failed = false;
    double progress = 0.0; // while busy
    std::string stage;     // while busy
    std::string status;    // the last result or error
};

struct ImageExportRequest {
    std::optional<ImageExportOptions> start;
    bool cancel = false;
};

void section_export_image(const ViewState& state, const ImageExportInfo& info,
                          ImageExportRequest& request);

// The quality overrides of an export (image or video): whether each is on, and its value.
struct QualityOverrides {
    bool iterations = false, max_steps = false, step = false, shadow_steps = false;
    ExportQuality values = ExportQuality::jan();
};
// A "quality" tree node editing them, the values of `state` shown greyed where off. Returns
// the overrides that apply to `state` (the march's only in 3D).
ExportQuality edit_quality(const ViewState& state, QualityOverrides& overrides);
// The export_image action: on the next frame the section opens, or, if it was shown in the
// last frame, the export starts. Whether the quick tab must be selected for that.
void export_image_key();
bool export_image_wants_tab();

// The console's export command: `[WxH] [ssN] [fit|fill] [jan]`, starting from the section's
// settings, or `cancel`. Returns an error, or empty.
std::string export_image_command(std::string_view arguments, ImageExportRequest& request);

} // namespace mj

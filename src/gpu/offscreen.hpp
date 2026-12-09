#pragma once

// Rendering into textures instead of the window: screenshots (F12), mjrender, render tests.
// Needs a current GL context; the default framebuffer is bound again afterwards.

#include "core/image.hpp"
#include "gpu/renderer.hpp"

#include <vector>

namespace mj {

// `state` at width x height, with supersample^2 samples per pixel averaged in linear light.
Result<Image> render_image(Renderer& renderer, const ViewState& state, int width, int height,
                           int supersample);

// A RenderOutput::values renderer's output, 4 floats per pixel, rows top to bottom.
Result<std::vector<float>> render_values(Renderer& renderer, const ViewState& state, int width,
                                         int height);

} // namespace mj

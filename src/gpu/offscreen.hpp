#pragma once

// Rendering into textures instead of the window: screenshots (F12), mjrender, render tests.
// Needs a current GL context; the default framebuffer is bound again afterwards.

#include "core/image.hpp"
#include "gpu/renderer.hpp"

#include <vector>

namespace mj {

// Give `renderer` a reference orbit that fits `state` exactly if the state is drawn by
// perturbation, computing it here if needed. Returns the seconds that took (0 if nothing was
// computed). The functions below call it.
double prepare_reference(Renderer& renderer, const ViewState& state);

// `state` at width x height, with supersample^2 samples per pixel averaged in linear light.
Result<Image> render_image(Renderer& renderer, const ViewState& state, int width, int height,
                           int supersample);

// GPU time of each of `frames` draws of `state` at width x height (one sample per pixel),
// in milliseconds, measured with GL_TIME_ELAPSED queries after `warmup` untimed draws.
// `preview`: as the viewer draws a moving view (Renderer::DrawOptions::preview).
Result<std::vector<double>> time_frames(Renderer& renderer, const ViewState& state, int width,
                                        int height, int frames, int warmup = 2,
                                        bool preview = false);

// A RenderOutput::values renderer's output, 4 floats per pixel, rows top to bottom.
Result<std::vector<float>> render_values(Renderer& renderer, const ViewState& state, int width,
                                         int height);

// Adaptive iterations (core/iterations.hpp): probes `state` at width x height with
// probe_iterations(state.max_iterations) on a RenderOutput::values renderer and returns the
// count to draw it with. A view drawn by perturbation needs a reference at least as long as
// the probe; one is computed here if the renderer's is not.
Result<int> probe_and_adapt(Renderer& values, const ViewState& state, int width, int height);

} // namespace mj

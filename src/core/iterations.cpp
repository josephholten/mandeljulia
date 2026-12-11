#include "core/iterations.hpp"

#include <algorithm>
#include <cmath>

namespace mj {

bool adapts_iterations(const ViewState& state) {
    return state.iterations_mode == IterationMode::adaptive && state.slice_dim == 2 &&
           state.formula == Formula::complex_pair && state.power == 2;
}

int probe_iterations(int iterations) {
    const long long limit = static_cast<long long>(k_adaptive_probe_factor) * iterations;
    return static_cast<int>(std::clamp<long long>(limit, 1000, k_adaptive_max));
}

int round_up_count(double count) {
    if (!(count > 10.0)) return static_cast<int>(std::ceil(std::max(count, 1.0)));
    const double unit = std::pow(10.0, std::floor(std::log10(count)) - 1.0);
    return static_cast<int>(std::ceil(count / unit - 1e-9) * unit);
}

int adapted_iterations(int current, const IterationProbe& probe) {
    if (probe.pixels <= 0) return current;
    std::vector<int> escapes = probe.escapes;
    std::ranges::sort(escapes);
    const auto allowed = static_cast<size_t>(k_adaptive_share * probe.pixels);
    // Next to nothing escapes up to the probe's limit (deep inside a minibrot, say): no
    // telling how far its boundary needs, so the count stays.
    if (escapes.size() <= allowed) return current;
    // Too many still escaping in the upper half: the probe did not see far enough.
    const auto late =
        static_cast<size_t>(escapes.end() - std::ranges::upper_bound(escapes, probe.limit / 2));
    if (late > allowed && probe.limit < k_adaptive_max)
        return std::clamp(std::max(current, probe.limit), k_adaptive_min, k_adaptive_max);
    const int needed = escapes.size() > allowed ? escapes[escapes.size() - 1 - allowed] + 1 : 0;
    const int target =
        std::clamp(round_up_count(k_adaptive_margin * needed), k_adaptive_min, k_adaptive_max);
    if (target > current || 2 * target < current) return target;
    return current;
}

} // namespace mj

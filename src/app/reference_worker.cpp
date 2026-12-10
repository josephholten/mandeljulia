// The web build's MPFR reference orbits (Emscripten only): compute_reference with MPFR, in a
// small module of its own (mj_reference.js/.wasm) that the page runs in a Web Worker and loads
// only once a view needs more than double-double. web/reference_worker.js is its message loop;
// app/reference_job.cpp is the other end. Keeping GMP and MPFR out of the page's module keeps
// the first load small, and the worker keeps the page responsive while an orbit is computed.

#include "core/perturbation.hpp"

#include <emscripten.h>
#include <optional>
#include <string_view>

namespace {

mj::ReferenceOrbit last; // the orbit mj_reference_compute returned, kept until the next one

} // namespace

extern "C" {

// The reference orbits from `point` ("z0re z0im cre cim", decimals separated by spaces) for a
// view at `scale`. Returns [length, primary_length, critical_offset, critical_length, bits,
// seconds] and mj_reference_orbit() the points, both valid until the next call; null if the
// point does not parse.
EMSCRIPTEN_KEEPALIVE const double* mj_reference_compute(const char* point, double scale,
                                                        int max_iterations, double bailout) {
    static double info[6];
    mj::Point4 p;
    std::string_view rest(point);
    for (mj::Decimal& x : p) {
        const size_t end = rest.find(' ');
        const std::optional<mj::Decimal> value = mj::Decimal::parse(rest.substr(0, end));
        if (!value) return nullptr;
        x = *value;
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
    }
    last = mj::compute_reference(p, scale, max_iterations, bailout);
    info[0] = last.length();
    info[1] = last.primary_length;
    info[2] = last.critical_offset;
    info[3] = last.critical_length;
    info[4] = last.bits;
    info[5] = last.seconds;
    return info;
}

EMSCRIPTEN_KEEPALIVE const double* mj_reference_orbit() {
    return last.orbit.data();
}

} // extern "C"

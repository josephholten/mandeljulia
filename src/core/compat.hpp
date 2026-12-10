#pragma once

// std::format and std::expected where the standard library has them, {fmt} and tl::expected
// where it does not (libstdc++ has std::format since GCC 13, std::expected since GCC 12).
// cmake/Dependencies.cmake tries both and defines MJ_FMT or MJ_TL_EXPECTED for a fallback;
// MJ_FORCE_FALLBACKS=ON takes them on any compiler.
//
// Call sites spell these mj::format, mj::expected, ... and always qualified: an unqualified
// format(...) with std:: arguments would also find std::format by argument-dependent lookup.

#ifdef MJ_FMT
#include <fmt/format.h>
#else
#include <format>
#endif

#ifdef MJ_TL_EXPECTED
#include <tl/expected.hpp>
#else
#include <expected>
#endif

namespace mj {

#ifdef MJ_FMT
using fmt::format;
using fmt::make_format_args;
using fmt::vformat;
#else
using std::format;
using std::make_format_args;
using std::vformat;
#endif

#ifdef MJ_TL_EXPECTED
using tl::expected;
using tl::unexpected;
#else
using std::expected;
using std::unexpected;
#endif

} // namespace mj

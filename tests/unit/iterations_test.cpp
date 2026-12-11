#include "core/iterations.hpp"

#include <doctest/doctest.h>

using namespace mj;

namespace {

// A probe of 10000 pixels with the given escape counts (the rest bounded).
IterationProbe probe(int limit, std::vector<int> escapes) {
    return {limit, 10000, std::move(escapes)};
}

} // namespace

TEST_CASE("adaptive iterations: which views, and the probe's limit") {
    ViewState s;
    CHECK_FALSE(adapts_iterations(s)); // fixed, Jan's
    s.iterations_mode = IterationMode::adaptive;
    CHECK(adapts_iterations(s));
    s.slice_dim = 3;
    CHECK_FALSE(adapts_iterations(s)); // the iterations define the 3D shape
    s.slice_dim = 2;
    s.formula = Formula::surface;
    CHECK_FALSE(adapts_iterations(s));
    s.formula = Formula::complex_pair; // z^2 + c only: the probe's share is measured on it
    s.power = 3;
    CHECK_FALSE(adapts_iterations(s));
    s.power = 2;
    s.formula = Formula::burning_ship;
    CHECK_FALSE(adapts_iterations(s));

    CHECK(probe_iterations(100) == 1000);
    CHECK(probe_iterations(2000) == 8000);
    CHECK(probe_iterations(900'000) == k_adaptive_max);

    CHECK(round_up_count(3.2) == 4);
    CHECK(round_up_count(437.0) == 440);
    CHECK(round_up_count(440.0) == 440);
    CHECK(round_up_count(14437.0) == 15000);
}

TEST_CASE("adaptive iterations: the count follows the escape counts") {
    // 10000 pixels, k_adaptive_share of them (10) may still escape beyond the count.
    REQUIRE(k_adaptive_share * 10000 == doctest::Approx(10.0));
    std::vector<int> escapes(5000, 50);                      // most escape early
    for (int i = 0; i < 30; ++i) escapes.push_back(300 + i); // a tail to 329
    // All but 10 escape below 320, times the margin: 400 (rounded up to two digits).
    CHECK(adapted_iterations(500, probe(2000, escapes)) == 500); // 400: not below half of 500
    CHECK(adapted_iterations(700, probe(2800, escapes)) == 700);
    CHECK(adapted_iterations(1000, probe(4000, escapes)) == 400); // more than twice: drops
    CHECK(adapted_iterations(200, probe(1000, escapes)) == 400);  // too few: rises
    // Nothing escapes late: the floor.
    CHECK(adapted_iterations(5000, probe(20000, std::vector<int>(100, 20))) == k_adaptive_min);
    // Nothing to go by (everything inside up to the probe's limit, as deep in a minibrot,
    // where the boundary may need far more): stays, rather than dropping to the floor.
    CHECK(adapted_iterations(500, probe(2000, {})) == 500);
    CHECK(adapted_iterations(500, probe(2000, std::vector<int>(10, 20))) == 500);
    CHECK(adapted_iterations(500, IterationProbe{}) == 500);
}

TEST_CASE("adaptive iterations: a probe that sees too little looks further") {
    // More than 10 pixels escape in the probe's upper half (1000..2000]: the needed count is
    // unknown, so the count goes up to the probe's limit, and the next probe looks 4x further.
    std::vector<int> escapes(5000, 50);
    for (int i = 0; i < 40; ++i) escapes.push_back(1500 + i);
    CHECK(adapted_iterations(500, probe(2000, escapes)) == 2000);
    // The next probe (8000) sees the tail end at 1539: 1.25 * 1530 -> 2000, kept.
    CHECK(adapted_iterations(2000, probe(8000, escapes)) == 2000);
    // At the cap the probe cannot look further.
    CHECK(adapted_iterations(k_adaptive_max / 4,
                             probe(k_adaptive_max, std::vector<int>(100, k_adaptive_max - 1))) ==
          k_adaptive_max);
}

TEST_CASE("adaptive iterations: a state field, fixed by default") {
    ViewState s;
    CHECK(s.iterations_mode == IterationMode::fixed);
    REQUIRE(apply_setting(s, "iterations_mode=adaptive"));
    CHECK(s.iterations_mode == IterationMode::adaptive);
    CHECK_FALSE(apply_setting(s, "iterations_mode=sometimes"));
}

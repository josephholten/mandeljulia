#include "core/embedded.hpp"
#include "core/image.hpp"
#include "core/looks.hpp"
#include "core/view_store.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>

using namespace mj;

namespace {

// A view with something set in every part: the slice and frame, and a look.
ViewState moved_view() {
    ViewState state;
    state.slice_dim = 3;
    state.frame.origin = {0.1, -0.2, 0.3, -0.4};
    state.frame.axes = rotate_local(state.frame.axes, 0, 2, 0.5);
    state.frame.scale = 0.75;
    state.max_iterations = 321;
    state.material.ior = 2.0;
    state.camera.exposure = 0.5;
    return state;
}

} // namespace

TEST_CASE("a partial apply changes what it names and keeps the rest") {
    const ViewState before = moved_view();
    ViewState state = before;
    REQUIRE(apply_state_part(state, R"({"material": {"mode": "glass", "roughness": 0.4}})",
                             StatePart::all));
    CHECK(state.material.mode == MaterialMode::glass);
    CHECK(state.material.roughness == 0.4);
    CHECK(state.material.ior == 2.0); // same object, not named
    CHECK(state.frame == before.frame);
    CHECK(state.slice_dim == 3);
    CHECK(state.max_iterations == 321);
    CHECK(state.camera.exposure == 0.5);

    // An error applies nothing.
    ViewState unchanged = before;
    CHECK(!apply_state_part(unchanged, R"({"material": {"mode": "gold"}, "iterations": 5})",
                            StatePart::all));
    CHECK(unchanged == before);
}

TEST_CASE("a state splits into its view and its look") {
    const ViewState here = moved_view();
    ViewState there;
    there.slice_dim = 2;
    there.frame.origin = {1.0, 2.0, 3.0, 4.0};
    there.frame.scale = 0.01;
    there.max_iterations = 4000;
    there.surface.palette = SurfacePalette::fire;
    const std::string json = to_json(there);

    ViewState go_to = here; // the view only: where `there` was, looking as `here`
    REQUIRE(apply_state_part(go_to, json, StatePart::view));
    CHECK(go_to.frame == there.frame);
    CHECK(go_to.slice_dim == 2);
    CHECK(go_to.max_iterations == 321);
    CHECK(go_to.material.ior == 2.0);
    CHECK(go_to.surface.palette == SurfacePalette::classic);

    ViewState look = here; // the rest: `there`'s look, from here
    REQUIRE(apply_state_part(look, json, StatePart::look));
    CHECK(look.frame == here.frame);
    CHECK(look.slice_dim == 3);
    CHECK(look.max_iterations == 4000);
    CHECK(look.surface.palette == SurfacePalette::fire);
    CHECK(look.material.ior == ViewState{}.material.ior);

    ViewState all = here;
    REQUIRE(apply_state_part(all, json, StatePart::all));
    CHECK(all == there);
}

TEST_CASE("a look is an object without a frame") {
    CHECK(is_look(R"({"material": {"mode": "mirror"}})"));
    CHECK(is_look("{}"));
    CHECK(!is_look(R"({"frame": {"scale": 2}})"));
    CHECK(!is_look(to_json(ViewState{})));
    CHECK(!is_look("[1, 2]"));
    CHECK(!is_look("not json"));
}

TEST_CASE("every built-in look applies, and is only a look") {
    const auto looks = embedded_looks();
    CHECK(looks.size() == 6); // Jan's material presets
    for (const EmbeddedFile& look : looks) {
        CAPTURE(look.name);
        CHECK(is_look(look.data));
        CHECK(look_json(look.name) == look.data);
        const ViewState before = moved_view();
        ViewState state = before;
        REQUIRE(apply_state_part(state, look.data, StatePart::all));
        CHECK(state.material.mode != MaterialMode::standard);
        CHECK(state.material != before.material);
        CHECK(state.frame == before.frame);
        CHECK(state.slice_dim == before.slice_dim);
        CHECK(state.max_iterations == before.max_iterations);
        CHECK(state.material.ior == before.material.ior); // Jan's presets leave it
    }
    ViewState gold;
    REQUIRE(apply_state_part(gold, *look_json("gold"), StatePart::all));
    CHECK(gold.material.mode == MaterialMode::metallic);
    CHECK(gold.material.reflection == 1.85);
    CHECK(gold.surface.mono_color == Color{1.0, 0.62, 0.16});
    CHECK(gold.raymarch.detail_scale == 0.65);
    CHECK(!look_json("platinum"));
    CHECK(look_title("brushed_metal") == "Brushed metal");
    CHECK(look_title("gold") == "Gold");
}

TEST_CASE("names of saved views") {
    CHECK(!view_name_problem("seahorse valley 2"));
    CHECK(!view_name_problem("Mandelbrot (c) – zoomed"));
    CHECK(view_name_problem(""));
    CHECK(view_name_problem(" lead"));
    CHECK(view_name_problem("trail "));
    CHECK(view_name_problem(".hidden"));
    CHECK(view_name_problem("a/b"));
    CHECK(view_name_problem("a\\b"));
    CHECK(view_name_problem("what?"));
    CHECK(view_name_problem("tab\there"));
    CHECK(same_view_name("Gold", "gOLD"));
    CHECK(!same_view_name("Gold", "Golden"));
}

namespace {

// Saving, listing, reading, renaming and removing, the same for every store.
void check_store(ViewStore& store) {
    CHECK(store.names().empty());
    const ViewState a = moved_view();
    ViewState b;
    b.max_iterations = 999;
    REQUIRE(store.write("seahorse", a));
    REQUIRE(store.write("Basilica", b));
    REQUIRE(store.write("apple", ViewState{}));
    CHECK(store.names() == std::vector<std::string>{"apple", "Basilica", "seahorse"});
    CHECK(!store.write("bad/name", a));

    // A saved view is a full state: it loads onto the defaults as it was.
    const auto text = store.read("seahorse");
    REQUIRE(text);
    ViewState loaded;
    REQUIRE(apply_json(loaded, *text));
    CHECK(loaded == a);
    CHECK(store.read("SEAHORSE")); // regardless of case
    CHECK(!store.read("nothing"));

    // The same name in another case replaces it.
    REQUIRE(store.write("BASILICA", a));
    CHECK(store.names() == std::vector<std::string>{"apple", "BASILICA", "seahorse"});
    ViewState replaced;
    REQUIRE(apply_json(replaced, *store.read("basilica")));
    CHECK(replaced == a);
    CHECK(store.find("basilica") == "BASILICA");

    REQUIRE(store.rename("apple", "pear"));
    CHECK(!store.rename("pear", "seahorse")); // taken
    CHECK(!store.rename("nothing", "x"));
    REQUIRE(store.rename("pear", "Pear")); // only the case
    CHECK(store.names() == std::vector<std::string>{"BASILICA", "Pear", "seahorse"});

    REQUIRE(store.remove("pear"));
    CHECK(!store.remove("pear"));
    CHECK(store.names() == std::vector<std::string>{"BASILICA", "seahorse"});
}

} // namespace

TEST_CASE("saved views in a directory are state files") {
    const auto dir = std::filesystem::temp_directory_path() / "mj_view_store_test";
    std::filesystem::remove_all(dir);
    DirectoryViewStore store(dir / "views");
    CHECK(store.names().empty()); // no directory yet
    check_store(store);
    // Each one an ordinary state file, which the tools open by name.
    CHECK(std::filesystem::exists(dir / "views" / "seahorse.json"));
    const auto loaded = load_view(dir / "views" / "seahorse.json");
    REQUIRE(loaded);
    CHECK(*loaded == moved_view());
    // Other files are not views.
    std::ofstream(dir / "views" / "notes.txt") << "x";
    std::filesystem::create_directory(dir / "views" / "sub.json");
    CHECK(store.names() == std::vector<std::string>{"BASILICA", "seahorse"});
    CHECK(views_directory(dir / "settings.json") == dir / "views");
    std::filesystem::remove_all(dir);
}

TEST_CASE("saved views as one JSON object (the web's localStorage)") {
    std::string stored;
    int stores = 0;
    TextViewStore store(
        "",
        [&](const std::string& text) {
            stored = text;
            ++stores;
            return true;
        },
        "browser storage");
    CHECK(store.error.empty());
    check_store(store);
    CHECK(stores == 7); // every change
    CHECK(stored == store.text());

    // What was stored comes back.
    TextViewStore again(stored, [](const std::string&) { return true; }, "browser storage");
    CHECK(again.error.empty());
    CHECK(again.names() == store.names());
    ViewState loaded;
    REQUIRE(apply_json(loaded, *again.read("seahorse")));
    CHECK(loaded == moved_view());

    // Broken text is reported, and replaced by the next save.
    TextViewStore broken("[1, 2", [](const std::string&) { return true; }, "browser storage");
    CHECK(!broken.error.empty());
    CHECK(broken.names().empty());
    REQUIRE(broken.write("one", ViewState{}));
    CHECK(broken.error.empty());

    // Storage refused (private mode): an error, the view kept for now.
    TextViewStore refused("", [](const std::string&) { return false; }, "browser storage");
    CHECK(!refused.write("one", ViewState{}));
    CHECK(refused.names() == std::vector<std::string>{"one"});
}

TEST_CASE("a look from a file or a PNG") {
    const auto dir = std::filesystem::temp_directory_path() / "mj_looks_test";
    std::filesystem::create_directories(dir);
    ViewState there = moved_view();
    there.surface.palette = SurfacePalette::ocean;
    REQUIRE(save_state_file(dir / "there.json", there));
    Image image{1, 1, {0, 0, 0, 255}};
    REQUIRE(write_png(dir / "there.png", image, to_json(there)));
    for (const char* file : {"there.json", "there.png"}) {
        CAPTURE(file);
        const auto text = read_state_text(dir / file);
        REQUIRE(text);
        ViewState state;
        REQUIRE(apply_state_part(state, *text, StatePart::look));
        CHECK(state.surface.palette == SurfacePalette::ocean);
        CHECK(state.frame == ViewState{}.frame);
    }
    CHECK(!read_state_text(dir / "missing.json"));
    std::filesystem::remove_all(dir);
}

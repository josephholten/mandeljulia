#include "app/module_loader.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>

using namespace mj;

namespace {

namespace fs = std::filesystem;

int value_of(const ModuleLoader::Module& module) {
    return reinterpret_cast<int (*)()>(module.entry)();
}

// What the build does: a new file in place of the old one, newer than it.
void build(const fs::path& from, const fs::path& to) {
    const auto before = fs::exists(to) ? fs::last_write_time(to) : fs::file_time_type::min();
    fs::copy_file(from, to, fs::copy_options::overwrite_existing);
    fs::last_write_time(to, std::max(fs::last_write_time(to), before + std::chrono::seconds(1)));
}

std::size_t entries(const fs::path& directory) {
    std::size_t n = 0;
    for ([[maybe_unused]] const auto& entry : fs::directory_iterator(directory)) ++n;
    return n;
}

// The test modules sit in the build tree; windows-smoke runs the tests elsewhere, without them
// (the Wine run in windows-mingw covers the Windows loader).
bool have_test_modules() {
    if (fs::exists(MJ_TEST_MODULE_1) && fs::exists(MJ_TEST_MODULE_2)) return true;
    MESSAGE("test modules not found (run outside the build tree): skipped");
    return false;
}

} // namespace

TEST_CASE("module loader: loads copies, sees a new build once it settles, cleans up") {
    if (!have_test_modules()) return;
    const fs::path out = MJ_MODULE_TEST_OUT;
    fs::remove_all(out);
    fs::create_directories(out);
    const fs::path file = out / fs::path(MJ_TEST_MODULE_1).filename();
    const fs::path copies = out / "hot";
    build(MJ_TEST_MODULE_1, file);
    // A copy left by a process that no longer runs is removed.
    fs::create_directories(copies / "999999999-1");
    {
        ModuleLoader loader(file, copies, "mj_test_value");
        CHECK(!fs::exists(copies / "999999999-1"));
        auto first = loader.load();
        REQUIRE(first);
        CHECK(value_of(*first) == 1);
        CHECK(first->copy.parent_path() == copies);
        CHECK(!loader.changed(10.0)); // the build that is loaded

        build(MJ_TEST_MODULE_2, file);
        CHECK(!loader.changed(10.1)); // polled every 0.25 s
        CHECK(!loader.changed(10.3)); // changed: waits for it to settle
        CHECK(!loader.changed(10.6)); // 0.3 s
        CHECK(loader.changed(10.85)); // 0.55 s
        auto second = loader.load();
        REQUIRE(second);
        // Both loaded, each with its own code and statics: the same file name in another
        // directory, and no GNU unique symbol that binds the second's static to the first's.
        CHECK(value_of(*second) == 2);
        CHECK(value_of(*first) == 1);
        CHECK(second->copy != first->copy);
        CHECK(!loader.changed(11.2));

        ModuleLoader::unload(*first);
        loader.remove(*first);
        CHECK(!fs::exists(first->copy));
        CHECK(fs::exists(file)); // never touched but by the "build"

        // A broken build is reported once, and tried again only when it changes.
        fs::resize_file(file, 100);
        fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(2));
        CHECK(!loader.changed(12.0));
        CHECK(loader.changed(12.5));
        auto broken = loader.load();
        CHECK(!broken);
        CHECK(!broken.error().empty());
        CHECK(!loader.changed(13.0));
        CHECK(!loader.changed(14.0));
        CHECK(entries(copies) == 1); // the failed copy is gone
        ModuleLoader::unload(*second);
    }
    CHECK(entries(copies) == 0); // the loader's own copies go with it

    ModuleLoader loader(out / "missing", copies, "mj_test_value");
    CHECK(!loader.load());
    CHECK(!loader.changed(20.0));
}

TEST_CASE("module loader: a module without the entry does not load") {
    if (!have_test_modules()) return;
    const fs::path out = fs::path(MJ_MODULE_TEST_OUT) / "no_entry";
    fs::remove_all(out);
    fs::create_directories(out);
    const fs::path file = out / fs::path(MJ_TEST_MODULE_1).filename();
    build(MJ_TEST_MODULE_1, file);
    ModuleLoader loader(file, out / "hot", "mj_hot_reload_module");
    auto module = loader.load();
    REQUIRE(!module);
    CHECK(module.error().find("mj_hot_reload_module") != std::string::npos);
}

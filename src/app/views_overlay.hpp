#pragma once

// The overlay's looks and saved views (core/looks.hpp, core/view_store.hpp):
//   draw_look_menu       below the examples menu: a built-in look (Jan's material presets) or
//                        one from a file, applied onto the view shown
//   section_saved_views  in the quick tab: save the view under a name; go to a saved one (its
//                        slice and frame only, the look stays), apply its look (everything
//                        else, the view stays) or load all of it; rename and delete. Natively
//                        also "save to file" through the save dialog (the web downloads with
//                        Ctrl+S instead).
// What is chosen goes back as a ViewsRequest; main.cpp applies it, and the edits it makes are
// unsaved edits of the state like any other.

#include <string>
#include <vector>

namespace mj {

struct ViewsInfo {
    std::vector<std::string> names; // the saved views
    std::string location;           // where they are kept; empty: nowhere (no home directory)
    std::string error;              // the store's, or the last request's
};

struct ViewsRequest {
    enum class Kind {
        none,
        look,       // the built-in look `name`
        look_file,  // a look from a file: the open dialog or the browser's file chooser
        save,       // the view as `name`, replacing one of that name
        go_to,      // the slice and frame of `name`
        apply_look, // everything else of `name`
        load,       // all of `name`
        rename,     // `name` to `new_name`
        remove,     // `name`
        save_file,  // the view to a file: the save dialog
    };
    Kind kind = Kind::none;
    std::string name;
    std::string new_name;
};

void draw_look_menu(ViewsRequest& request);
void section_saved_views(const ViewsInfo& info, ViewsRequest& request);

} // namespace mj

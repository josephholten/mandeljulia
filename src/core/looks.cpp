#include "core/looks.hpp"

#include "core/compat.hpp"
#include "core/embedded.hpp"
#include "core/image.hpp"

#include <yyjson.h>

#include <fstream>
#include <memory>
#include <sstream>

namespace mj {

Result<void> apply_state_part(ViewState& state, std::string_view json, StatePart part) {
    ViewState next = state; // the base is the view shown, not the defaults
    if (auto applied = apply_json(next, json); !applied) return applied;
    take_part(state, next, part);
    return {};
}

void take_part(ViewState& state, const ViewState& from, StatePart part) {
    switch (part) {
    case StatePart::all:
        state = from;
        break;
    case StatePart::view:
        state.slice_dim = from.slice_dim;
        state.frame = from.frame;
        break;
    case StatePart::look: {
        const int slice_dim = state.slice_dim;
        const Frame frame = state.frame;
        state = from;
        state.slice_dim = slice_dim;
        state.frame = frame;
        break;
    }
    }
}

bool is_look(std::string_view json) {
    const std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(json.data(), json.size(), 0), yyjson_doc_free);
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    return yyjson_is_obj(root) && !yyjson_obj_get(root, "frame");
}

std::optional<std::string_view> look_json(std::string_view name) {
    for (const EmbeddedFile& look : embedded_looks())
        if (look.name == name) return look.data;
    return std::nullopt;
}

std::string look_title(std::string_view name) {
    std::string title(name);
    for (char& c : title)
        if (c == '_') c = ' ';
    if (!title.empty() && title[0] >= 'a' && title[0] <= 'z')
        title[0] = static_cast<char>(title[0] - 'a' + 'A');
    return title;
}

Result<std::string> read_state_text(const std::filesystem::path& file) {
    if (file.extension() == ".png") return read_png_state(file);
    std::ifstream in(file, std::ios::binary);
    if (!in) return mj::unexpected(Error{mj::format("{}: cannot open", file.string())});
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace mj

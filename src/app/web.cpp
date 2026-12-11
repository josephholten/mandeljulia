#include "app/web.hpp"

#include <cstdlib>
#include <emscripten.h>
#include <memory>

namespace mj::web {
namespace {

// clang-format off
EM_JS(char*, js_query_parameter, (const char* name), {
    const value = new URLSearchParams(location.search).get(UTF8ToString(name));
    return value === null ? 0 : stringToNewUTF8(value);
});

EM_JS(char*, js_hash, (), {
    if (location.hash.length < 2) return 0;
    try { return stringToNewUTF8(decodeURIComponent(location.hash.slice(1))); }
    catch (e) { return 0; }
});

EM_JS(void, js_set_link, (const char* json, const char* default_json), {
    // Keep only what differs from the defaults (arrays compare whole); a link stays short.
    const diff = (a, b) => {
        if (typeof a !== 'object' || a === null || Array.isArray(a)) {
            return JSON.stringify(a) === JSON.stringify(b) ? undefined : a;
        }
        const out = {};
        for (const key of Object.keys(a)) {
            const d = diff(a[key], b === undefined || b === null ? undefined : b[key]);
            if (d !== undefined) out[key] = d;
        }
        return Object.keys(out).length ? out : undefined;
    };
    const state = JSON.parse(UTF8ToString(json));
    const changed = diff(state, JSON.parse(UTF8ToString(default_json))) || {};
    changed.schema = state.schema;
    history.replaceState(null, "", "#" + encodeURIComponent(JSON.stringify(changed)));
    if (navigator.clipboard) navigator.clipboard.writeText(location.href).catch(() => {});
});

EM_JS(void, js_download, (const char* path, const char* name, const char* mime), {
    const data = FS.readFile(UTF8ToString(path));
    const url = URL.createObjectURL(new Blob([data], {type: UTF8ToString(mime)}));
    const a = document.createElement('a');
    a.href = url;
    a.download = UTF8ToString(name);
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
});
EM_JS(char*, js_gpu_name, (), {
    const info = GLctx.getExtension('WEBGL_debug_renderer_info');
    return stringToNewUTF8(String(info ? GLctx.getParameter(info.UNMASKED_RENDERER_WEBGL)
                                       : GLctx.getParameter(GLctx.RENDERER)));
});
// The chooser needs the page's user activation, which a key or click a few frames earlier
// still provides. The file is read asynchronously and waits in Module[slot] (mjOpened, mjLook).
EM_JS(void, js_choose_file, (const char* slot_name), {
    const slot = UTF8ToString(slot_name);
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = '.json,.png';
    input.onchange = async () => {
        const file = input.files[0];
        if (!file) return;
        FS.mkdirTree('/opened');
        const path = '/opened/' + file.name;
        FS.writeFile(path, new Uint8Array(await file.arrayBuffer()));
        Module[slot] = path;
    };
    input.click();
});

EM_JS(char*, js_opened_file, (const char* slot_name), {
    const slot = UTF8ToString(slot_name);
    const path = Module[slot];
    Module[slot] = null;
    return path ? stringToNewUTF8(path) : 0;
});

// localStorage throws where storage is disabled (some private modes, sandboxed frames).
EM_JS(char*, js_load_item, (const char* key), {
    try {
        const text = localStorage.getItem(UTF8ToString(key));
        return text === null ? 0 : stringToNewUTF8(text);
    } catch (e) { return 0; }
});

EM_JS(int, js_store_item, (const char* key, const char* json), {
    try { localStorage.setItem(UTF8ToString(key), UTF8ToString(json)); return 1; }
    catch (e) { return 0; }
});

EM_JS(int, js_pointer_locked, (), {
    return document.pointerLockElement ? 1 : 0;
});
// clang-format on

std::string take(char* text) {
    std::unique_ptr<char, decltype(&std::free)> owned(text, &std::free);
    return text ? std::string(text) : std::string();
}

} // namespace

std::string query_parameter(const char* name) {
    return take(js_query_parameter(name));
}

std::string state_from_link() {
    return take(js_hash());
}

void set_link(const std::string& json, const std::string& default_json) {
    js_set_link(json.c_str(), default_json.c_str());
}

std::string gpu_name() {
    return take(js_gpu_name());
}

void download(const std::filesystem::path& file, const char* mime_type) {
    js_download(file.string().c_str(), file.filename().string().c_str(), mime_type);
}

void choose_file() {
    js_choose_file("mjOpened");
}

std::filesystem::path opened_file() {
    return take(js_opened_file("mjOpened"));
}

void choose_look_file() {
    js_choose_file("mjLook");
}

std::filesystem::path look_file() {
    return take(js_opened_file("mjLook"));
}

std::string load_settings() {
    return take(js_load_item("mj.settings"));
}

bool store_settings(const std::string& json) {
    return js_store_item("mj.settings", json.c_str()) != 0;
}

std::string load_views() {
    return take(js_load_item("mj.views"));
}

bool store_views(const std::string& json) {
    return js_store_item("mj.views", json.c_str()) != 0;
}

bool pointer_locked() {
    return js_pointer_locked() != 0;
}

} // namespace mj::web

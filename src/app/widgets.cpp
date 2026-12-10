#include "app/widgets.hpp"

namespace mj {

bool slider(const char* label, double& value, float min, float max, const char* format,
            ImGuiSliderFlags flags) {
    float x = static_cast<float>(value);
    if (!ImGui::SliderFloat(label, &x, min, max, format, flags)) return false;
    value = x;
    return true;
}

bool input_text(const char* label, std::string& text, ImGuiInputTextFlags flags,
                ImGuiInputTextCallback callback, void* user_data) {
    struct Context {
        std::string* text;
        ImGuiInputTextCallback callback;
        void* user_data;
    } context{&text, callback, user_data};
    constexpr auto forward = [](ImGuiInputTextCallbackData* data) {
        auto& c = *static_cast<Context*>(data->UserData);
        if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
            c.text->resize(static_cast<size_t>(data->BufTextLen));
            data->Buf = c.text->data();
            return 0;
        }
        data->UserData = c.user_data;
        const int result = c.callback ? c.callback(data) : 0;
        data->UserData = &c;
        return result;
    };
    return ImGui::InputText(label, text.data(), text.capacity() + 1,
                            flags | ImGuiInputTextFlags_CallbackResize, forward, &context);
}

} // namespace mj

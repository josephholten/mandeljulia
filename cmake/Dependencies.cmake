# Third-party dependencies, pinned by tag and hash. SDL3 is taken from the system when a
# matching version is installed and fetched otherwise (e.g. on Windows).
include(FetchContent)

FetchContent_Declare(yyjson
    URL https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz
    URL_HASH SHA256=34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae
)
set(YYJSON_BUILD_TESTS OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(yyjson)
if(NOT TARGET yyjson::yyjson)
    add_library(yyjson::yyjson ALIAS yyjson)
endif()

if(MJ_BUILD_TESTS)
    FetchContent_Declare(doctest
        URL https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz
        URL_HASH SHA256=174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331
    )
    FetchContent_MakeAvailable(doctest)
endif()

if(MJ_BUILD_APP)
    FetchContent_Declare(SDL3
        URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.18.tar.gz
        URL_HASH SHA256=c4b08b950bd29d83caae0ab8d884298d27046a9d30700fb42841c50992665c90
        FIND_PACKAGE_ARGS 3.4 CONFIG
    )
    set(SDL_TEST_LIBRARY OFF CACHE INTERNAL "")
    FetchContent_MakeAvailable(SDL3)

    # Dear ImGui has no CMake build of its own.
    FetchContent_Declare(imgui
        URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz
        URL_HASH SHA256=ab054563b427b32d3096a1bd975813d355aaabecfeb537f13cfda9d1dedfe2af
    )
    FetchContent_MakeAvailable(imgui)
    add_library(mj_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    )
    target_include_directories(mj_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
    target_compile_definitions(mj_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    target_link_libraries(mj_imgui PUBLIC SDL3::SDL3)
endif()

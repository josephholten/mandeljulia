# Third-party dependencies. Each is looked for first, so whoever builds decides where it comes
# from:
#   Linux    system packages (pacman -S sdl3 yyjson doctest stb)
#   Windows  vcpkg, from vcpkg.json; the windows preset turns it on (VCPKG_ROOT)
#   macOS    Homebrew (brew install sdl3 ...), or vcpkg with the vcpkg preset
# Whatever is not found is downloaded, pinned by hash. That fallback only exists for small
# CMake-friendly libraries; anything heavier (GMP/MPFR, FFmpeg) must come from a package manager,
# except GMP/MPFR for the web build, which has none (cmake/WebMpfr.cmake builds them).
include(FetchContent)

# Where each dependency came from, printed at the end of configuration.
set(MJ_DEPENDENCY_REPORT "")
macro(mj_report name)
    string(TOLOWER ${name} mj_lower_name)
    if(${mj_lower_name}_SOURCE_DIR)
        list(APPEND MJ_DEPENDENCY_REPORT "${name}: downloaded")
    else()
        list(APPEND MJ_DEPENDENCY_REPORT "${name}: found")
    endif()
endmacro()

FetchContent_Declare(yyjson
    URL https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz
    URL_HASH SHA256=34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae
    # yyjson's installed config has no version file, so a version here would reject it.
    FIND_PACKAGE_ARGS CONFIG
)
set(YYJSON_BUILD_TESTS OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(yyjson)
if(NOT TARGET yyjson::yyjson)
    add_library(yyjson::yyjson ALIAS yyjson)
endif()
mj_report(yyjson)

# stb: header-only, no CMake package. Arch puts the headers in include/stb/, vcpkg in include/.
find_path(MJ_STB_INCLUDE_DIR stb_image_write.h PATH_SUFFIXES stb)
if(NOT MJ_STB_INCLUDE_DIR)
    FetchContent_Declare(stb
        URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
        URL_HASH SHA256=87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
    )
    FetchContent_MakeAvailable(stb)
    set(MJ_STB_INCLUDE_DIR ${stb_SOURCE_DIR})
endif()
add_library(mj_stb INTERFACE)
target_include_directories(mj_stb SYSTEM INTERFACE ${MJ_STB_INCLUDE_DIR})
mj_report(stb)

if(MJ_BUILD_TESTS)
    FetchContent_Declare(doctest
        URL https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz
        URL_HASH SHA256=174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331
        FIND_PACKAGE_ARGS 2.4 CONFIG
    )
    FetchContent_MakeAvailable(doctest)
    mj_report(doctest)
endif()

if(MJ_BUILD_APP OR (MJ_BUILD_TOOLS AND NOT CMAKE_SYSTEM_NAME STREQUAL Linux))
    FetchContent_Declare(SDL3
        URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.18.tar.gz
        URL_HASH SHA256=c4b08b950bd29d83caae0ab8d884298d27046a9d30700fb42841c50992665c90
        FIND_PACKAGE_ARGS 3.4 CONFIG
    )
    set(SDL_TEST_LIBRARY OFF CACHE INTERNAL "")
    FetchContent_MakeAvailable(SDL3)
    mj_report(SDL3)
endif()

if(MJ_BUILD_APP)
    # vcpkg's imgui port, with features sdl3-binding and opengl3-binding, includes the backends.
    find_package(imgui CONFIG QUIET)
    add_library(mj_imgui INTERFACE)
    if(TARGET imgui::imgui)
        target_link_libraries(mj_imgui INTERFACE imgui::imgui)
    else()
        # Dear ImGui has no CMake build of its own.
        FetchContent_Declare(imgui
            URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz
            URL_HASH SHA256=ab054563b427b32d3096a1bd975813d355aaabecfeb537f13cfda9d1dedfe2af
        )
        FetchContent_MakeAvailable(imgui)
        add_library(mj_imgui_build STATIC
            ${imgui_SOURCE_DIR}/imgui.cpp
            ${imgui_SOURCE_DIR}/imgui_draw.cpp
            ${imgui_SOURCE_DIR}/imgui_tables.cpp
            ${imgui_SOURCE_DIR}/imgui_widgets.cpp
            ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
            ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        )
        target_include_directories(mj_imgui_build SYSTEM PUBLIC ${imgui_SOURCE_DIR}
                                                                ${imgui_SOURCE_DIR}/backends)
        target_link_libraries(mj_imgui_build PUBLIC SDL3::SDL3)
        target_link_libraries(mj_imgui INTERFACE mj_imgui_build)
    endif()
    mj_report(imgui)
endif()

# FFmpeg's libraries for mjrender --video. Optional: without them mjrender writes PNG frames
# only. Only LGPL features are requested from vcpkg (no x264/x265),
# so linking them statically keeps mj free to choose its own licence.
set(MJ_FFMPEG AUTO CACHE STRING "Link FFmpeg's libraries for video output: AUTO (if found), ON, OFF")
set_property(CACHE MJ_FFMPEG PROPERTY STRINGS AUTO ON OFF)
if(MJ_BUILD_TOOLS AND NOT MJ_FFMPEG STREQUAL OFF)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(LIBAV QUIET IMPORTED_TARGET libavcodec libavformat libavutil libswscale)
    endif()
    if(TARGET PkgConfig::LIBAV)
        add_library(mj_libav INTERFACE)
        target_link_libraries(mj_libav INTERFACE PkgConfig::LIBAV)
    else()
        find_package(FFMPEG QUIET) # vcpkg's wrapper module
        if(FFMPEG_FOUND)
            add_library(mj_libav INTERFACE)
            target_include_directories(mj_libav SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
            target_link_directories(mj_libav INTERFACE ${FFMPEG_LIBRARY_DIRS})
            target_link_libraries(mj_libav INTERFACE ${FFMPEG_LIBRARIES})
        endif()
    endif()
    if(TARGET mj_libav)
        list(APPEND MJ_DEPENDENCY_REPORT "FFmpeg: found")
    elseif(MJ_FFMPEG STREQUAL ON)
        message(FATAL_ERROR "MJ_FFMPEG=ON but FFmpeg's libraries (libavcodec, libavformat, "
                            "libavutil, libswscale) were not found")
    else()
        list(APPEND MJ_DEPENDENCY_REPORT "FFmpeg: not found (no --video, PNG frames only)")
    endif()
endif()

# MPFR (with GMP) for deep-zoom reference orbits beyond double-double, i.e. views deeper than
# about 1e-23. Optional: without it mj zooms that far and reports deeper views as unsupported.
# Sources: pacman -S mpfr / brew install mpfr / the vcpkg feature `deepzoom` on Windows. The web
# build compiles them from source for its reference worker (AUTO and ON alike).
set(MJ_MPFR AUTO CACHE STRING "Use MPFR for deep zoom beyond 1e-23: AUTO (if found), ON, OFF")
set_property(CACHE MJ_MPFR PROPERTY STRINGS AUTO ON OFF)
if(EMSCRIPTEN AND NOT MJ_MPFR STREQUAL OFF)
    include(${CMAKE_CURRENT_LIST_DIR}/WebMpfr.cmake)
elseif(NOT MJ_MPFR STREQUAL OFF)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(MPFR QUIET IMPORTED_TARGET mpfr)
    endif()
    if(TARGET PkgConfig::MPFR)
        add_library(mj_mpfr INTERFACE)
        target_link_libraries(mj_mpfr INTERFACE PkgConfig::MPFR)
    else()
        # vcpkg on Windows: no pkg-config, but its prefix is searched.
        find_path(MJ_MPFR_INCLUDE_DIR mpfr.h)
        find_library(MJ_MPFR_LIBRARY mpfr)
        find_library(MJ_GMP_LIBRARY gmp)
        if(MJ_MPFR_INCLUDE_DIR AND MJ_MPFR_LIBRARY AND MJ_GMP_LIBRARY)
            add_library(mj_mpfr INTERFACE)
            target_include_directories(mj_mpfr SYSTEM INTERFACE ${MJ_MPFR_INCLUDE_DIR})
            target_link_libraries(mj_mpfr INTERFACE ${MJ_MPFR_LIBRARY} ${MJ_GMP_LIBRARY})
        endif()
    endif()
    if(TARGET mj_mpfr)
        list(APPEND MJ_DEPENDENCY_REPORT "MPFR: found")
    elseif(MJ_MPFR STREQUAL ON)
        message(FATAL_ERROR "MJ_MPFR=ON but MPFR (and GMP) were not found")
    else()
        list(APPEND MJ_DEPENDENCY_REPORT "MPFR: not found (deep zoom down to about 1e-23)")
    endif()
else()
    list(APPEND MJ_DEPENDENCY_REPORT "MPFR: off (deep zoom down to about 1e-23)")
endif()

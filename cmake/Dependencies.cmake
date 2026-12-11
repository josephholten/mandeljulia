# Third-party dependencies. Each is looked for first, so whoever builds decides where it comes
# from:
#   Linux    system packages (pacman -S sdl3 yyjson doctest stb)
#   Windows  vcpkg, from vcpkg.json; the windows preset turns it on (VCPKG_ROOT)
#   macOS    Homebrew (brew install sdl3 ...), or vcpkg with the vcpkg preset
# Whatever is not found is downloaded, pinned by hash. That fallback only exists for small
# CMake-friendly libraries; anything heavier (GMP/MPFR, FFmpeg) must come from a package manager,
# except GMP/MPFR for the web build, which has none (cmake/WebMpfr.cmake builds them).
# Likewise the standard library is used where it has std::format and std::expected, {fmt} and
# tl::expected (found or downloaded) where it does not.
include(CheckCXXSourceCompiles)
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

# find_package(<name> <FIND args> QUIET), and download what is not found:
#   mj_find_or_fetch(<name> FIND <find_package args>... URL <url> URL_HASH <hash>)
# FetchContent_Declare(... FIND_PACKAGE_ARGS) does the same from CMake 3.24 on.
macro(mj_find_or_fetch name)
    cmake_parse_arguments(mj_fetch "" "URL;URL_HASH" "FIND" ${ARGN})
    find_package(${name} ${mj_fetch_FIND} QUIET)
    if(NOT ${name}_FOUND)
        FetchContent_Declare(${name} URL ${mj_fetch_URL} URL_HASH ${mj_fetch_URL_HASH})
        FetchContent_MakeAvailable(${name})
    endif()
endmacro()

# --- std::format and std::expected, or {fmt} and tl::expected (src/core/compat.hpp) ------------
# Tried by compiling, not by version: libstdc++ has std::format since GCC 13 and std::expected
# since GCC 12; Apple's libc++ formats doubles only from macOS 13.3 on.
add_library(mj_compat INTERFACE)
if(NOT MJ_FORCE_FALLBACKS)
    check_cxx_source_compiles([[
        #include <format>
        #include <string>
        int main() { return std::format("{} {:.3f}", 1, 0.5) == std::string(); }
    ]] MJ_HAVE_STD_FORMAT)
    check_cxx_source_compiles([[
        #include <expected>
        int main() { std::expected<int, int> e = std::unexpected(1); return e.error(); }
    ]] MJ_HAVE_STD_EXPECTED)
endif()
if(MJ_HAVE_STD_FORMAT AND NOT MJ_FORCE_FALLBACKS)
    list(APPEND MJ_DEPENDENCY_REPORT "std::format")
else()
    set(FMT_INSTALL OFF CACHE INTERNAL "")
    mj_find_or_fetch(fmt FIND 8.1 CONFIG
        URL https://github.com/fmtlib/fmt/archive/refs/tags/12.2.0.tar.gz
        URL_HASH SHA256=8b852bb5aa6e7d8564f9e81394055395dd1d1936d38dfd3a17792a02bebd7af0
    )
    target_link_libraries(mj_compat INTERFACE fmt::fmt)
    target_compile_definitions(mj_compat INTERFACE MJ_FMT)
    mj_report(fmt)
endif()
if(MJ_HAVE_STD_EXPECTED AND NOT MJ_FORCE_FALLBACKS)
    list(APPEND MJ_DEPENDENCY_REPORT "std::expected")
else()
    find_package(tl-expected 1.0 CONFIG QUIET)
    if(TARGET tl::expected)
        target_link_libraries(mj_compat INTERFACE tl::expected)
    else()
        # Header-only; its own CMakeLists.txt would build its tests (with Catch2), so only the
        # header directory is used.
        FetchContent_Declare(tl-expected
            URL https://github.com/TartanLlama/expected/archive/refs/tags/v1.3.1.tar.gz
            URL_HASH SHA256=9a04f4f472fbb5c30bf60402f1ca626c4a76987f867978d0b8a35d7ab3fb8fe7
            SOURCE_SUBDIR include
        )
        FetchContent_MakeAvailable(tl-expected)
        target_include_directories(mj_compat SYSTEM INTERFACE ${tl-expected_SOURCE_DIR}/include)
    endif()
    target_compile_definitions(mj_compat INTERFACE MJ_TL_EXPECTED)
    mj_report(tl-expected)
endif()

set(YYJSON_BUILD_TESTS OFF CACHE INTERNAL "")
# yyjson's installed config has no version file, so a version here would reject it.
mj_find_or_fetch(yyjson FIND CONFIG
    URL https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz
    URL_HASH SHA256=34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae
)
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
    # 2.4.9: CHECK(x) on a move-only x copies it before that (Ubuntu 22.04 has 2.4.8).
    mj_find_or_fetch(doctest FIND 2.4.9 CONFIG
        URL https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz
        URL_HASH SHA256=174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331
    )
    mj_report(doctest)
endif()

if(MJ_BUILD_APP OR (MJ_BUILD_TOOLS AND NOT CMAKE_SYSTEM_NAME STREQUAL Linux))
    set(SDL_TEST_LIBRARY OFF CACHE INTERNAL "")
    mj_find_or_fetch(SDL3 FIND 3.4 CONFIG
        URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.18.tar.gz
        URL_HASH SHA256=c4b08b950bd29d83caae0ab8d884298d27046a9d30700fb42841c50992665c90
    )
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

# FFmpeg's libraries for mjrender --video and the viewer's video export. Optional: without them
# both write PNG frames only. Not on the web. Only LGPL features are requested from vcpkg (no
# x264/x265), so linking them statically keeps mj free to choose its own licence.
# MJ_FFMPEG_PREFIX links a static FFmpeg from that prefix alone, together with the libraries its
# pkg-config files list as private (the Linux release, packaging/linux/build-deps.sh). Only this
# lookup is pointed there, so that SDL's own pkg-config searches still see the system's.
set(MJ_FFMPEG AUTO CACHE STRING "Link FFmpeg's libraries for video output: AUTO (if found), ON, OFF")
set_property(CACHE MJ_FFMPEG PROPERTY STRINGS AUTO ON OFF)
set(MJ_FFMPEG_PREFIX "" CACHE PATH "Link FFmpeg statically from this prefix only (packaging/linux/build-deps.sh)")
if((MJ_BUILD_TOOLS OR MJ_BUILD_APP) AND NOT EMSCRIPTEN AND NOT MJ_FFMPEG STREQUAL OFF)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        if(MJ_FFMPEG_PREFIX)
            set(mj_saved_argn "${PKG_CONFIG_ARGN}")
            list(APPEND PKG_CONFIG_ARGN --static)
            foreach(variable PKG_CONFIG_LIBDIR PKG_CONFIG_PATH)
                set(mj_saved_defined_${variable} FALSE)
                if(DEFINED ENV{${variable}})
                    set(mj_saved_defined_${variable} TRUE)
                    set(mj_saved_${variable} "$ENV{${variable}}")
                endif()
            endforeach()
            set(ENV{PKG_CONFIG_LIBDIR} ${MJ_FFMPEG_PREFIX}/lib/pkgconfig)
            set(ENV{PKG_CONFIG_PATH} "")
            set(mj_saved_prefix_path ${PKG_CONFIG_USE_CMAKE_PREFIX_PATH})
            set(PKG_CONFIG_USE_CMAKE_PREFIX_PATH FALSE)
        endif()
        pkg_check_modules(LIBAV QUIET IMPORTED_TARGET libavcodec libavformat libavutil libswscale)
        if(MJ_FFMPEG_PREFIX)
            set(PKG_CONFIG_ARGN "${mj_saved_argn}")
            set(PKG_CONFIG_USE_CMAKE_PREFIX_PATH ${mj_saved_prefix_path})
            foreach(variable PKG_CONFIG_LIBDIR PKG_CONFIG_PATH)
                if(mj_saved_defined_${variable})
                    set(ENV{${variable}} "${mj_saved_${variable}}")
                else()
                    unset(ENV{${variable}})
                endif()
            endforeach()
        endif()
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
    if(TARGET mj_libav AND MJ_FFMPEG_PREFIX)
        list(APPEND MJ_DEPENDENCY_REPORT "FFmpeg: static, from ${MJ_FFMPEG_PREFIX}")
    elseif(TARGET mj_libav)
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
# MJ_STATIC_MPFR links libmpfr.a and libgmp.a even where shared libraries are installed too (the
# Linux release, built on Ubuntu, whose libmpfr-dev and libgmp-dev have both).
set(MJ_MPFR AUTO CACHE STRING "Use MPFR for deep zoom beyond 1e-23: AUTO (if found), ON, OFF")
set_property(CACHE MJ_MPFR PROPERTY STRINGS AUTO ON OFF)
option(MJ_STATIC_MPFR "Link MPFR and GMP statically (libmpfr.a, libgmp.a)" OFF)
if(EMSCRIPTEN AND NOT MJ_MPFR STREQUAL OFF)
    include(${CMAKE_CURRENT_LIST_DIR}/WebMpfr.cmake)
elseif(NOT MJ_MPFR STREQUAL OFF)
    if(NOT MJ_STATIC_MPFR)
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(MPFR QUIET IMPORTED_TARGET mpfr)
        endif()
    endif()
    if(TARGET PkgConfig::MPFR)
        add_library(mj_mpfr INTERFACE)
        target_link_libraries(mj_mpfr INTERFACE PkgConfig::MPFR)
    else()
        # vcpkg on Windows: no pkg-config, but its prefix is searched. The archives by their
        # file names, in cache variables of their own, so that switching does not keep the .so.
        if(MJ_STATIC_MPFR)
            find_library(MJ_MPFR_STATIC_LIBRARY libmpfr.a)
            find_library(MJ_GMP_STATIC_LIBRARY libgmp.a)
            set(MJ_MPFR_LIBRARY ${MJ_MPFR_STATIC_LIBRARY})
            set(MJ_GMP_LIBRARY ${MJ_GMP_STATIC_LIBRARY})
        else()
            find_library(MJ_MPFR_LIBRARY mpfr)
            find_library(MJ_GMP_LIBRARY gmp)
        endif()
        find_path(MJ_MPFR_INCLUDE_DIR mpfr.h)
        if(MJ_MPFR_INCLUDE_DIR AND MJ_MPFR_LIBRARY AND MJ_GMP_LIBRARY)
            add_library(mj_mpfr INTERFACE)
            target_include_directories(mj_mpfr SYSTEM INTERFACE ${MJ_MPFR_INCLUDE_DIR})
            target_link_libraries(mj_mpfr INTERFACE ${MJ_MPFR_LIBRARY} ${MJ_GMP_LIBRARY})
        endif()
    endif()
    if(TARGET mj_mpfr AND MJ_STATIC_MPFR)
        list(APPEND MJ_DEPENDENCY_REPORT "MPFR: found (static: ${MJ_MPFR_LIBRARY} ${MJ_GMP_LIBRARY})")
    elseif(TARGET mj_mpfr)
        list(APPEND MJ_DEPENDENCY_REPORT "MPFR: found")
    elseif(MJ_MPFR STREQUAL ON)
        message(FATAL_ERROR "MJ_MPFR=ON but MPFR (and GMP) were not found")
    else()
        list(APPEND MJ_DEPENDENCY_REPORT "MPFR: not found (deep zoom down to about 1e-23)")
    endif()
else()
    list(APPEND MJ_DEPENDENCY_REPORT "MPFR: off (deep zoom down to about 1e-23)")
endif()

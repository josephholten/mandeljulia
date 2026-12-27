# 3.22 is Ubuntu 22.04's; policies as of 3.25 where CMake is newer.
cmake_minimum_required(VERSION 3.22...3.25)
project(mandeljulia LANGUAGES C CXX)

include(CMakeDependentOption)

# C++23 where the compiler has it, C++20 otherwise. The two library features of C++23 that mj
# uses, std::format and std::expected, have fallbacks (src/core/compat.hpp).
if(cxx_std_23 IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    set(CMAKE_CXX_STANDARD 23)
else()
    set(CMAKE_CXX_STANDARD 20)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MJ_BUILD_APP "Build the interactive viewer (needs SDL3)" ON)
option(MJ_BUILD_TESTS "Build the tests" ON)
option(MJ_BUILD_TOOLS "Build mjrender (headless; on Linux it needs no SDL)" ON)
cmake_dependent_option(MJ_RENDER_TESTS "GPU render tests: CPU oracle and goldens (Linux, Mesa llvmpipe)" ON
                       "MJ_BUILD_TESTS;MJ_BUILD_TOOLS;CMAKE_SYSTEM_NAME STREQUAL Linux" OFF)
option(MJ_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(MJ_FORCE_FALLBACKS "Use {fmt} and tl::expected even where the standard library has \
std::format and std::expected (tests the fallbacks on a new compiler)" OFF)
option(MJ_SOURCE_SHADERS "mj reads (and hot-reloads) shaders from this source tree when it exists; \
OFF for release packages, which use only the built-in copies" ON)
# Development: mj becomes a small host and the viewer the shared library mj_app, which the
# host reloads whenever the build replaces it, keeping the window (src/app/hot_reload.hpp,
# docs/SETUP.md). Needs SDL3 as a shared library; not on the web.
cmake_dependent_option(MJ_HOT_RELOAD "Reload the viewer's C++ code when it is rebuilt (development)"
                       OFF "MJ_BUILD_APP;NOT EMSCRIPTEN" OFF)
if(MJ_HOT_RELOAD)
    # The static libraries end up in the module.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    # GCC makes the statics of inline functions and templates STB_GNU_UNIQUE symbols, which
    # glibc binds process-wide and never unloads: a new module would share them with the old.
    if(CMAKE_CXX_COMPILER_ID STREQUAL GNU AND NOT WIN32 AND NOT APPLE)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-gnu-unique>)
    endif()
endif()

include(cmake/Dependencies.cmake)
include(cmake/Embed.cmake)

# Install layout (cmake --install <build dir> --component app --prefix <folder>): one flat
# folder for the Windows zip, the usual bin/ and share/ on Linux (the release tarball, or a
# prefix such as /usr or ~/.local, with a desktop entry and an icon).
if(CMAKE_SYSTEM_NAME STREQUAL Linux)
    include(GNUInstallDirs)
    set(MJ_INSTALL_BINDIR ${CMAKE_INSTALL_BINDIR})
    set(MJ_INSTALL_DATADIR ${CMAKE_INSTALL_DATADIR}/mj)
    set(MJ_INSTALL_LICENSEDIR ${CMAKE_INSTALL_DATADIR}/licenses/mj)
else()
    set(MJ_INSTALL_BINDIR .)
    set(MJ_INSTALL_DATADIR .)
    set(MJ_INSTALL_LICENSEDIR licenses)
endif()

add_library(mj_warnings INTERFACE)
if(MSVC)
    target_compile_options(mj_warnings INTERFACE /W4 /permissive- $<$<BOOL:${MJ_WARNINGS_AS_ERRORS}>:/WX>)
else()
    target_compile_options(mj_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
                           $<$<BOOL:${MJ_WARNINGS_AS_ERRORS}>:-Werror>)
    # GCC 12 warns wrongly about "literal" + std::string (GCC bug 105329).
    target_compile_options(mj_warnings INTERFACE
        $<$<AND:$<CXX_COMPILER_ID:GNU>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,13>>:-Wno-restrict>)
endif()

# --- core: pure C++, no GL, no SDL --------------------------------------------------------------
add_library(mj_core STATIC
    src/core/axes_view.cpp
    src/core/commands.cpp
    src/core/coordinates.cpp
    src/core/decimal.cpp
    src/core/dial.cpp
    src/core/export_settings.cpp
    src/core/expression.cpp
    src/core/field_catalogue.cpp
    src/core/fields.cpp
    src/core/formulas.cpp
    src/core/help.cpp
    src/core/image.cpp
    src/core/iterations.cpp
    src/core/looks.cpp
    src/core/navigation.cpp
    src/core/path.cpp
    src/core/perturbation.cpp
    src/core/settings.cpp
    src/core/so4.cpp
    src/core/state.cpp
    src/core/undo.cpp
    src/core/view_store.cpp
)
target_include_directories(mj_core PUBLIC src)
# The example states, built in: mj's examples menu, and a name instead of a file anywhere.
file(GLOB example_states CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/states/*.json)
file(GLOB tour_states CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/docs/tour/*.json)
set(example_names "")
foreach(file IN LISTS example_states tour_states)
    cmake_path(GET file STEM LAST_ONLY name)
    if(file IN_LIST tour_states)
        set(name tour/${name})
    endif()
    list(APPEND example_names ${name})
endforeach()
mj_embed(mj_core FUNCTION embedded_states FILES ${example_states} ${tour_states}
         NAMES ${example_names})
# The looks (partial states: Jan's material presets), built in: mj's look menu.
file(GLOB look_files CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/looks/*.json)
set(look_names "")
foreach(file IN LISTS look_files)
    cmake_path(GET file STEM LAST_ONLY name)
    list(APPEND look_names ${name})
endforeach()
mj_embed(mj_core FUNCTION embedded_looks FILES ${look_files} NAMES ${look_names})
target_link_libraries(mj_core PUBLIC mj_compat PRIVATE mj_warnings yyjson::yyjson mj_stb)
if(TARGET mj_mpfr)
    target_link_libraries(mj_core PRIVATE mj_mpfr)
    target_compile_definitions(mj_core PRIVATE MJ_HAVE_MPFR)
elseif(TARGET mj_mpfr_web)
    target_compile_definitions(mj_core PRIVATE MJ_MPFR_WORKER) # MPFR in mj_reference, below
endif()

# --- gpu: GL 4.6 core / GLES 3.0, shader assembly and programs -----------------------------------
if(EMSCRIPTEN)
    add_library(mj_glad INTERFACE) # WebGL2 through Emscripten's GLES3 headers, no loader
else()
    add_library(mj_glad STATIC third_party/glad/src/gl.c)
    target_include_directories(mj_glad SYSTEM PUBLIC third_party/glad/include)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL Linux)
    target_sources(mj_glad PRIVATE third_party/glad/src/egl.c) # headless contexts; dlopens libEGL
    target_link_libraries(mj_glad PUBLIC ${CMAKE_DL_LIBS})
endif()

add_library(mj_gpu STATIC
    src/gpu/accumulator.cpp
    src/gpu/function_renderer.cpp
    src/gpu/bloom.cpp
    src/gpu/offscreen.cpp
    src/gpu/program.cpp
    src/gpu/renderer.cpp
    src/gpu/shader_source.cpp
    src/gpu/tiled.cpp
)
target_link_libraries(mj_gpu PUBLIC mj_core mj_glad PRIVATE mj_warnings)
file(GLOB shader_files CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/shaders/*)
mj_embed(mj_gpu FUNCTION embedded_shaders FILES ${shader_files})
if(MJ_SOURCE_SHADERS)
    target_compile_definitions(mj_gpu PRIVATE MJ_SOURCE_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders")
endif()

# --- mesh: 3D slice -> STL/PLY (mjmesh, and the viewer's export) --------------------------------
# mj_mesh is CPU-only (voxels, marching cubes, files); mj_mesh_gpu adds the GPU field and the
# pipeline. The web build is single-threaded (no pthreads).
if(MJ_BUILD_TOOLS OR MJ_BUILD_APP)
    add_library(mj_mesh STATIC src/mesh/marching_cubes.cpp src/mesh/mesh_io.cpp src/mesh/voxels.cpp)
    target_link_libraries(mj_mesh PUBLIC mj_core PRIVATE mj_warnings)
    if(NOT EMSCRIPTEN)
        find_package(Threads REQUIRED)
        target_link_libraries(mj_mesh PUBLIC Threads::Threads)
    endif()
    add_library(mj_mesh_gpu STATIC src/mesh/slice_mesh.cpp src/mesh/voxel_field.cpp)
    target_link_libraries(mj_mesh_gpu PUBLIC mj_mesh mj_gpu PRIVATE mj_warnings)
endif()

# --- video: paths drawn frame by frame, and encoded (mjrender --video, the viewer's export) -----
# FFmpeg's libraries if found (MJ_FFMPEG); without them, PNG frames. Not on the web: no
# FFmpeg there, and no threads (WebCodecs could encode there one day).
if((MJ_BUILD_TOOLS OR MJ_BUILD_APP) AND NOT EMSCRIPTEN)
    add_library(mj_video STATIC src/video/frame_queue.cpp src/video/path_video.cpp
                                src/video/video.cpp src/video/video_settings.cpp)
    find_package(Threads REQUIRED)
    target_link_libraries(mj_video PUBLIC mj_gpu Threads::Threads PRIVATE mj_warnings)
    if(TARGET mj_libav)
        target_sources(mj_video PRIVATE src/video/libav.cpp)
        target_link_libraries(mj_video PRIVATE mj_libav)
        target_compile_definitions(mj_video PRIVATE MJ_HAVE_LIBAV)
    endif()
endif()

# --- headless: mjrender and render tests -------------------------------------------------------
if(MJ_BUILD_TOOLS)
    add_library(mj_headless STATIC src/gpu/headless.cpp)
    target_link_libraries(mj_headless PUBLIC mj_gpu PRIVATE mj_warnings)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL Linux)
        target_link_libraries(mj_headless PRIVATE SDL3::SDL3) # hidden window
    endif()
    add_executable(mjrender src/tools/mjrender.cpp)
    target_link_libraries(mjrender PRIVATE mj_headless mj_video mj_warnings)
    install(TARGETS mjrender RUNTIME DESTINATION ${MJ_INSTALL_BINDIR} COMPONENT app)
    add_executable(mjbench src/tools/mjbench.cpp)
    target_link_libraries(mjbench PRIVATE mj_headless mj_warnings)
    add_executable(mjmesh src/tools/mjmesh.cpp)
    target_link_libraries(mjmesh PRIVATE mj_mesh_gpu mj_headless mj_warnings)
    install(TARGETS mjmesh RUNTIME DESTINATION ${MJ_INSTALL_BINDIR} COMPONENT app)
    add_executable(mjstate src/tools/mjstate.cpp)
    target_link_libraries(mjstate PRIVATE mj_core mj_warnings)
    install(TARGETS mjstate RUNTIME DESTINATION ${MJ_INSTALL_BINDIR} COMPONENT app)
endif()

# --- app: SDL3 + Dear ImGui viewer --------------------------------------------------------------
if(MJ_BUILD_APP)
    # Key names and bindings (SDL, no window): the viewer's and the unit tests'.
    add_library(mj_input STATIC src/app/bindings.cpp)
    target_link_libraries(mj_input PUBLIC mj_core SDL3::SDL3 PRIVATE mj_warnings)

    set(app_sources
        src/app/axes_widget.cpp
        src/app/console.cpp
        src/app/controls.cpp
        src/app/export_overlay.cpp
        src/app/field_editor.cpp
        src/app/file_watch.cpp
        src/app/function_overlay.cpp
        src/app/image_export.cpp
        src/app/main.cpp
        src/app/mesh_export.cpp
        src/app/overlay.cpp
        src/app/reference_job.cpp
        src/app/settings_overlay.cpp
        src/app/user_settings.cpp
        src/app/views_overlay.cpp
        src/app/widgets.cpp
    )
    if(MJ_HOT_RELOAD)
        # The viewer as a module, and mj a host that loads (a copy of) it and nothing else.
        if(NOT TARGET SDL3::SDL3-shared)
            message(FATAL_ERROR "MJ_HOT_RELOAD needs SDL3 as a shared library, which host and "
                                "module share; only a static one was found")
        endif()
        add_library(mj_app MODULE ${app_sources})
        target_compile_definitions(mj_app PRIVATE MJ_HOT_RELOAD)
        target_link_libraries(mj_app PRIVATE mj_gpu mj_mesh_gpu mj_input mj_imgui SDL3::SDL3
                                             yyjson::yyjson mj_warnings)
        if(MSVC)
            # The PDB by its name only: a debugger finds the host's copy of it next to the copy
            # of the DLL, and never locks the one the linker writes (app/module_loader.hpp).
            target_link_options(mj_app PRIVATE /PDBALTPATH:%_PDB%)
        elseif(MINGW)
            target_link_options(mj_app PRIVATE -static) # as the executables: no runtime DLLs
        endif()
        set(app_target mj_app)
        add_executable(mj src/app/hot_reload_host.cpp src/app/module_loader.cpp)
        target_link_libraries(mj PRIVATE mj_compat SDL3::SDL3 mj_warnings)
        target_include_directories(mj PRIVATE src)
        target_compile_definitions(mj PRIVATE MJ_APP_MODULE="$<TARGET_FILE_NAME:mj_app>")
        add_dependencies(mj mj_app) # building mj builds the module
    else()
        add_executable(mj ${app_sources})
        target_link_libraries(mj PRIVATE mj_gpu mj_mesh_gpu mj_input mj_imgui SDL3::SDL3 mj_warnings)
        set(app_target mj)
    endif()

    # The video export (app/video_export): natively, with or without FFmpeg.
    if(TARGET mj_video)
        target_sources(${app_target} PRIVATE src/app/video_export.cpp src/app/video_overlay.cpp)
        target_link_libraries(${app_target} PRIVATE mj_video)
        target_compile_definitions(${app_target} PRIVATE MJ_VIDEO_EXPORT)
    endif()

    file(GLOB licenses CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/third_party/licenses/*.txt)
    mj_embed(${app_target} FUNCTION embedded_licenses FILES ${licenses})
    # No console window behind the viewer on Windows; errors go to a message box.
    set_target_properties(mj PROPERTIES WIN32_EXECUTABLE ON)

    if(EMSCRIPTEN)
        # mj.html, mj.js, mj.wasm and mj.data (example states and paths, read at start).
        target_sources(mj PRIVATE src/app/web.cpp)
        set_target_properties(mj PROPERTIES SUFFIX .html)
        set(web_shell ${PROJECT_SOURCE_DIR}/web/shell.html)
        set_property(TARGET mj APPEND PROPERTY LINK_DEPENDS ${web_shell})
        target_link_options(mj PRIVATE
            -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sALLOW_MEMORY_GROWTH=1
            -sDEFAULT_LIBRARY_FUNCS_TO_INCLUDE=$stringToNewUTF8,$UTF8ToString
            -sEXPORTED_RUNTIME_METHODS=FS
            "SHELL:--shell-file ${web_shell}"
            "SHELL:--preload-file ${PROJECT_SOURCE_DIR}/states@/states"
            "SHELL:--preload-file ${PROJECT_SOURCE_DIR}/paths@/paths"
            "SHELL:--preload-file ${PROJECT_SOURCE_DIR}/docs/tour@/docs/tour")

        # mj_reference.js and .wasm: MPFR reference orbits in a Web Worker, which the page
        # fetches only for views deeper than double-double reaches (app/reference_worker.cpp).
        if(TARGET mj_mpfr_web)
            add_executable(mj_reference
                src/app/reference_worker.cpp
                src/core/decimal.cpp
                src/core/perturbation.cpp
                src/core/so4.cpp
            )
            target_include_directories(mj_reference PRIVATE src)
            target_compile_definitions(mj_reference PRIVATE MJ_HAVE_MPFR)
            target_link_libraries(mj_reference PRIVATE mj_compat mj_mpfr_web mj_warnings)
            set(worker_loop ${PROJECT_SOURCE_DIR}/web/reference_worker.js)
            set_property(TARGET mj_reference APPEND PROPERTY LINK_DEPENDS ${worker_loop})
            # MPFR and GMP keep temporaries on the stack (alloca); Emscripten's default 64 kB
            # is too little for some of MPFR's own tests.
            target_link_options(mj_reference PRIVATE
                -sENVIRONMENT=worker -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB
                -sEXPORTED_FUNCTIONS=_mj_reference_compute,_mj_reference_orbit
                -sEXPORTED_RUNTIME_METHODS=ccall,HEAPF64
                "SHELL:--pre-js ${worker_loop}")
            add_dependencies(mj mj_reference)
        endif()
    endif()

    # mj is self-contained (shaders and licences built in); the package adds example states.
    #   cmake --install <build dir> --component app --prefix <folder>
    install(TARGETS mj RUNTIME DESTINATION ${MJ_INSTALL_BINDIR} COMPONENT app)
    if(MJ_HOT_RELOAD)
        install(TARGETS mj_app LIBRARY DESTINATION ${MJ_INSTALL_BINDIR} COMPONENT app)
    endif()
    install(DIRECTORY states/ DESTINATION ${MJ_INSTALL_DATADIR}/states COMPONENT app)
    install(DIRECTORY looks/ DESTINATION ${MJ_INSTALL_DATADIR}/looks COMPONENT app)
    # The overlay shows these; the command-line tools have no page of their own.
    install(DIRECTORY third_party/licenses/ DESTINATION ${MJ_INSTALL_LICENSEDIR} COMPONENT app)
    install(FILES LICENSE DESTINATION ${MJ_INSTALL_LICENSEDIR} RENAME mj.txt COMPONENT app)
    if(CMAKE_SYSTEM_NAME STREQUAL Linux)
        install(FILES packaging/linux/mj.desktop
                DESTINATION ${CMAKE_INSTALL_DATADIR}/applications COMPONENT app)
        install(FILES packaging/linux/mj.png
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps COMPONENT app)
    endif()
endif()

if(MJ_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

list(JOIN MJ_DEPENDENCY_REPORT ", " report)
message(STATUS "Dependencies: ${report}")

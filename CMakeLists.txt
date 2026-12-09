cmake_minimum_required(VERSION 3.25)
project(mandeljulia LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MJ_BUILD_APP "Build the interactive viewer (needs SDL3)" ON)
option(MJ_BUILD_TESTS "Build the tests" ON)
option(MJ_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(MJ_SOURCE_SHADERS "mj reads (and hot-reloads) shaders from this source tree when it exists; \
OFF for release packages, which use only the built-in copies" ON)

include(cmake/Dependencies.cmake)
include(cmake/Embed.cmake)

add_library(mj_warnings INTERFACE)
if(MSVC)
    target_compile_options(mj_warnings INTERFACE /W4 /permissive- $<$<BOOL:${MJ_WARNINGS_AS_ERRORS}>:/WX>)
else()
    target_compile_options(mj_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
                           $<$<BOOL:${MJ_WARNINGS_AS_ERRORS}>:-Werror>)
endif()

# --- core: pure C++, no GL, no SDL --------------------------------------------------------------
add_library(mj_core STATIC
    src/core/so4.cpp
    src/core/state.cpp
)
target_include_directories(mj_core PUBLIC src)
target_link_libraries(mj_core PRIVATE mj_warnings yyjson::yyjson)

# --- gpu: GL 4.6 core / GLES 3.0, shader assembly and programs -----------------------------------
add_library(mj_glad STATIC third_party/glad/src/gl.c)
target_include_directories(mj_glad SYSTEM PUBLIC third_party/glad/include)

add_library(mj_gpu STATIC
    src/gpu/program.cpp
    src/gpu/renderer.cpp
    src/gpu/shader_source.cpp
)
target_link_libraries(mj_gpu PUBLIC mj_core mj_glad PRIVATE mj_warnings)
file(GLOB shader_files CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/shaders/*)
mj_embed(mj_gpu FUNCTION embedded_shaders FILES ${shader_files})

# --- app: SDL3 + Dear ImGui viewer --------------------------------------------------------------
if(MJ_BUILD_APP)
    add_executable(mj
        src/app/controls.cpp
        src/app/file_watch.cpp
        src/app/main.cpp
        src/app/overlay.cpp
    )
    target_link_libraries(mj PRIVATE mj_gpu mj_imgui SDL3::SDL3 mj_warnings)
    if(MJ_SOURCE_SHADERS)
        target_compile_definitions(mj PRIVATE MJ_SOURCE_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders")
    endif()

    set(licenses ${imgui_SOURCE_DIR}/LICENSE.txt ${yyjson_SOURCE_DIR}/LICENSE
                 ${PROJECT_SOURCE_DIR}/third_party/glad/README.md)
    set(license_names "Dear ImGui" yyjson glad)
    if(sdl3_SOURCE_DIR) # fetched and linked in, not the system's
        list(APPEND licenses ${sdl3_SOURCE_DIR}/LICENSE.txt)
        list(APPEND license_names SDL3)
    endif()
    mj_embed(mj FUNCTION embedded_licenses FILES ${licenses} NAMES ${license_names})
    # No console window behind the viewer on Windows; errors go to a message box.
    set_target_properties(mj PROPERTIES WIN32_EXECUTABLE ON)

    # mj is self-contained (shaders and licences built in); the package adds example states.
    #   cmake --install <build dir> --component app --prefix <folder>
    install(TARGETS mj RUNTIME DESTINATION . COMPONENT app)
    install(DIRECTORY states/ DESTINATION states COMPONENT app)
endif()

if(MJ_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

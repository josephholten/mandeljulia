cmake_minimum_required(VERSION 3.25)
project(mandeljulia LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MJ_BUILD_APP "Build the interactive viewer (needs SDL3)" ON)
option(MJ_BUILD_TESTS "Build the tests" ON)
option(MJ_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

include(cmake/Dependencies.cmake)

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
# Development builds read shaders from the source tree so they can be hot-reloaded.
target_compile_definitions(mj_gpu PUBLIC MJ_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders")

# --- app: SDL3 + Dear ImGui viewer --------------------------------------------------------------
if(MJ_BUILD_APP)
    add_executable(mj
        src/app/controls.cpp
        src/app/file_watch.cpp
        src/app/main.cpp
        src/app/overlay.cpp
    )
    target_link_libraries(mj PRIVATE mj_gpu mj_imgui SDL3::SDL3 mj_warnings)
    # No console window behind the viewer on Windows; errors go to a message box.
    set_target_properties(mj PROPERTIES WIN32_EXECUTABLE ON)

    # A self-contained folder: mj, shaders/, example states, licences.
    #   cmake --install <build dir> --component app --prefix <folder>
    install(TARGETS mj RUNTIME DESTINATION . COMPONENT app)
    install(DIRECTORY shaders/ DESTINATION shaders COMPONENT app)
    install(DIRECTORY states/ DESTINATION states COMPONENT app)
    install(FILES ${imgui_SOURCE_DIR}/LICENSE.txt DESTINATION licenses COMPONENT app RENAME imgui.txt)
    install(FILES ${yyjson_SOURCE_DIR}/LICENSE DESTINATION licenses COMPONENT app RENAME yyjson.txt)
    install(FILES third_party/glad/README.md DESTINATION licenses COMPONENT app RENAME glad.txt)
    if(sdl3_SOURCE_DIR)
        install(FILES ${sdl3_SOURCE_DIR}/LICENSE.txt DESTINATION licenses COMPONENT app RENAME SDL3.txt)
    endif()
endif()

if(MJ_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

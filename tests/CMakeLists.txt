add_executable(mj_unit_tests
    unit/main.cpp
    unit/axes_view_test.cpp
    unit/commands_test.cpp
    unit/decimal_test.cpp
    unit/export_test.cpp
    unit/expression_test.cpp
    unit/formulas_test.cpp
    unit/help_test.cpp
    unit/image_test.cpp
    unit/iterations_test.cpp
    unit/looks_test.cpp
    unit/navigation_test.cpp
    unit/path_test.cpp
    unit/perturbation_test.cpp
    unit/settings_test.cpp
    unit/shader_source_test.cpp
    unit/so4_test.cpp
    unit/state_test.cpp
)
target_link_libraries(mj_unit_tests PRIVATE mj_core mj_gpu doctest::doctest mj_warnings)
target_compile_definitions(mj_unit_tests PRIVATE MJ_STATES_DIR="${PROJECT_SOURCE_DIR}/states"
                                                 MJ_SOURCE_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders")
# Key names (SDL's tables; no window needed), with the viewer.
if(TARGET mj_input)
    target_sources(mj_unit_tests PRIVATE unit/bindings_test.cpp)
    target_link_libraries(mj_unit_tests PRIVATE mj_input)

    # Hot reload's loader (app/module_loader.hpp), with two builds of a trivial module, compiled
    # as the hot-reload build compiles mj_app (no GNU unique symbols) in every configuration.
    foreach(n 1 2)
        add_library(mj_test_module_${n} MODULE unit/test_module.cpp)
        target_compile_definitions(mj_test_module_${n} PRIVATE MJ_TEST_VALUE=${n})
        if(CMAKE_CXX_COMPILER_ID STREQUAL GNU AND NOT WIN32 AND NOT APPLE)
            target_compile_options(mj_test_module_${n} PRIVATE -fno-gnu-unique)
        elseif(MINGW)
            target_link_options(mj_test_module_${n} PRIVATE -static) # no runtime DLLs
        endif()
        add_dependencies(mj_unit_tests mj_test_module_${n})
    endforeach()
    target_sources(mj_unit_tests PRIVATE unit/module_loader_test.cpp
                                         ${PROJECT_SOURCE_DIR}/src/app/module_loader.cpp)
    target_compile_definitions(mj_unit_tests PRIVATE
        MJ_TEST_MODULE_1="$<TARGET_FILE:mj_test_module_1>"
        MJ_TEST_MODULE_2="$<TARGET_FILE:mj_test_module_2>"
        MJ_MODULE_TEST_OUT="${CMAKE_CURRENT_BINARY_DIR}/module_out")
endif()
add_test(NAME unit COMMAND mj_unit_tests)
set_tests_properties(unit PROPERTIES LABELS unit)

# Every shader program, assembled for GL 4.6 and GLSL ES 3.00 (WebGL2), must pass glslang.
add_executable(mj_shader_check shader_check.cpp)
target_link_libraries(mj_shader_check PRIVATE mj_gpu mj_warnings)
find_program(GLSLANG_VALIDATOR glslangValidator)
if(GLSLANG_VALIDATOR)
    add_test(NAME shaders
             COMMAND mj_shader_check ${GLSLANG_VALIDATOR} ${PROJECT_SOURCE_DIR}/shaders
                     ${CMAKE_CURRENT_BINARY_DIR}/assembled_shaders)
    set_tests_properties(shaders PROPERTIES LABELS shaders)
else()
    message(STATUS "glslangValidator not found: shader validation test disabled")
endif()

# Video encoding (src/video), with FFmpeg's libraries if this build links them.
if(TARGET mj_video)
    add_executable(mj_video_tests unit/main.cpp video/video_test.cpp video/video_settings_test.cpp)
    target_link_libraries(mj_video_tests PRIVATE mj_video doctest::doctest mj_warnings)
    add_test(NAME video COMMAND mj_video_tests)
    set_tests_properties(video PROPERTIES LABELS unit)
    # mjrender's path rendering and the viewer's video export make the same video (llvmpipe).
    if(MJ_RENDER_TESTS)
        add_executable(mj_path_video_tests unit/main.cpp video/path_video_test.cpp)
        target_link_libraries(mj_path_video_tests PRIVATE mj_video mj_headless doctest::doctest
                                                          mj_warnings)
        target_compile_definitions(mj_path_video_tests PRIVATE
            MJ_SOURCE_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders"
            MJ_STATES_DIR="${PROJECT_SOURCE_DIR}/states"
            MJ_VIDEO_TEST_OUT="${CMAKE_CURRENT_BINARY_DIR}/video_out")
        add_test(NAME path_video COMMAND mj_path_video_tests)
        set_tests_properties(path_video PROPERTIES LABELS render
            ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;GALLIUM_DRIVER=llvmpipe;LP_NUM_THREADS=2")
    endif()
endif()

# GPU render tests on Mesa llvmpipe: CPU oracle and golden images (see render/render_test.cpp).
# The goldens come from a current Mesa; older llvmpipe (Mesa 22 to 25, as on Ubuntu 22.04 to
# 24.04 and Debian 12) differs from them in a few hundred pixels, so they can be left out.
option(MJ_RENDER_GOLDENS "Compare the render tests with the golden images (needs a current Mesa)" ON)
if(MJ_RENDER_TESTS)
    add_executable(mj_render_tests unit/main.cpp render/render_test.cpp)
    target_link_libraries(mj_render_tests PRIVATE mj_headless doctest::doctest mj_warnings)
    target_compile_definitions(mj_render_tests PRIVATE
        MJ_SOURCE_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders"
        MJ_RENDER_SCENES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/render/scenes"
        MJ_RENDER_GOLDENS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/render/goldens"
        MJ_RENDER_OUT="${CMAKE_CURRENT_BINARY_DIR}/render_out")
    set(render_args --success=false)
    if(NOT MJ_RENDER_GOLDENS)
        list(APPEND render_args --test-case-exclude=*golden*)
    endif()
    add_test(NAME render COMMAND mj_render_tests ${render_args})
    set_tests_properties(render PROPERTIES LABELS render
        ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;GALLIUM_DRIVER=llvmpipe")
endif()

# mjmesh (src/mesh): voxel cleanup, marching cubes and mesh files on the CPU; with the render
# tests also the GPU field and a small mesh on llvmpipe.
if(TARGET mj_mesh)
    add_executable(mj_mesh_tests unit/main.cpp mesh/voxels_test.cpp mesh/marching_cubes_test.cpp
                                 mesh/resumable_test.cpp)
    target_link_libraries(mj_mesh_tests PRIVATE mj_mesh doctest::doctest mj_warnings)
    target_compile_definitions(mj_mesh_tests PRIVATE
        MJ_MESH_TEST_OUT="${CMAKE_CURRENT_BINARY_DIR}/mesh_out")
    add_test(NAME mesh COMMAND mj_mesh_tests)
    set_tests_properties(mesh PROPERTIES LABELS unit)
    if(MJ_RENDER_TESTS)
        add_executable(mj_mesh_gpu_tests unit/main.cpp mesh/mesh_gpu_test.cpp)
        target_link_libraries(mj_mesh_gpu_tests PRIVATE mj_mesh_gpu mj_headless doctest::doctest
                                                        mj_warnings)
        target_compile_definitions(mj_mesh_gpu_tests PRIVATE
            MJ_SOURCE_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders"
            MJ_STATES_DIR="${PROJECT_SOURCE_DIR}/states")
        add_test(NAME mesh_gpu COMMAND mj_mesh_gpu_tests)
        set_tests_properties(mesh_gpu PROPERTIES LABELS render
            ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;GALLIUM_DRIVER=llvmpipe")
    endif()
endif()

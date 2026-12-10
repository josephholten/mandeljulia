add_executable(mj_unit_tests
    unit/main.cpp
    unit/decimal_test.cpp
    unit/expression_test.cpp
    unit/formulas_test.cpp
    unit/image_test.cpp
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
    add_executable(mj_video_tests unit/main.cpp video/video_test.cpp)
    target_link_libraries(mj_video_tests PRIVATE mj_video doctest::doctest mj_warnings)
    add_test(NAME video COMMAND mj_video_tests)
    set_tests_properties(video PROPERTIES LABELS unit)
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

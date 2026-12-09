add_executable(mj_unit_tests
    unit/main.cpp
    unit/shader_source_test.cpp
    unit/so4_test.cpp
    unit/state_test.cpp
)
target_link_libraries(mj_unit_tests PRIVATE mj_core mj_gpu doctest::doctest mj_warnings)
target_compile_definitions(mj_unit_tests PRIVATE MJ_STATES_DIR="${PROJECT_SOURCE_DIR}/states"
                                                 MJ_SOURCE_SHADER_DIR="${PROJECT_SOURCE_DIR}/shaders")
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

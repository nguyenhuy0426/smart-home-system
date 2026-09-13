cmake_minimum_required(VERSION 3.16)
project(environment_safety_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

foreach(config_var CMAKE_C_FLAGS_RELEASE CMAKE_C_FLAGS_RELWITHDEBINFO
        CMAKE_C_FLAGS_MINSIZEREL)
    string(REPLACE "-DNDEBUG" "" ${config_var} "${${config_var}}")
endforeach()

find_package(OpenSSL REQUIRED)

add_executable(environment_safety_tests
    test_environment_safety.c
    ../src/adc_sample_math.c
    ../src/bme680_status.c
    ../src/environment_capability_descriptor.c
    ../src/environment_sensor_pipeline.c
    ../src/gp2y_bench.c
    ../src/gp2y_calibration_store.c
    ../src/gp2y_sample_filter.c
    ../src/mq7_conversion.c
    ../src/mq7_cycle.c
    ../src/provisioning_parser.c
    ../src/sensor_status.c
)
target_include_directories(environment_safety_tests PRIVATE
    ../include
    ../third_party/bosch_bme68x
)
target_compile_options(environment_safety_tests PRIVATE
    -Wall -Wextra -Werror -pedantic
)
target_link_libraries(environment_safety_tests PRIVATE m)

enable_testing()
add_test(NAME environment_safety_tests COMMAND environment_safety_tests)

add_executable(prov_seal_tests
    test_prov_seal.c
    ../src/prov_seal.c
    ../src/prov_qr.c
    ../src/provisioning_parser.c
)
target_include_directories(prov_seal_tests PRIVATE ../include)
target_link_libraries(prov_seal_tests PRIVATE OpenSSL::Crypto m)
target_compile_options(prov_seal_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME prov_seal_tests COMMAND prov_seal_tests)

add_executable(mesh_opcode_tests
    test_mesh_opcodes.c
)
target_include_directories(mesh_opcode_tests PRIVATE ../include)
target_compile_options(mesh_opcode_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME mesh_opcode_tests COMMAND mesh_opcode_tests)

add_executable(mesh_address_tests
    test_mesh_address.c
)
target_include_directories(mesh_address_tests PRIVATE ../include)
target_compile_options(mesh_address_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME mesh_address_tests COMMAND mesh_address_tests)

add_executable(mesh_prov_state_tests
    test_mesh_prov_state.c
)
target_include_directories(mesh_prov_state_tests PRIVATE ../include)
target_compile_options(mesh_prov_state_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME mesh_prov_state_tests COMMAND mesh_prov_state_tests)

add_executable(pairing_flow_tests
    test_pairing_flow.c
    ../src/pairing_button.c
    ../src/pairing_fsm.c
    ../src/prov_qr.c
    ../src/prov_seal.c
)
target_include_directories(pairing_flow_tests PRIVATE ../include)
target_link_libraries(pairing_flow_tests PRIVATE OpenSSL::Crypto)
target_compile_options(pairing_flow_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME pairing_flow_tests COMMAND pairing_flow_tests)

add_executable(qr_render_tests
    test_qr_render.c
    ../src/qrcodegen.c
)
target_include_directories(qr_render_tests PRIVATE ../include)
target_compile_options(qr_render_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME qr_render_tests COMMAND qr_render_tests)

# Independent proof that the encoded matrix is scannable: the C binary dumps a
# PGM and OpenCV's QR detector must read the exact payload back. Skipped when
# the host has no cv2, so the suite still runs on a bare build machine.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    execute_process(COMMAND ${Python3_EXECUTABLE} -c "import cv2"
        RESULT_VARIABLE qr_decode_cv2_missing OUTPUT_QUIET ERROR_QUIET)
    if(qr_decode_cv2_missing EQUAL 0)
        add_test(NAME qr_decode_roundtrip COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/qr_decode_check.py $<TARGET_FILE:qr_render_tests>)
    endif()
endif()

# The encoder runs on the display/UI task stacks (4096 and 6144 bytes), so its
# frame has a hard budget. See stack_budget_check.py.
if(Python3_Interpreter_FOUND)
    add_test(NAME qr_stack_budget COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/stack_budget_check.py
        ${CMAKE_C_COMPILER}
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/qrcodegen.c
        ${CMAKE_CURRENT_SOURCE_DIR}/../include)
endif()

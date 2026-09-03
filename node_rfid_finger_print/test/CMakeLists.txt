cmake_minimum_required(VERSION 3.16)
project(access_security_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# The suites are assert()-based; NDEBUG in Release would compile every check
# out and leave the binaries asserting nothing. Strip it for all configs.
foreach(config_var CMAKE_C_FLAGS_RELEASE CMAKE_C_FLAGS_RELWITHDEBINFO
        CMAKE_C_FLAGS_MINSIZEREL)
    string(REPLACE "-DNDEBUG" "" ${config_var} "${${config_var}}")
endforeach()

find_package(OpenSSL REQUIRED)

add_executable(access_security_tests
    test_access_security.c
    ../src/access_authorization.c
    ../src/access_credential_privacy.c
    ../src/mfrc522_protocol.c
    ../src/tzm1026_protocol.c
)
target_include_directories(access_security_tests PRIVATE ../include)
target_link_libraries(access_security_tests PRIVATE OpenSSL::Crypto)
target_compile_options(access_security_tests PRIVATE -Wall -Wextra -Werror)

enable_testing()
add_test(NAME access_security_tests COMMAND access_security_tests)

add_executable(rfid_session_tests
    test_rfid_session.c
    ../src/rfid_session.c
    ../src/relay_policy.c
)
target_include_directories(rfid_session_tests PRIVATE ../include)
target_compile_options(rfid_session_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME rfid_session_tests COMMAND rfid_session_tests)

add_executable(fingerprint_maintenance_tests
    test_fingerprint_maintenance.c
    ../src/fingerprint_button.c
    ../src/tzm1026_enroll.c
    ../src/fingerprint_maintenance.c
    ../src/tzm1026_protocol.c
)
target_include_directories(fingerprint_maintenance_tests PRIVATE ../include)
target_compile_options(fingerprint_maintenance_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME fingerprint_maintenance_tests COMMAND fingerprint_maintenance_tests)

add_executable(keypad_pin_tests
    test_keypad_pin.c
    ../src/keypad_input.c
    ../src/pin_policy.c
)
target_include_directories(keypad_pin_tests PRIVATE ../include)
target_compile_options(keypad_pin_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME keypad_pin_tests COMMAND keypad_pin_tests)

add_executable(command_dedupe_tests
    test_command_dedupe.c
    ../src/command_dedupe.c
)
target_include_directories(command_dedupe_tests PRIVATE ../include)
target_compile_options(command_dedupe_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME command_dedupe_tests COMMAND command_dedupe_tests)

add_executable(prov_seal_tests
    test_prov_seal.c
    ../src/prov_seal.c
    ../src/prov_qr.c
    ../src/provisioning_parser.c
)
target_include_directories(prov_seal_tests PRIVATE ../include)
target_link_libraries(prov_seal_tests PRIVATE OpenSSL::Crypto)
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

add_executable(http_auth_tests
    test_http_auth.c
    ../src/http_auth.c
)
target_include_directories(http_auth_tests PRIVATE ../include)
target_link_libraries(http_auth_tests PRIVATE OpenSSL::Crypto)
target_compile_options(http_auth_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME http_auth_tests COMMAND http_auth_tests)

# Runs under AddressSanitizer + UBSan: the previous unbounded snprintf
# accumulation in this code path overflowed the heap buffer, which ASan turns
# into an abort. The clamped rewrite must pass cleanly.
add_executable(credential_json_tests
    test_credential_json.c
    ../src/credential_json.c
)
target_include_directories(credential_json_tests PRIVATE ../include)
target_compile_options(credential_json_tests PRIVATE -Wall -Wextra -Werror
    -fsanitize=address,undefined -fno-omit-frame-pointer)
target_link_options(credential_json_tests PRIVATE -fsanitize=address,undefined)
add_test(NAME credential_json_tests COMMAND credential_json_tests)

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

add_executable(fp_id_alloc_tests
    test_fp_id_alloc.c
    ../src/fp_id_alloc.c
)
target_include_directories(fp_id_alloc_tests PRIVATE ../include)
target_compile_options(fp_id_alloc_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME fp_id_alloc_tests COMMAND fp_id_alloc_tests)

# The diagnostic ring is the only place field evidence from a failing scan
# survives a reboot, so the wire format is pinned byte-for-byte here.
add_executable(fp_diag_log_tests
    test_fp_diag_log.c
    ../src/fp_diag_log.c
)
target_include_directories(fp_diag_log_tests PRIVATE ../include)
target_compile_options(fp_diag_log_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME fp_diag_log_tests COMMAND fp_diag_log_tests)

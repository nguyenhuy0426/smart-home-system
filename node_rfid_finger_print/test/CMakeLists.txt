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

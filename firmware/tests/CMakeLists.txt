cmake_minimum_required(VERSION 3.16)

project(finger_gate_protocol_tests LANGUAGES C CXX)

enable_testing()

set(EVENT_JOURNAL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/event_journal")
set(DEVICE_TIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_time")
if(NOT EXISTS "${EVENT_JOURNAL_DIR}/CMakeLists.txt" OR NOT EXISTS "${DEVICE_TIME_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Shared components are missing. Run: git submodule update --init --recursive")
endif()
add_library(event_journal_core "${EVENT_JOURNAL_DIR}/src/store.cpp")
target_compile_features(event_journal_core PUBLIC cxx_std_17)
target_include_directories(event_journal_core PUBLIC "${EVENT_JOURNAL_DIR}/include")
add_library(device_time_core "${DEVICE_TIME_DIR}/src/time.cpp")
target_compile_features(device_time_core PUBLIC cxx_std_17)
target_include_directories(device_time_core PUBLIC "${DEVICE_TIME_DIR}/include")
link_libraries(event_journal_core device_time_core)

add_executable(r558s_protocol_test
    r558s_protocol_test.cpp
    ../main/r558s_protocol.cpp)

target_compile_features(r558s_protocol_test PRIVATE cxx_std_17)
target_include_directories(r558s_protocol_test PRIVATE ../main)

add_test(NAME r558s_protocol_test COMMAND r558s_protocol_test)

add_executable(finger_gate_model_test
    finger_gate_model_test.cpp
    ../main/finger_gate_model.cpp)

target_compile_features(finger_gate_model_test PRIVATE cxx_std_17)
target_include_directories(finger_gate_model_test PRIVATE ../main)

add_test(NAME finger_gate_model_test COMMAND finger_gate_model_test)

add_executable(user_store_test
    user_store_test.cpp
    ../main/finger_gate_model.cpp
    ../main/user_store.cpp)

target_compile_features(user_store_test PRIVATE cxx_std_17)
target_include_directories(user_store_test PRIVATE ../main)

add_test(NAME user_store_test COMMAND user_store_test)

add_executable(provisioning_state_test
    provisioning_state_test.cpp
    ../main/provisioning_state.cpp)

target_compile_features(provisioning_state_test PRIVATE cxx_std_17)
target_include_directories(provisioning_state_test PRIVATE ../main)

add_test(NAME provisioning_state_test COMMAND provisioning_state_test)

add_executable(config_store_test
    config_store_test.cpp
    ../main/config_store.cpp
    ../main/door_sensor.cpp
    ../main/time_service.cpp
    ../main/audit_events.cpp
    ../main/audit_event_format.cpp
    ../main/audit_store.cpp
    ../main/user_store.cpp
    ../main/finger_gate_model.cpp)

target_compile_features(config_store_test PRIVATE cxx_std_17)
target_include_directories(config_store_test PRIVATE ../main)

add_test(NAME config_store_test COMMAND config_store_test)

add_executable(indicator_test
    indicator_test.cpp
    ../main/indicator.cpp)

target_compile_features(indicator_test PRIVATE cxx_std_17)
target_include_directories(indicator_test PRIVATE ../main)

add_test(NAME indicator_test COMMAND indicator_test)

add_executable(gate_actuator_test gate_actuator_test.cpp ../main/gate_actuator.cpp)
target_compile_features(gate_actuator_test PRIVATE cxx_std_17)
target_include_directories(gate_actuator_test PRIVATE gate_actuator_fakes ../main)
add_test(NAME gate_actuator_test COMMAND gate_actuator_test)

add_executable(door_sensor_test door_sensor_test.cpp ../main/door_sensor.cpp ../main/config_store.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp ../main/user_store.cpp ../main/finger_gate_model.cpp)
target_compile_features(door_sensor_test PRIVATE cxx_std_17)
target_include_directories(door_sensor_test PRIVATE ../main)
add_test(NAME door_sensor_test COMMAND door_sensor_test)

set(ESP_IDF_SOURCE_PATH "$ENV{IDF_PATH}" CACHE PATH "ESP-IDF source for the production JSON parser")
if(NOT EXISTS "${ESP_IDF_SOURCE_PATH}/components/json/cJSON/cJSON.c")
    message(FATAL_ERROR "Set ESP_IDF_SOURCE_PATH or activate ESP-IDF before configuring host tests")
endif()
add_library(host_cjson STATIC "${ESP_IDF_SOURCE_PATH}/components/json/cJSON/cJSON.c")
target_include_directories(host_cjson PUBLIC "${ESP_IDF_SOURCE_PATH}/components/json/cJSON")
add_executable(api_router_test api_router_test.cpp ../main/api_router.cpp)
target_compile_features(api_router_test PRIVATE cxx_std_17)
target_include_directories(api_router_test PRIVATE ../main)
target_link_libraries(api_router_test PRIVATE host_cjson)
add_test(NAME api_router_test COMMAND api_router_test)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)

add_executable(auth_test
    auth_test.cpp
    ../main/auth.cpp
    ../main/auth_crypto.cpp
    ../main/user_store.cpp
    ../main/finger_gate_model.cpp)

target_compile_features(auth_test PRIVATE cxx_std_17)
target_include_directories(auth_test PRIVATE ../main)
target_link_libraries(auth_test PRIVATE OpenSSL::Crypto)
target_link_options(auth_test PRIVATE "-Wl,--wrap=RAND_bytes" "-Wl,--wrap=PKCS5_PBKDF2_HMAC")

add_test(NAME auth_test COMMAND auth_test)

add_executable(fingerprint_controller_test
    fingerprint_controller_test.cpp
    ../main/fingerprint_controller.cpp
    ../main/time_service.cpp
    ../main/audit_events.cpp
    ../main/audit_event_format.cpp
    ../main/audit_store.cpp
    ../main/user_store.cpp
    ../main/finger_gate_model.cpp)

target_compile_features(fingerprint_controller_test PRIVATE cxx_std_17)
target_include_directories(fingerprint_controller_test PRIVATE ../main)

add_test(NAME fingerprint_controller_test COMMAND fingerprint_controller_test)

add_executable(wifi_state_test wifi_state_test.cpp
    ../main/wifi_lifecycle.cpp ../main/wifi_event_gate.cpp
    ../main/config_store.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp ../main/user_store.cpp ../main/finger_gate_model.cpp)
target_sources(wifi_state_test PRIVATE ../main/door_sensor.cpp)
target_compile_features(wifi_state_test PRIVATE cxx_std_17)
target_include_directories(wifi_state_test PRIVATE ../main)
add_test(NAME wifi_state_test COMMAND wifi_state_test)

add_executable(audit_store_test audit_store_test.cpp ../main/audit_store.cpp)
target_compile_features(audit_store_test PRIVATE cxx_std_17)
target_include_directories(audit_store_test PRIVATE ../main)
add_test(NAME audit_store_test COMMAND audit_store_test)

add_executable(time_service_test time_service_test.cpp ../main/time_service.cpp)
target_compile_features(time_service_test PRIVATE cxx_std_17)
target_include_directories(time_service_test PRIVATE ../main)
add_test(NAME time_service_test COMMAND time_service_test)

add_executable(time_sntp_integration_test time_sntp_integration_test.cpp
    ../main/time_service.cpp "${DEVICE_TIME_DIR}/src/sntp_esp.cpp")
target_compile_features(time_sntp_integration_test PRIVATE cxx_std_17)
target_compile_definitions(time_sntp_integration_test PRIVATE ESP_PLATFORM)
target_include_directories(time_sntp_integration_test PRIVATE ../main "${DEVICE_TIME_DIR}/tests/fake_esp")
target_link_options(time_sntp_integration_test PRIVATE "-Wl,--wrap=gettimeofday")
add_test(NAME time_sntp_integration_test COMMAND time_sntp_integration_test)

add_executable(audit_events_test audit_events_test.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp)
target_compile_features(audit_events_test PRIVATE cxx_std_17)
target_include_directories(audit_events_test PRIVATE ../main)
add_test(NAME audit_events_test COMMAND audit_events_test)

add_executable(audit_event_format_test audit_event_format_test.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp)
target_compile_features(audit_event_format_test PRIVATE cxx_std_17)
target_include_directories(audit_event_format_test PRIVATE ../main)
add_test(NAME audit_event_format_test COMMAND audit_event_format_test)

add_executable(event_stream_test event_stream_test.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp)
target_compile_features(event_stream_test PRIVATE cxx_std_17)
target_include_directories(event_stream_test PRIVATE ../main)
add_test(NAME event_stream_test COMMAND event_stream_test)
add_executable(sse_session_test sse_session_test.cpp ../main/sse_session_state.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp)
target_compile_features(sse_session_test PRIVATE cxx_std_17)
target_include_directories(sse_session_test PRIVATE ../main)
target_compile_definitions(sse_session_test PRIVATE FG_HTTP_SERVER_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/../main/http_server.cpp")
add_test(NAME sse_session_test COMMAND sse_session_test)
set_tests_properties(audit_events_test event_stream_test PROPERTIES TIMEOUT 20)

add_executable(hub_auth_test
    hub_auth_test.cpp
    ../main/hub_auth.cpp
    ../main/auth_crypto.cpp
    ../main/user_store.cpp
    ../main/finger_gate_model.cpp)
target_compile_features(hub_auth_test PRIVATE cxx_std_17)
target_include_directories(hub_auth_test PRIVATE ../main)
target_link_libraries(hub_auth_test PRIVATE OpenSSL::Crypto)
add_test(NAME hub_auth_test COMMAND hub_auth_test)

add_executable(ota_transaction_test ota_transaction_test.cpp ../main/ota_transaction.cpp)
target_compile_features(ota_transaction_test PRIVATE cxx_std_17)
target_include_directories(ota_transaction_test PRIVATE ../main)
add_test(NAME ota_transaction_test COMMAND ota_transaction_test)

add_executable(ota_network_lease_test ota_network_lease_test.cpp)
target_compile_features(ota_network_lease_test PRIVATE cxx_std_17)
target_include_directories(ota_network_lease_test PRIVATE ../main)
add_test(NAME ota_network_lease_test COMMAND ota_network_lease_test)

add_executable(ota_journal_test ota_journal_test.cpp ../main/ota_journal.cpp ../main/user_store.cpp ../main/finger_gate_model.cpp)
target_compile_features(ota_journal_test PRIVATE cxx_std_17)
target_include_directories(ota_journal_test PRIVATE ../main)
add_test(NAME ota_journal_test COMMAND ota_journal_test)

add_executable(ota_recovery_test ota_recovery_test.cpp ../main/ota_recovery.cpp ../main/ota_journal.cpp
    ../main/user_store.cpp ../main/finger_gate_model.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp
    ../main/audit_store.cpp ../main/time_service.cpp)
target_compile_features(ota_recovery_test PRIVATE cxx_std_17)
target_include_directories(ota_recovery_test PRIVATE ../main)
add_test(NAME ota_recovery_test COMMAND ota_recovery_test)

add_executable(ota_boot_health_test ota_boot_health_test.cpp ../main/ota_boot_health.cpp)
target_compile_features(ota_boot_health_test PRIVATE cxx_std_17)
target_include_directories(ota_boot_health_test PRIVATE ../main)
add_test(NAME ota_boot_health_test COMMAND ota_boot_health_test)

find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
    add_test(NAME web_network_test COMMAND "${NODE_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/web_network_test.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/../web/index.html")
endif()

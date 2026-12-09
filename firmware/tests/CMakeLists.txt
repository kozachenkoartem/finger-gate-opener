cmake_minimum_required(VERSION 3.16)

project(finger_gate_protocol_tests LANGUAGES C CXX)

enable_testing()

set(ESP_IDF_SOURCE_PATH "$ENV{IDF_PATH}" CACHE PATH "ESP-IDF source for the production JSON parser")
if(NOT EXISTS "${ESP_IDF_SOURCE_PATH}/components/json/cJSON/cJSON.c")
    message(FATAL_ERROR "Set ESP_IDF_SOURCE_PATH or activate ESP-IDF before configuring host tests")
endif()

set(EVENT_JOURNAL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/event_journal")
set(DEVICE_TIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_time")
set(DEVICE_NETWORK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_network")
set(DEVICE_AUTH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_auth")
set(DEVICE_OTA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_ota")
set(DEVICE_STORAGE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_storage")
set(DEVICE_WEB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_web")
if(NOT EXISTS "${EVENT_JOURNAL_DIR}/CMakeLists.txt" OR NOT EXISTS "${DEVICE_TIME_DIR}/CMakeLists.txt" OR
   NOT EXISTS "${DEVICE_NETWORK_DIR}/CMakeLists.txt" OR NOT EXISTS "${DEVICE_AUTH_DIR}/CMakeLists.txt" OR
   NOT EXISTS "${DEVICE_OTA_DIR}/CMakeLists.txt" OR NOT EXISTS "${DEVICE_STORAGE_DIR}/CMakeLists.txt" OR
   NOT EXISTS "${DEVICE_WEB_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Shared components are missing. Run: git submodule update --init --recursive")
endif()
add_library(event_journal_core "${EVENT_JOURNAL_DIR}/src/store.cpp" "${EVENT_JOURNAL_DIR}/src/codec.cpp")
target_compile_features(event_journal_core PUBLIC cxx_std_17)
target_include_directories(event_journal_core PUBLIC "${EVENT_JOURNAL_DIR}/include")
add_library(device_time_core "${DEVICE_TIME_DIR}/src/time.cpp")
target_compile_features(device_time_core PUBLIC cxx_std_17)
target_include_directories(device_time_core PUBLIC "${DEVICE_TIME_DIR}/include")
add_library(device_network_core "${DEVICE_NETWORK_DIR}/src/wifi_lifecycle.cpp" "${DEVICE_NETWORK_DIR}/src/wifi_event_gate.cpp" "${DEVICE_NETWORK_DIR}/src/persistent_settings.cpp")
target_compile_features(device_network_core PUBLIC cxx_std_17)
target_include_directories(device_network_core PUBLIC "${DEVICE_NETWORK_DIR}/include" "${DEVICE_STORAGE_DIR}/include")
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
add_library(device_auth_core "${DEVICE_AUTH_DIR}/src/secure_random_host.cpp"
    "${DEVICE_AUTH_DIR}/src/crypto.cpp" "${DEVICE_AUTH_DIR}/src/service.cpp")
target_compile_features(device_auth_core PUBLIC cxx_std_17)
target_include_directories(device_auth_core PUBLIC "${DEVICE_AUTH_DIR}/include")
target_link_libraries(device_auth_core PUBLIC OpenSSL::Crypto)
add_library(device_ota_core "${DEVICE_OTA_DIR}/src/transaction.cpp" "${DEVICE_OTA_DIR}/src/boot_health.cpp" "${DEVICE_OTA_DIR}/src/journal.cpp" "${DEVICE_OTA_DIR}/src/recovery.cpp")
target_compile_features(device_ota_core PUBLIC cxx_std_17)
target_include_directories(device_ota_core PUBLIC "${DEVICE_OTA_DIR}/include")
add_library(device_storage_core INTERFACE)
target_include_directories(device_storage_core INTERFACE "${DEVICE_STORAGE_DIR}/include")
add_library(device_web_core "${DEVICE_WEB_DIR}/src/ota_upload.cpp" "${DEVICE_WEB_DIR}/src/json.cpp" "${DEVICE_WEB_DIR}/src/journal.cpp" "${DEVICE_WEB_DIR}/src/auth_http.cpp" "${DEVICE_WEB_DIR}/src/network_http.cpp" "${DEVICE_WEB_DIR}/src/settings_http.cpp" "${DEVICE_WEB_DIR}/src/restart_esp.cpp")
target_compile_features(device_web_core PUBLIC cxx_std_17)
target_include_directories(device_web_core PUBLIC "${DEVICE_WEB_DIR}/include" PRIVATE http_fakes "${DEVICE_NETWORK_DIR}/tests/fake_esp")
target_include_directories(device_web_core PRIVATE "${ESP_IDF_SOURCE_PATH}/components/json/cJSON")
target_link_libraries(device_web_core PUBLIC device_ota_core device_auth_core device_network_core)
link_libraries(event_journal_core device_time_core device_network_core device_auth_core device_ota_core device_storage_core device_web_core)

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
    ../main/mqtt_settings.cpp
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

add_executable(mqtt_settings_test mqtt_settings_test.cpp ../main/mqtt_settings.cpp ../main/config_store.cpp)
target_compile_features(mqtt_settings_test PRIVATE cxx_std_17)
target_include_directories(mqtt_settings_test PRIVATE ../main)
add_test(NAME mqtt_settings_test COMMAND mqtt_settings_test)

add_executable(indicator_test
    indicator_test.cpp
    ../main/indicator.cpp)

target_compile_features(indicator_test PRIVATE cxx_std_17)
target_include_directories(indicator_test PRIVATE ../main)

add_test(NAME indicator_test COMMAND indicator_test)

add_executable(network_indicator_adapter_test network_indicator_adapter_test.cpp)
target_compile_features(network_indicator_adapter_test PRIVATE cxx_std_17)
target_include_directories(network_indicator_adapter_test PRIVATE ../main)
add_test(NAME network_indicator_adapter_test COMMAND network_indicator_adapter_test)

add_executable(gate_actuator_test gate_actuator_test.cpp ../main/gate_actuator.cpp)
target_compile_features(gate_actuator_test PRIVATE cxx_std_17)
target_include_directories(gate_actuator_test PRIVATE gate_actuator_fakes ../main)
add_test(NAME gate_actuator_test COMMAND gate_actuator_test)

add_executable(door_sensor_test door_sensor_test.cpp ../main/door_sensor.cpp ../main/config_store.cpp ../main/mqtt_settings.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp ../main/user_store.cpp ../main/finger_gate_model.cpp)
target_compile_features(door_sensor_test PRIVATE cxx_std_17)
target_include_directories(door_sensor_test PRIVATE ../main)
add_test(NAME door_sensor_test COMMAND door_sensor_test)

add_library(host_cjson STATIC "${ESP_IDF_SOURCE_PATH}/components/json/cJSON/cJSON.c")
target_include_directories(host_cjson PUBLIC "${ESP_IDF_SOURCE_PATH}/components/json/cJSON")
target_link_libraries(device_web_core PUBLIC host_cjson)
add_executable(api_router_test api_router_test.cpp ../main/api_router.cpp)
target_compile_features(api_router_test PRIVATE cxx_std_17)
target_include_directories(api_router_test PRIVATE ../main)
target_link_libraries(api_router_test PRIVATE host_cjson)
add_test(NAME api_router_test COMMAND api_router_test)

add_executable(network_provisioning_integration_test network_provisioning_integration_test.cpp
    ../main/provisioning.cpp ../main/config_store.cpp ../main/mqtt_settings.cpp ../main/user_store.cpp ../main/finger_gate_model.cpp
    ../main/api_router.cpp
    "${DEVICE_NETWORK_DIR}/src/owner.cpp" "${DEVICE_NETWORK_DIR}/tests/fake_esp/fake_network.cpp")
target_compile_features(network_provisioning_integration_test PRIVATE cxx_std_17)
target_include_directories(network_provisioning_integration_test PRIVATE ../main network_fakes "${DEVICE_NETWORK_DIR}/tests/fake_esp")
find_package(Threads REQUIRED)
target_link_libraries(network_provisioning_integration_test PRIVATE host_cjson Threads::Threads)
add_test(NAME network_provisioning_integration_test COMMAND network_provisioning_integration_test)

add_library(http_host_support OBJECT ../main/door_sensor.cpp ../main/audit_store.cpp ../main/hub_auth.cpp)
target_compile_features(http_host_support PRIVATE cxx_std_17)
target_include_directories(http_host_support PRIVATE ../main)
target_link_libraries(http_host_support PRIVATE event_journal_core device_time_core device_network_core device_auth_core)

function(add_http_server_integration_test name transport)
    set(sources http_server_integration_test.cpp ../main/http_server.cpp
        ../main/auth.cpp ../main/api_router.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp
        ../main/user_store.cpp ../main/finger_gate_model.cpp ../main/config_store.cpp ../main/ota_journal.cpp
        ../main/ota_target_esp.cpp ../main/ota_restart_coordinator.cpp ../main/ota_restart_safety.cpp
        ../main/mqtt_settings.cpp
        ../main/mqtt_settings_restart.cpp
        "${DEVICE_OTA_DIR}/src/target_esp.cpp" $<TARGET_OBJECTS:http_host_support>)
    if(transport STREQUAL "MQTT")
    elseif(transport STREQUAL "SSE")
        list(APPEND sources ../main/sse_session_state.cpp ../main/sse_transport_adapter.cpp)
    endif()
    add_executable(${name} ${sources})
    target_compile_features(${name} PRIVATE cxx_std_17)
    target_compile_definitions(${name} PRIVATE ESP_PLATFORM CONFIG_FG_EVENT_TRANSPORT_${transport})
    target_compile_options(${name} PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(${name} PRIVATE -Wl,--gc-sections)
    target_include_directories(${name} PRIVATE http_fakes "${DEVICE_NETWORK_DIR}/tests/fake_esp"
        "${DEVICE_OTA_DIR}/tests/fake_esp" ../main)
    target_link_libraries(${name} PRIVATE host_cjson Threads::Threads OpenSSL::Crypto)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_http_server_integration_test(http_server_integration_test SSE)
add_http_server_integration_test(http_server_mqtt_integration_test MQTT)
add_http_server_integration_test(http_server_none_integration_test NONE)

add_executable(auth_test
    auth_test.cpp
    ../main/auth.cpp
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
    ../main/config_store.cpp ../main/mqtt_settings.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp ../main/user_store.cpp ../main/finger_gate_model.cpp)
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

add_executable(mqtt_transport_test mqtt_transport_test.cpp
    ../main/mqtt_transport.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp ../main/time_service.cpp)
target_compile_features(mqtt_transport_test PRIVATE cxx_std_17)
target_include_directories(mqtt_transport_test PRIVATE ../main "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_mqtt/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_mqtt/tests/fake_esp")
target_sources(mqtt_transport_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../shared/esp-device-components/components/device_mqtt/src/client.cpp")
add_test(NAME mqtt_transport_test COMMAND mqtt_transport_test)

add_executable(event_stream_test event_stream_test.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp)
target_compile_features(event_stream_test PRIVATE cxx_std_17)
target_include_directories(event_stream_test PRIVATE ../main)
add_test(NAME event_stream_test COMMAND event_stream_test)
add_executable(sse_session_test sse_session_test.cpp ../main/sse_session_state.cpp ../main/time_service.cpp ../main/audit_events.cpp ../main/audit_event_format.cpp ../main/audit_store.cpp)
target_compile_features(sse_session_test PRIVATE cxx_std_17)
target_include_directories(sse_session_test PRIVATE ../main)
target_compile_definitions(sse_session_test PRIVATE FG_SSE_ADAPTER_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/../main/sse_transport_adapter.cpp")
add_test(NAME sse_session_test COMMAND sse_session_test)
set_tests_properties(audit_events_test event_stream_test PROPERTIES TIMEOUT 20)

add_executable(hub_auth_test
    hub_auth_test.cpp
    ../main/hub_auth.cpp
    ../main/user_store.cpp
    ../main/finger_gate_model.cpp)
target_compile_features(hub_auth_test PRIVATE cxx_std_17)
target_include_directories(hub_auth_test PRIVATE ../main)
target_link_libraries(hub_auth_test PRIVATE OpenSSL::Crypto)
add_test(NAME hub_auth_test COMMAND hub_auth_test)

add_executable(ota_transaction_test ota_transaction_test.cpp)
target_compile_features(ota_transaction_test PRIVATE cxx_std_17)
target_include_directories(ota_transaction_test PRIVATE ../main)
add_test(NAME ota_transaction_test COMMAND ota_transaction_test)

add_executable(ota_restart_coordinator_test ota_restart_coordinator_test.cpp ../main/ota_restart_coordinator.cpp)
target_compile_features(ota_restart_coordinator_test PRIVATE cxx_std_17)
target_include_directories(ota_restart_coordinator_test PRIVATE ../main "${DEVICE_OTA_DIR}/tests/fake_esp")
add_test(NAME ota_restart_coordinator_test COMMAND ota_restart_coordinator_test)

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

add_executable(ota_boot_health_test ota_boot_health_test.cpp)
target_compile_features(ota_boot_health_test PRIVATE cxx_std_17)
target_include_directories(ota_boot_health_test PRIVATE ../main)
add_test(NAME ota_boot_health_test COMMAND ota_boot_health_test)

find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
    add_test(NAME finger_gate_extension_test COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/finger_gate_extension_test.mjs")
    add_test(NAME web_network_test COMMAND "${NODE_EXECUTABLE}"
        "${DEVICE_WEB_DIR}/tests/page_test.mjs")
    add_test(NAME web_style_test COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/web_style_test.mjs"
        "${DEVICE_WEB_DIR}/web/device_management.html" "${DEVICE_WEB_DIR}/web/device_style.css")
endif()

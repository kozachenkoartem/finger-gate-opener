set(FG_TRANSPORT_SRCS)
set(FG_TRANSPORT_REQUIRES)
if(CONFIG_FG_EVENT_TRANSPORT_MQTT)
    list(APPEND FG_TRANSPORT_SRCS "mqtt_transport.cpp")
    list(APPEND FG_TRANSPORT_REQUIRES mqtt device_mqtt)
elseif(CONFIG_FG_EVENT_TRANSPORT_SSE)
    list(APPEND FG_TRANSPORT_SRCS "sse_session_state.cpp" "sse_transport_adapter.cpp")
endif()

idf_component_register(SRCS "main.cpp"
                             "finger_gate_model.cpp"
                              "audit_events.cpp"
                              "audit_event_format.cpp"
                               "audit_store.cpp"
                               "time_service.cpp"
                               "ota_journal.cpp"
                               "ota_recovery.cpp"
                               "ota_boot_guard.cpp"
                                "ota_restart_safety.cpp"
                                "ota_restart_coordinator.cpp"
                                "mqtt_settings.cpp"
                                "mqtt_settings_restart.cpp"
                               "ota_target_esp.cpp"
                             "auth.cpp"
                              "hub_auth.cpp"
                              "api_router.cpp"
                              "http_server.cpp"
                              "tls_identity.cpp"
                              "config_store.cpp"
                              ${FG_TRANSPORT_SRCS}
                             "fingerprint_task.cpp"
                               "fingerprint_controller.cpp"
                               "gate_actuator.cpp"
                               "door_sensor.cpp"
                             "indicator.cpp"
                             "provisioning.cpp"
                             "provisioning_state.cpp"
                             "user_store.cpp"
                             "r558s_driver.cpp"
                             "r558s_protocol.cpp"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_gpio esp_driver_uart esp_driver_gptimer esp_timer esp_hw_support
                                 nvs_flash esp_event esp_netif esp_wifi esp_http_server esp_partition
                                    esp_https_server mdns mbedtls json app_update event_journal device_time device_network device_auth device_ota device_storage device_tls device_web ${FG_TRANSPORT_REQUIRES}
                        EMBED_TXTFILES "../web/finger_gate_extension.js")

target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17)

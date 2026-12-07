cmake_minimum_required(VERSION 3.16)

set(FG_EVENT_TRANSPORT "MQTT" CACHE STRING "Finger Gate event transport")
set_property(CACHE FG_EVENT_TRANSPORT PROPERTY STRINGS MQTT SSE NONE)
set(FG_EVENT_TRANSPORT_VALUES MQTT SSE NONE)

if(NOT FG_EVENT_TRANSPORT IN_LIST FG_EVENT_TRANSPORT_VALUES)
    message(FATAL_ERROR "FG_EVENT_TRANSPORT must be MQTT, SSE, or NONE")
endif()

if(NOT DEFINED SDKCONFIG_DEFAULTS)
    if(DEFINED ENV{SDKCONFIG_DEFAULTS})
        set(SDKCONFIG_DEFAULTS "$ENV{SDKCONFIG_DEFAULTS}")
    else()
        set(SDKCONFIG_DEFAULTS sdkconfig.defaults)
    endif()
endif()

if(FG_EVENT_TRANSPORT STREQUAL "MQTT")
    list(FIND SDKCONFIG_DEFAULTS sdkconfig.defaults.mqtt fg_mqtt_defaults_index)
    if(fg_mqtt_defaults_index EQUAL -1)
        list(APPEND SDKCONFIG_DEFAULTS sdkconfig.defaults.mqtt)
    endif()
endif()

set(SHARED_COMPONENTS_DIR "${CMAKE_CURRENT_LIST_DIR}/shared/esp-device-components/components")
set(FG_SHARED_COMPONENTS
    event_journal
    device_time
    device_network
    device_auth
    device_ota
    device_storage
    device_tls
    device_web)

if(FG_EVENT_TRANSPORT STREQUAL "MQTT")
    list(APPEND FG_SHARED_COMPONENTS device_mqtt)
endif()

foreach(component IN LISTS FG_SHARED_COMPONENTS)
    set(component_dir "${SHARED_COMPONENTS_DIR}/${component}")
    if(NOT EXISTS "${component_dir}/CMakeLists.txt")
        message(FATAL_ERROR "Shared component ${component} is missing. Run: git submodule update --init --recursive")
    endif()
    list(APPEND EXTRA_COMPONENT_DIRS "${component_dir}")
endforeach()

set(COMPONENTS main)
if(FG_EVENT_TRANSPORT STREQUAL "MQTT")
    list(APPEND COMPONENTS device_mqtt)
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(finger_gate_opener)

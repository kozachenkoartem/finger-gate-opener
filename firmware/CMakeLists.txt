cmake_minimum_required(VERSION 3.16)

set(SHARED_COMPONENTS_DIR "${CMAKE_CURRENT_LIST_DIR}/shared/esp-device-components/components")
if(NOT EXISTS "${SHARED_COMPONENTS_DIR}/event_journal/CMakeLists.txt" OR
   NOT EXISTS "${SHARED_COMPONENTS_DIR}/device_time/CMakeLists.txt" OR
   NOT EXISTS "${SHARED_COMPONENTS_DIR}/device_network/CMakeLists.txt" OR
   NOT EXISTS "${SHARED_COMPONENTS_DIR}/device_auth/CMakeLists.txt" OR
   NOT EXISTS "${SHARED_COMPONENTS_DIR}/device_ota/CMakeLists.txt" OR
   NOT EXISTS "${SHARED_COMPONENTS_DIR}/device_storage/CMakeLists.txt" OR
   NOT EXISTS "${SHARED_COMPONENTS_DIR}/device_tls/CMakeLists.txt" OR
   NOT EXISTS "${SHARED_COMPONENTS_DIR}/device_web/CMakeLists.txt")
    message(FATAL_ERROR "Shared components are missing. Run: git submodule update --init --recursive")
endif()
list(APPEND EXTRA_COMPONENT_DIRS "${SHARED_COMPONENTS_DIR}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(finger_gate_opener)

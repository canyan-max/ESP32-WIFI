# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# "Trim" the build. Include the minimal set of components, main, and anything it depends on.
idf_build_set_property(MINIMAL_BUILD ON)

# Use the firmware header as the source for ESP-IDF's application metadata.
set(firmware_version_header "${CMAKE_CURRENT_LIST_DIR}/main/firmware_version.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${firmware_version_header}")
file(STRINGS "${firmware_version_header}" firmware_version_define
     REGEX "^#define[ \t]+ESP_FW_VERSION[ \t]+" LIMIT_COUNT 1)
if(NOT firmware_version_define MATCHES "\"([^\"]+)\"")
    message(FATAL_ERROR "Missing ESP_FW_VERSION in main/firmware_version.h")
endif()
set(PROJECT_VER "${CMAKE_MATCH_1}")

project(esp_test)

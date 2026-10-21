cmake_minimum_required(VERSION 3.16)
# Firmware version: shown in the app and checked by OTA. Bump it for every release.
if(NOT DEFINED PROJECT_VER)
    set(PROJECT_VER "0.9.2")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(pump_controller)

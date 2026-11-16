cmake_minimum_required(VERSION 3.16)
# Tears Of Rapture modular firmware: one program, the board's job comes from its preset
# (pins, signals, LED effects, modules). Shown in the app and checked by OTA.
if(NOT DEFINED PROJECT_VER)
    set(PROJECT_VER "1.0.12")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(rapture)

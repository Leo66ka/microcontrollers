# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "/Users/lev/esp/esp-idf-v5.5.6/components/ulp/cmake")
  file(MAKE_DIRECTORY "/Users/lev/esp/esp-idf-v5.5.6/components/ulp/cmake")
endif()
file(MAKE_DIRECTORY
  "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main"
  "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main-prefix"
  "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main-prefix/tmp"
  "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp"
  "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main-prefix/src"
  "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/Users/lev/Documents/Microcontrollers/lolin-s2-mini-main/pump_controller/build_esp32s3/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp${cfgdir}") # cfgdir has leading slash
endif()

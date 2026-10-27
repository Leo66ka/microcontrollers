# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.5)

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "C:/esp/v5.5.6/esp-idf/components/ulp/cmake")
  file(MAKE_DIRECTORY "C:/esp/v5.5.6/esp-idf/components/ulp/cmake")
endif()
file(MAKE_DIRECTORY
  "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main"
  "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main-prefix"
  "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main-prefix/tmp"
  "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp"
  "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main-prefix/src"
  "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "D:/VS CODE PROJECTS/ESP32/Microcontrollers/lolin-s2-mini-main/rapture/build_esp32s2/esp-idf/main/ulp_main-prefix/src/ulp_main-stamp${cfgdir}") # cfgdir has leading slash
endif()

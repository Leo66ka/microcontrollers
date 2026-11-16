# One firmware for ESP32, ESP32-S2, S3, C3 and C6. What a board does comes from its preset.
set(srcs "main.c" "settings.c" "store.c" "cfg.c" "io.c" "sig.c" "fx.c" "font.c"
         "migrate.c" "mod.c" "mod_inverter.c" "mod_catalog.c" "inverter.c"
         "tg.c" "cloud.c" "hw.c" "link.c" "mod_drv.c" "mod_sense.c" "mod_act.c" "mod_input.c"
         "mod_proto.c" "mod_time.c" "mod_logic.c" "mod_bus.c" "api.c" "net.c" "serial_api.c"
         "ssd1306.c" "ota.c" "display.c" "clock.c" "board.c" "health.c" "mod_ulpsq.c" "mod_triac.c" "ble.c" "mod_lcd.c")
set(reqs esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_uart esp_wifi esp_netif
         esp_http_server nvs_flash json esp_timer app_update esp_adc mbedtls spi_flash esp_http_client esp-tls
         esp_driver_pcnt esp_driver_gptimer esp_driver_rmt driver)

# S2 / S3: the pump guard runs in the ULP-RISC-V coprocessor; USB is our own TinyUSB port.
# ESP32: ULP-FSM with the watchdog and the square wave only (no pump guard);
#        logs + API on UART0 through the board's USB-UART bridge.
# C3 / C6: no such ULP (pump_guard says so); USB is the built-in USB-Serial-JTAG.
if(IDF_TARGET STREQUAL "esp32s2" OR IDF_TARGET STREQUAL "esp32s3")
    list(APPEND srcs "mod_pump.c" "ulp_link.c")
    list(APPEND reqs ulp)
    set(with_ulp 1)
elseif(IDF_TARGET STREQUAL "esp32")
    list(APPEND srcs "mod_pump_none.c" "ulp_link_fsm.c")
    list(APPEND reqs ulp)
    set(with_ulp_fsm 1)
else()
    list(APPEND srcs "mod_pump_none.c")
    list(APPEND reqs esp_driver_usb_serial_jtag)
endif()

# Bluetooth LE link to the app (main/ble.c): every chip but the S2, which has no Bluetooth
if(NOT IDF_TARGET STREQUAL "esp32s2")
    list(APPEND reqs bt)
endif()

# drv_catalog.json goes into the firmware without spaces and indents (-15 KB):
# the C6 with Bluetooth barely fits its 1.5 MB app slot. Same JSON for the app.
set(catalog_src "${CMAKE_CURRENT_LIST_DIR}/drv_catalog.json")
set(catalog_min "${CMAKE_CURRENT_BINARY_DIR}/drv_catalog.json")
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    idf_build_get_property(python PYTHON)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${catalog_src}")
    execute_process(
        COMMAND "${python}" -c "import json,sys; d=json.load(open(sys.argv[1],encoding='utf-8')); open(sys.argv[2],'w',encoding='utf-8',newline='').write(json.dumps(d,ensure_ascii=False,separators=(',',':')))" "${catalog_src}" "${catalog_min}"
        RESULT_VARIABLE catalog_rc)
    if(NOT catalog_rc EQUAL 0)
        message(FATAL_ERROR "drv_catalog.json is not valid JSON")
    endif()
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "."
                       EMBED_TXTFILES "preset.json" "${catalog_min}"
                       REQUIRES ${reqs})

if(with_ulp)
    # ULP-RISC-V program of the pump_guard module
    set(ulp_app_name ulp_${COMPONENT_NAME})
    set(ulp_riscv_sources "ulp/main.c")
    set(ulp_exp_dep_srcs "ulp_link.c")
    ulp_embed_binary(${ulp_app_name} "${ulp_riscv_sources}" "${ulp_exp_dep_srcs}")
endif()

if(with_ulp_fsm)
    # ULP-FSM program: main-CPU watchdog + square wave (assembly)
    set(ulp_app_name ulp_${COMPONENT_NAME})
    set(ulp_s_sources "ulp_fsm/main.S")
    set(ulp_exp_dep_srcs "ulp_link_fsm.c")
    ulp_embed_binary(${ulp_app_name} "${ulp_s_sources}" "${ulp_exp_dep_srcs}")
endif()

if(TOR_TEST_NO_WIFI)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TOR_TEST_NO_WIFI=1)
endif()

# snprintf into fixed fields cuts long texts on purpose
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)

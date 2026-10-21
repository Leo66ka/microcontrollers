idf_component_register(SRCS "main.c" "ulp_link.c" "settings.c" "api.c" "net.c" "serial_api.c" "ssd1306.c" "ota.c" "display.c" "clock.c" "analog.c" "board.c"
                       INCLUDE_DIRS "."
                       # ulp must be in REQUIRES (not PRIV_REQUIRES), otherwise the ULP build cannot find its headers
                       REQUIRES ulp esp_driver_gpio esp_driver_i2c esp_wifi esp_netif esp_http_server nvs_flash json esp_timer app_update esp_adc mbedtls)

# ULP-RISC-V program
set(ulp_app_name ulp_${COMPONENT_NAME})
set(ulp_riscv_sources "ulp/main.c")
set(ulp_exp_dep_srcs "ulp_link.c")
ulp_embed_binary(${ulp_app_name} "${ulp_riscv_sources}" "${ulp_exp_dep_srcs}")

# Test hook for the OTA rollback check: idf.py -DTOR_TEST_NO_WIFI=1 build
# produces firmware that never joins Wi-Fi, so the controller must roll back.
if(TOR_TEST_NO_WIFI)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TOR_TEST_NO_WIFI=1)
endif()

idf_component_register(SRCS "main.c" "zap.c" "settings.c" "api.c" "net.c" "serial_api.c" "ssd1306.c" "ota.c" "display.c" "clock.c" "analog.c" "inverter.c" "board.c" "pins.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_gpio esp_driver_i2c esp_wifi esp_netif esp_http_server nvs_flash json esp_timer app_update esp_adc mbedtls esp_driver_uart)

# Test hook for the OTA rollback check: idf.py -DTOR_TEST_NO_WIFI=1 build
if(TOR_TEST_NO_WIFI)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TOR_TEST_NO_WIFI=1)
endif()

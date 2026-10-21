idf_component_register(SRCS "main.c" "settings.c" "store.c" "cfg.c" "io.c" "sig.c" "fx.c" "font.c"
                            "api.c" "net.c" "serial_api.c" "ssd1306.c" "ota.c" "display.c" "clock.c" "board.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_uart esp_wifi esp_netif
                                esp_http_server nvs_flash json esp_timer app_update esp_adc mbedtls spi_flash)

if(TOR_TEST_NO_WIFI)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TOR_TEST_NO_WIFI=1)
endif()

idf_component_register(SRCS "main.c" "settings.c" "store.c" "cfg.c" "io.c" "sig.c" "fx.c" "font.c"
                            "migrate.c" "mod.c" "mod_pump.c" "mod_inverter.c" "mod_catalog.c" "ulp_link.c" "inverter.c"
                            "tg.c" "cloud.c" "hw.c" "link.c" "mod_drv.c" "mod_sense.c" "mod_act.c" "mod_input.c" "mod_proto.c" "mod_time.c" "mod_logic.c" "api.c" "net.c" "serial_api.c" "ssd1306.c" "ota.c" "display.c" "clock.c" "board.c"
                       INCLUDE_DIRS "."
                       EMBED_TXTFILES "preset.json" "drv_catalog.json"
                       REQUIRES ulp esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_uart esp_wifi esp_netif
                                esp_http_server nvs_flash json esp_timer app_update esp_adc mbedtls spi_flash esp_http_client esp-tls
                                esp_driver_pcnt esp_driver_gptimer esp_driver_rmt driver)

# ULP-RISC-V program of the pump_guard module
set(ulp_app_name ulp_${COMPONENT_NAME})
set(ulp_riscv_sources "ulp/main.c")
set(ulp_exp_dep_srcs "ulp_link.c")
ulp_embed_binary(${ulp_app_name} "${ulp_riscv_sources}" "${ulp_exp_dep_srcs}")

if(TOR_TEST_NO_WIFI)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TOR_TEST_NO_WIFI=1)
endif()

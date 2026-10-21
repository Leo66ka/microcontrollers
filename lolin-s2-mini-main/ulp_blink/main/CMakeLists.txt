idf_component_register(SRCS "main.c" "ssd1306.c"
                       INCLUDE_DIRS ""
                       REQUIRES ulp esp_driver_gpio esp_driver_i2c)
# Note: ulp must be in REQUIRES (not PRIV_REQUIRES), otherwise the ULP build
# cannot find ulp_riscv.h. For ESP-IDF older than 5.3 replace esp_driver_gpio and esp_driver_i2c with driver

# ULP-RISC-V program
set(ulp_app_name ulp_${COMPONENT_NAME})
set(ulp_riscv_sources "ulp/main.c")
set(ulp_exp_dep_srcs "main.c")

ulp_embed_binary(${ulp_app_name} "${ulp_riscv_sources}" "${ulp_exp_dep_srcs}")

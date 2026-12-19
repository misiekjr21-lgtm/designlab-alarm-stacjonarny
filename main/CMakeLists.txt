idf_component_register(
    SRCS "alarm_main.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_i2c esp_driver_gpio esp_timer esp_rom nvs_flash esp_hw_support
)

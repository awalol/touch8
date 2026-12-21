idf_component_register(
    SRCS "touch8.c" "display.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES wt_bsp esp_driver_gpio esp_hal_lcd esp_lcd esp_hw_support esp_timer esp_rom
)

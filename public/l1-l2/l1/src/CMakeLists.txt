# В эту папку можно добавить файлы этапа L2: они попадут в сборку автоматически.
idf_component_register(
    SRC_DIRS "."
    INCLUDE_DIRS "." "../../common"
    PRIV_REQUIRES esp_driver_spi esp_driver_gpio esp_driver_uart esp_timer freertos
)

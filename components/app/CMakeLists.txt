# components/app/CMakeLists.txt
idf_component_register(
    SRCS "src/app.c" "src/app_plays.c" "src/cityfm.c"
    INCLUDE_DIRS "include"
    REQUIRES xiaozhi ports services presentation platform_esp32 esp_timer esp_app_format esp_hw_support
    PRIV_REQUIRES spi_flash app_update bootloader_support esp_http_client esp_audio_codec mbedtls)

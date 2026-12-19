idf_component_register(
    SRCS "main.cpp" "hw.cpp" "kbd.cpp" "touch.cpp" "splash.cpp" "words.cpp" "console.c" "net_words.c" "wx.c" "sched.c" "alerts.c" "r8_parse.c" "attn.c" "snd.cpp" "quake.c" "quake_parse.c" "face.cpp"
    INCLUDE_DIRS "." "../assets/generated"
    REQUIRES forth driver esp_driver_i2s esp_timer esp_system esp_hw_support fatfs sdmmc vfs heap app_update nvs_flash esp_wifi esp_netif esp_event esp_http_client esp-tls mbedtls json
)

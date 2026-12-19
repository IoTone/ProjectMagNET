idf_component_register(
    SRCS "main.cpp" "hw.cpp" "kbd.cpp" "touch.cpp" "splash.cpp" "words.cpp" "console.c"
    INCLUDE_DIRS "." "../assets/generated"
    REQUIRES forth driver esp_timer esp_system esp_hw_support fatfs sdmmc vfs heap app_update
)

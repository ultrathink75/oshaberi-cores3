idf_component_register(
    SRCS "main.cpp" "Audio.cpp" "Bus.cpp" "Camera.cpp" "Clock.cpp" "Consent.cpp" "Cost.cpp"
        "Echo.cpp" "History.cpp" "Photo.cpp" "Power.cpp" "Prompt.cpp"
        "Load.cpp" "QrReader.cpp" "Screen.cpp" "Settings.cpp" "SettingsPage.cpp" "Sound.cpp" "Talk.cpp"
        "Timer.cpp" "Tools.cpp" "Ui.cpp" "Video.cpp" "Wifi.cpp" "WifiCode.cpp"
        "WifiPages.cpp"
        "noto_sans_jp.c" "camera_icons.c"
    INCLUDE_DIRS "." "../../m5stack/main" "../../stackchan/main" "../../common"
    REQUIRES live_esp32 esp_aec quirc m5stack_core_s3 esp_h264 esp_video esp_wifi
        esp_event esp_http_client esp_netif lwip nvs_flash esp_partition esp_app_format json)
# Bus.cpp の関数に差しかえる
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=i2c_master_transmit" "-Wl,--wrap=i2c_master_receive"
    "-Wl,--wrap=i2c_master_transmit_receive" "-Wl,--wrap=esp_lcd_touch_read_data")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

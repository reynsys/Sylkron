file(GLOB FONT_SRCS "fonts/*.c")
idf_component_register(
    SRCS "main.c" "hw.c" "settings_store.c" "ui.c" "lv_mem_psram.c" "debug_console.c" "activity.c" "ble.c" "ui_apps.c" "sound.c" "alarms.c" "batlog.c" "steps.c" "wifi_wx.c" ${FONT_SRCS}
    INCLUDE_DIRS "."
    WHOLE_ARCHIVE)

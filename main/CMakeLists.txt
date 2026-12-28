set(srcs "main.cpp" "bible.cpp" "board.cpp" "display.cpp" "commentary.cpp" "settings.cpp" "live.cpp"
         "wifi.cpp" "soniox.cpp" "suggest.cpp" "portal.cpp" "screen_sleep.cpp" "claude.cpp"
         "clock.cpp" "transcript.cpp" "ota.cpp" "remote_mic.cpp"
         "ui_theme.cpp" "ui_live.cpp" "ui_reader.cpp" "ui_settings.cpp")
# The INMP441 driver only when it's the chosen microphone.
if(CONFIG_KJV_MIC_I2S)
    list(APPEND srcs "audio.cpp")
endif()
if(CONFIG_KJV_DEBUG_CONSOLE)
    list(APPEND srcs "debug_shot.cpp")
endif()
idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
)

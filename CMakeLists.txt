cmake_minimum_required(VERSION 3.16)

# KJV Cues for the Waveshare ESP32-S3-Touch-LCD-7 (800x480 RGB LCD, GT911 touch).
# The project name is what OTA updates check against (see ota.cpp), so an
# update built for another board can never install here.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kjv_cues_7)

# Bible data (kjv.bin, built by `npm run device-data` in kjv-cues-esp32) goes in
# its own partition with its own target, so a normal `idf.py flash` doesn't
# rewrite 5 MB each time:   idf.py -p /dev/ttyACM0 bible-flash
set(KJV_BIN "${CMAKE_CURRENT_LIST_DIR}/data/kjv.bin")
if(EXISTS "${KJV_BIN}")
    add_custom_target(bible_data DEPENDS "${KJV_BIN}")
    esptool_py_custom_target(bible-flash bible "bible_data")
    esptool_py_flash_to_partition(bible-flash "bible" "${KJV_BIN}")
else()
    message(WARNING "data/kjv.bin not found: copy it from kjv-cues-esp32/firmware/data, then `idf.py reconfigure`")
endif()

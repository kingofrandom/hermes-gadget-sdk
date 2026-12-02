if(NOT CMAKE_SCRIPT_MODE_FILE)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/wifi_setup.html" HG_WIFI_SETUP_HTML)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/wifi_setup.html")
    configure_file(wifi_setup_page.hpp.in wifi_setup_page.hpp @ONLY)
endif()

set(HG_P4_SOURCES)
set(HG_P4_REQUIRES)
set(HG_RGB_REQUIRES)
if(IDF_TARGET STREQUAL "esp32p4")
    list(APPEND HG_P4_SOURCES
        "port_dsi.cpp"
        "port_audio_p4.cpp"
        "port_power_p4.cpp"
        "../../drivers/stc8_battery.cpp")
    list(APPEND HG_P4_REQUIRES esp_lcd_ek79007 esp_lcd_st7123)
    if(CONFIG_HG_BOARD_WS_P4_TOUCH_LCD_7B)
        list(APPEND HG_P4_SOURCES "port_camera.cpp")
        list(APPEND HG_P4_REQUIRES esp_video)
    endif()
endif()
# The CoreS3's GC0308 camera rides the S3 DVP backend of esp32-camera; the
# driver's own Kconfig default enables the GC0308 board support. The action is
# registered only for this board, so no other S3 image grows.
set(HG_CORES3_CAMERA_SOURCES)
set(HG_CORES3_CAMERA_REQUIRES)
if(IDF_TARGET STREQUAL "esp32s3")
    if(CONFIG_HG_BOARD_CORES3)
        list(APPEND HG_CORES3_CAMERA_SOURCES "port_camera_cores3.cpp")
        list(APPEND HG_CORES3_CAMERA_REQUIRES esp32-camera)
    endif()
endif()
# The RGB panel driver (ST7701 over an I/O expander) is pulled in for the chips
# whose boards have an RGB panel. port_rgb.cpp builds only where it is
# (HG_RGB_PANEL below): the ESP32-S31 has an RGB scanout too, but no ESP32-S31 board
# here has an RGB panel, so its build leaves the driver out.
if(IDF_TARGET STREQUAL "esp32s3" OR IDF_TARGET STREQUAL "esp32p4")
    list(APPEND HG_RGB_REQUIRES esp_lcd_st7701 esp_lcd_panel_io_additions)
endif()
# The on-device wake word (CONFIG_HG_WAKE_WORD): the detector, TensorFlow's audio micro frontend
# (components/microfrontend), TensorFlow Lite Micro, and the model named by
# CONFIG_HG_WAKE_WORD_MODEL in wake_models/, compiled in from the generated wake_model_data.h. Its
# microWakeWord manifest gives the phrase, cutoff, window and arena size, written to wake_model_config.h.
set(HG_WAKE_SOURCES)
set(HG_WAKE_REQUIRES)
if(CONFIG_HG_WAKE_WORD)
    list(APPEND HG_WAKE_SOURCES "../../drivers/wake_detector.cpp")
    list(APPEND HG_WAKE_REQUIRES esp-tflite-micro)
    set(_hg_model "${CMAKE_CURRENT_LIST_DIR}/wake_models/${CONFIG_HG_WAKE_WORD_MODEL}")
    if(NOT EXISTS "${_hg_model}.tflite" OR NOT EXISTS "${_hg_model}.json")
        message(FATAL_ERROR "CONFIG_HG_WAKE_WORD_MODEL: no ${_hg_model}.tflite and .json")
    endif()
    file(READ "${_hg_model}.json" _hg_manifest)
    string(JSON HG_WAKE_PHRASE GET "${_hg_manifest}" wake_word)
    string(JSON _hg_cutoff GET "${_hg_manifest}" micro probability_cutoff)
    string(JSON HG_WAKE_WINDOW GET "${_hg_manifest}" micro sliding_window_size)
    string(JSON HG_WAKE_ARENA GET "${_hg_manifest}" micro tensor_arena_size)
    string(JSON _hg_step GET "${_hg_manifest}" micro feature_step_size)
    if(NOT _hg_step EQUAL 10)
        message(FATAL_ERROR "${CONFIG_HG_WAKE_WORD_MODEL}: feature_step_size ${_hg_step}; the detector runs 10 ms steps")
    endif()
    # 0.97 -> 97: the cutoff in percent, rounded (CMake's math has no fractions, and the JSON
    # number can come back as 0.96999999999999997).
    string(REGEX MATCH "^0\\.([0-9]+)" _hg_m "${_hg_cutoff}")
    if(NOT _hg_m)
        message(FATAL_ERROR "${CONFIG_HG_WAKE_WORD_MODEL}: probability_cutoff ${_hg_cutoff} is not 0.xx")
    endif()
    string(SUBSTRING "${CMAKE_MATCH_1}0000" 0 4 _hg_frac)
    # A leading 1 keeps the digits' leading zeros from mattering.
    math(EXPR HG_WAKE_CUTOFF "(1${_hg_frac} - 10000 + 50) / 100")
    if(HG_WAKE_CUTOFF GREATER 99)
        set(HG_WAKE_CUTOFF 99)
    endif()
    # The model as a byte array in a generated header, as wifi_setup.html is: PlatformIO
    # miscomputes the path of an EMBED_FILES file that lives in the build directory.
    file(READ "${_hg_model}.tflite" _hg_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _hg_bytes "${_hg_hex}")
    string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],){24})" "\\1\n" _hg_bytes "${_hg_bytes}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/wake_model_data.h.tmp"
        "// Generated from wake_models/${CONFIG_HG_WAKE_WORD_MODEL}.tflite by main/CMakeLists.txt.\n"
        "#pragma once\n#include <cstdint>\n"
        "alignas(16) static const uint8_t kWakeModelData[] = {\n${_hg_bytes}\n};\n")
    configure_file("${CMAKE_CURRENT_BINARY_DIR}/wake_model_data.h.tmp" "${CMAKE_CURRENT_BINARY_DIR}/wake_model_data.h" COPYONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_hg_model}.tflite" "${_hg_model}.json")
    # The phrase has spaces and quotes, which don't survive a -D on the compiler's command line.
    string(REPLACE "\\" "\\\\" _hg_phrase_c "${HG_WAKE_PHRASE}")
    string(REPLACE "\"" "\\\"" _hg_phrase_c "${_hg_phrase_c}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/wake_model_config.h.tmp"
        "// Generated from wake_models/${CONFIG_HG_WAKE_WORD_MODEL}.json by main/CMakeLists.txt.\n"
        "#pragma once\n"
        "#define HG_WAKE_PHRASE \"${_hg_phrase_c}\"\n"
        "#define HG_WAKE_CUTOFF ${HG_WAKE_CUTOFF}\n"
        "#define HG_WAKE_WINDOW ${HG_WAKE_WINDOW}\n"
        "#define HG_WAKE_ARENA ${HG_WAKE_ARENA}\n")
    configure_file("${CMAKE_CURRENT_BINARY_DIR}/wake_model_config.h.tmp" "${CMAKE_CURRENT_BINARY_DIR}/wake_model_config.h" COPYONLY)
    message(STATUS "Wake word: \"${HG_WAKE_PHRASE}\" (${CONFIG_HG_WAKE_WORD_MODEL}, cutoff ${HG_WAKE_CUTOFF}%, window ${HG_WAKE_WINDOW})")
endif()
idf_component_register(
    SRCS
        "main.cpp"
        "board.cpp"
        "port_amoled.cpp"
        "port_audio.cpp"
        ${HG_P4_SOURCES}
        ${HG_CORES3_CAMERA_SOURCES}
        "port_ble.cpp"
        "port_buttons.cpp"
        "port_cardputer.cpp"
        "port_codec.cpp"
        "port_cores3.cpp"
        "port_sticks3.cpp"
        "port_stopwatch.cpp"
        "port_tca9554.cpp"
        "port_console.cpp"
        "port_dac.cpp"
        "port_diag.cpp"
        "port_display.cpp"
        "port_events.cpp"
        "port_motion.cpp"
        "port_ota.cpp"
        "port_parallel.cpp"
        "port_rgb.cpp"
        "port_sdlog.cpp"
        "port_power.cpp"
        "port_latch_power.cpp"
        "port_opus.cpp"
        "../../drivers/axp2101.cpp"
        "../../drivers/cores3.cpp"
        "../../drivers/sticks3.cpp"
        "../../drivers/stopwatch.cpp"
        "../../drivers/bmi270.cpp"
        "../../drivers/pcf85063.cpp"
        "../../drivers/rx8130.cpp"
        "../../drivers/qmi8658.cpp"
        "port_storage.cpp"
        "port_tailnet.cpp"
        "port_system.cpp"
        "port_time.cpp"
        "port_touch.cpp"
        "port_wifi.cpp"
        "port_wifi_setup.cpp"
        "port_ws.cpp"
        "port_wake.cpp"
        ${HG_WAKE_SOURCES}
    INCLUDE_DIRS "." "../../drivers" "${CMAKE_CURRENT_BINARY_DIR}"
    REQUIRES core
    # "driver" pulls in GPIO, I2S, LEDC and SPI on every ESP-IDF 5.x release.
    # ESP-IDF 6.x dropped I2S, LEDC and the DAC from that catch-all, so name them
    # too; all three components exist in 5.x as well, where this is a no-op.
    PRIV_REQUIRES
        app_update
        bt
        driver
        esp_driver_i2s
        esp_driver_ledc
        esp_driver_dac
        esp_app_format
        esp_adc
        esp_event
        esp_partition
        espcoredump
        esp_lcd
        ${HG_RGB_REQUIRES}
        ${HG_P4_REQUIRES}
        ${HG_CORES3_CAMERA_REQUIRES}
        ${HG_WAKE_REQUIRES}
        esp_netif
        esp_http_server
        esp_psram
        esp_timer
        esp_wifi
        sdmmc
        fatfs
        console
        nvs_flash
        mbedtls
        esp_websocket_client
        # Empty unless CONFIG_HG_TAILNET (components/tailtiny).
        tailtiny
        # Empty unless CONFIG_HG_WAKE_WORD (components/microfrontend).
        microfrontend
)

# The firmware's own debug lines stay in the build, so the console's `log <tag> debug`
# can turn them on without a rebuild. A line below its tag's level is skipped at run
# time. Only this component: ESP-IDF's and the managed components' debug lines stay out.
target_compile_definitions(${COMPONENT_LIB} PRIVATE LOG_LOCAL_LEVEL=ESP_LOG_DEBUG)
if(HG_RGB_REQUIRES)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HG_RGB_PANEL=1)
endif()

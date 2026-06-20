# ============================================================================
# Board Selection
# ============================================================================
# Supported boards:
#   - ESP32-8048S070C (7-inch display) - DEFAULT
#   - ESP32-8048S043C (4.3-inch display)
#
# To build for ESP32-8048S043C, use one of these methods:
#   1. Command line: idf.py -D BOARD_ESP32_8048S043C=1 build
#   2. Set environment variable: export BOARD_ESP32_8048S043C=1
#   3. Uncomment the line below:
# set(BOARD_ESP32_8048S043C 1)
# ============================================================================

# Apply board selection as compile definition
if(DEFINED BOARD_ESP32_8048S043C OR DEFINED ENV{BOARD_ESP32_8048S043C})
    message(STATUS "Building for ESP32-8048S043C (4.3-inch display)")
    set(BOARD_COMPILE_DEFS "BOARD_ESP32_8048S043C")
else()
    message(STATUS "Building for ESP32-8048S070C (7-inch display) - default")
    set(BOARD_COMPILE_DEFS "")
endif()

# Register the 'main' component with the build system.
idf_component_register(
    # --- Source Files ---
    SRCS
        "main.c"
        "my_console_io.c"
        "cmd_testgfx.c"

    # --- Dependencies ---
    PRIV_REQUIRES
        spi_flash
        driver
        fatfs
        sdmmc
        esp_driver_sdspi
        esp_driver_spi
        esp_lcd
        breezybox
        breezy_bt
        breezy_rgb_lcd
        heap
        esp_hid
        bt
        nvs_flash
        hal

    # --- Include Directories ---
    INCLUDE_DIRS
        "."
)

# Add board-specific compile definitions
if(BOARD_COMPILE_DEFS)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ${BOARD_COMPILE_DEFS})
endif()

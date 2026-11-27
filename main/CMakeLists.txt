idf_component_register(SRCS
        "touch8.c"
        "display.c"
        "usb_device.c"
        "usb_av.c"
        "usb_descriptors.c"
        "usb_dfr.c"
        "touch.c"
        "touch_j79.c"

        INCLUDE_DIRS "./include"
        REQUIRES wt_bsp
        PRIV_REQUIRES esp_driver_gpio esp_driver_ledc esp_driver_spi esp_hal_lcd esp_lcd esp_mm esp_psram esp_timer
        WHOLE_ARCHIVE)

set(TOUCH8_J79_FIRMWARE "" CACHE FILEPATH "A1706 J79 RAM firmware in SPI wire format")
set(TOUCH8_J79_CALIBRATION "" CACHE STRING "Optional path to the raw MtCl dump, relative to the project directory or absolute")
set(j79_firmware "${TOUCH8_J79_FIRMWARE}")
if(NOT j79_firmware)
    set(j79_firmware "${PROJECT_DIR}/research/touchbar/firmware-usb/extracted/a1706/spi/a1706-constructed-fw.wire.bin")
endif()

if(EXISTS "${j79_firmware}" OR TOUCH8_J79_FIRMWARE)
    file(SHA256 "${j79_firmware}" j79_hash)
    if(NOT j79_hash STREQUAL "12e575f3d8f83056aa14c7be7d2ce8f0c9bc8fa93c3fb3cdd4221e60443ca971")
        message(FATAL_ERROR "Unexpected J79 SPI firmware hash: ${j79_firmware}")
    endif()
    configure_file("${j79_firmware}" "${CMAKE_CURRENT_BINARY_DIR}/j79_firmware.bin" COPYONLY)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/j79_firmware.bin" BINARY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TOUCH8_HAS_J79_FIRMWARE)
else()
    message(STATUS "J79 touch firmware unavailable. Set TOUCH8_J79_FIRMWARE to enable SPI touch.")
endif()

if(NOT TOUCH8_J79_CALIBRATION STREQUAL "")
    get_filename_component(j79_calibration "${TOUCH8_J79_CALIBRATION}" ABSOLUTE BASE_DIR "${PROJECT_DIR}")
    if(NOT EXISTS "${j79_calibration}" OR IS_DIRECTORY "${j79_calibration}")
        message(FATAL_ERROR "TOUCH8_J79_CALIBRATION must point to a regular file: ${j79_calibration}")
    endif()
    file(SIZE "${j79_calibration}" j79_calibration_size)
    if(NOT j79_calibration_size EQUAL 1732)
        message(FATAL_ERROR "J79 MtCl must be 1732 bytes: ${j79_calibration}")
    endif()
    configure_file("${j79_calibration}" "${CMAKE_CURRENT_BINARY_DIR}/j79_calibration.bin" COPYONLY)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/j79_calibration.bin" BINARY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TOUCH8_HAS_J79_CALIBRATION)
endif()

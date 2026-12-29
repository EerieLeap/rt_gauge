# Xtensa ld repeatedly lays out an entire wildcard when moving literals. Keep the largest
# archives in separate wildcards, without disturbing the earlier IRAM and reserved sections.
if(NOT SYSBUILD OR NOT CONFIG_SOC_ESP32S3_PROCPU OR NOT CONFIG_BOOTLOADER_MCUBOOT
   OR CONFIG_MCUBOOT_GENERATE_CONFIRMED_IMAGE)
    message(FATAL_ERROR "GAUGE_S3_FAST_LINK is only for ESP32-S3 development sysbuilds")
endif()
if(CONFIG_HAVE_CUSTOM_LINKER_SCRIPT OR DEFINED BOARD_LINKER_SCRIPT
   OR NOT SOC_LINKER_SCRIPT MATCHES "/esp32s3/default\\.ld$")
    message(FATAL_ERROR "GAUGE_S3_FAST_LINK requires the stock ESP32-S3 application linker template")
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SOC_LINKER_SCRIPT}")
file(READ "${SOC_LINKER_SCRIPT}" script)
set(sections "(.literal .text .literal.* .text.*)")
set(rules "    *(.gnu.version)\n")
set(anchor "${rules}    *${sections}\n")
string(FIND "${script}" "\n  .text : ALIGN(0x10)\n" text_start)
string(FIND "${script}" "${anchor}" first)
string(FIND "${script}" "${anchor}" last REVERSE)
string(FIND "${script}" "\n    _text_end = ABSOLUTE(.);" text_end)
if(text_start LESS 0 OR first LESS_EQUAL text_start OR first GREATER_EQUAL text_end OR NOT first EQUAL last)
    message(FATAL_ERROR
        "Expected one .gnu.version / literal catch-all in flash .text in ${SOC_LINKER_SCRIPT}. "
        "Review the Zephyr template before using GAUGE_S3_FAST_LINK.")
endif()

foreach(archive IN ITEMS app zephyr subsys__bluetooth__host modules__lvgl *eerie_leap_rt_core stdc++ btdm_app)
    string(APPEND rules "    *lib${archive}.a:*${sections}\n")
endforeach()
string(REPLACE "${anchor}" "${rules}    *${sections}\n" script "${script}")

# The SoC directory stays on the linker preprocessor's include path for memory.h.
set(grouped_script "${CMAKE_CURRENT_BINARY_DIR}/s3_fast_link.ld")
file(CONFIGURE OUTPUT "${grouped_script}" CONTENT "@script@" @ONLY)
set(BOARD_LINKER_SCRIPT "${grouped_script}" PARENT_SCOPE)
message(STATUS "Using experimental ESP32-S3 fast link: ${grouped_script}")

zephyr_syscall_include_directories(include)
zephyr_include_directories(include)

# Zephyr loads this module after selecting the SoC script and before configuring either link pass.
if(APPLICATION_SOURCE_DIR STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/app")
    zephyr_get(GAUGE_S3_FAST_LINK SYSBUILD LOCAL)
    if(GAUGE_S3_FAST_LINK)
        include(cmake/s3_fast_link.cmake)
    endif()
    zephyr_get(GAUGE_XTENSA_LD_DIR SYSBUILD LOCAL)
    if(GAUGE_XTENSA_LD_DIR)
        include(cmake/xtensa_ld.cmake)
    endif()
endif()

add_subdirectory(drivers)

# LVGL hooks, built only with CONFIG_LV_DRAW_SW_ASM_CUSTOM.
add_subdirectory(lvgl_hooks)

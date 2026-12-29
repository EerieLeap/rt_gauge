# Links the application with the patched ESP32-S3 GNU ld of scripts/install_xtensa_ld.sh, whose
# output is byte-identical to the SDK's (scripts/verify_xtensa_ld.py) but ~5x faster on Xtensa.
# GCC runs ld.bfd from the first -B directory. Anything that does not match this build keeps
# the SDK's ld, with a warning: the dev container sets GAUGE_XTENSA_LD_DIR for every build.
set(target xtensa-espressif_esp32s3_zephyr-elf)
if(NOT CONFIG_SOC_SERIES_ESP32S3 OR NOT ZEPHYR_TOOLCHAIN_VARIANT STREQUAL "zephyr"
   OR NOT CROSS_COMPILE MATCHES "/${target}-$")
    return()
endif()

set(stamp "${GAUGE_XTENSA_LD_DIR}/../stamp")
set(sdk_version "")
if(EXISTS "${ZEPHYR_SDK_INSTALL_DIR}/sdk_version")
    file(STRINGS "${ZEPHYR_SDK_INSTALL_DIR}/sdk_version" sdk_version LIMIT_COUNT 1)
endif()
set(installed_version "")
if(EXISTS "${stamp}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${stamp}")
    file(STRINGS "${stamp}" installed_version REGEX "^sdk_version=")
    string(REPLACE "sdk_version=" "" installed_version "${installed_version}")
endif()

if(NOT EXISTS "${GAUGE_XTENSA_LD_DIR}/ld.bfd" OR NOT EXISTS "${stamp}")
    message(WARNING "GAUGE_XTENSA_LD_DIR=${GAUGE_XTENSA_LD_DIR} holds no patched ld; using the SDK's. "
                    "Run scripts/install_xtensa_ld.sh, then reconfigure.")
elseif(sdk_version STREQUAL "" OR NOT installed_version STREQUAL sdk_version)
    message(WARNING "The patched ld in ${GAUGE_XTENSA_LD_DIR} is for Zephyr SDK '${installed_version}', "
                    "this build uses '${sdk_version}'; using the SDK's ld. Run scripts/install_xtensa_ld.sh.")
else()
    zephyr_link_libraries(-B${GAUGE_XTENSA_LD_DIR}/)
    message(STATUS "Linking with the patched Xtensa ld: ${GAUGE_XTENSA_LD_DIR}/ld.bfd")
endif()

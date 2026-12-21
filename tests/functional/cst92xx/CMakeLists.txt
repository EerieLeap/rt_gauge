cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(functional_cst92xx)

get_filename_component(INPUT_DRIVER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../drivers/input ABSOLUTE)
target_include_directories(app PRIVATE ${INPUT_DRIVER_DIR})
target_sources(app PRIVATE src/cst92xx.c)

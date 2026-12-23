# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ek_ra8p1_zephyr_usb_camera)

# HAL Renesas path
set(HAL_RENESAS_DIR $ENV{ZEPHYR_BASE}/../modules/hal/renesas)

# Target sources
target_sources(app PRIVATE
    src/main.c
    src/usb_host_fsp.c
    src/r_usb_host.c
    src/lcd_display.c
    src/tjpgd/tjpgd.c
)

# Include directories
target_include_directories(app PRIVATE
    src
    src/tjpgd
    ${HAL_RENESAS_DIR}/drivers/ra/fsp/inc/api
    ${HAL_RENESAS_DIR}/drivers/ra/fsp/inc/instances
    ${HAL_RENESAS_DIR}/drivers/ra/fsp/src/r_usb_host
    ${HAL_RENESAS_DIR}/zephyr/ra/ra_cfg/fsp_cfg
)

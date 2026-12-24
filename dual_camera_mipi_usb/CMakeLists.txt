# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dual_camera_mipi_usb)

# HAL Renesas path (for FSP USB Host headers without modifying HAL)
set(HAL_RENESAS_DIR $ENV{ZEPHYR_BASE}/../modules/hal/renesas)

# Dave2D sources
file(GLOB DAVE2D_SRCS
    "src/dave2d/src/*.c"
)

# DRW low-level driver sources
set(DRW_SRCS
    src/drw/r_drw_base.c
    src/drw/r_drw_memory.c
    src/drw/r_drw_irq.c
)

# MIPI-CSI2 & VIN driver sources
set(MIPI_SRCS
    src/mipi/r_mipi_csi.c
    src/mipi/r_vin.c
    src/mipi/r_mipi_phy.c
    src/mipi/mipi_vin_config.c
)

# OV5640 camera layer sources
set(CAM_SRCS
    src/camera/camera_layer.c
    src/camera/camera_utils.c
)

# USBHS UVC & TJpgDec sources
set(USB_CAM_SRCS
    src/usb_host_fsp.c
    src/r_usb_host.c
    src/usb_decoder.c
    src/tjpgd/tjpgd.c
)

target_sources(app PRIVATE
    src/main.c
    ${DAVE2D_SRCS}
    ${DRW_SRCS}
    ${MIPI_SRCS}
    ${CAM_SRCS}
    ${USB_CAM_SRCS}
)

target_include_directories(app PRIVATE
    src
    src/mipi
    src/camera
    src/drw
    src/dave2d/inc
    src/dave2d/src
    src/tjpgd
    ${HAL_RENESAS_DIR}/drivers/ra/fsp/inc/api
    ${HAL_RENESAS_DIR}/drivers/ra/fsp/inc/instances
    ${HAL_RENESAS_DIR}/drivers/ra/fsp/src/r_usb_host
    ${HAL_RENESAS_DIR}/zephyr/ra/ra_cfg/fsp_cfg
)

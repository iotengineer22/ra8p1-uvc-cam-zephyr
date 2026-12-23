/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef LCD_DISPLAY_H_
#define LCD_DISPLAY_H_

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LCD_WIDTH   1024
#define LCD_HEIGHT  600

/**
 * @brief Initialize SDRAM triple buffers, AXI bus priority, and GLCDC LCD display.
 * @return 0 on success, negative errno on failure.
 */
int lcd_display_init(void);

/**
 * @brief Decode an MJPEG (with or without DHT) frame to RGB565 and display centered on LCD.
 * @param mjpeg_data Pointer to MJPEG frame bytes (starting with 0xFF 0xD8).
 * @param mjpeg_len  Length of MJPEG frame in bytes.
 * @param out_decode_ms Optional pointer to receive decode+render duration in ms.
 * @return 0 on success, negative error code on failure.
 */
int lcd_display_mjpeg_frame(const uint8_t *mjpeg_data, uint32_t mjpeg_len, uint32_t *out_decode_ms);

#ifdef __cplusplus
}
#endif

#endif /* LCD_DISPLAY_H_ */

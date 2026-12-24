/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef USB_DECODER_H_
#define USB_DECODER_H_

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USB_RGB_MAX_WIDTH   640
#define USB_RGB_MAX_HEIGHT  480

/**
 * @brief Initialize SDRAM double-buffers for decoded USB camera RGB565 textures.
 */
void usb_decoder_init(void);

/**
 * @brief Decode a single UVC MJPEG frame into the inactive SDRAM RGB565 texture buffer.
 *        Performs SOI/EOI/RST validation and injects standard DHT if absent (UVC AVI1).
 *
 * @param mjpeg_data Pointer to MJPEG frame bytes
 * @param mjpeg_len  Length in bytes
 * @param out_dec_ms Optional output for decode latency in ms
 * @return 0 on success, negative error code on failure/drop
 */
int usb_decoder_decode_mjpeg(const uint8_t *mjpeg_data, uint32_t mjpeg_len, uint32_t *out_dec_ms);

/**
 * @brief Get the latest completed RGB565 texture buffer in SDRAM for D/AVE 2D blitting.
 *
 * @param out_fb Output pointer to RGB565 pixels (in external SDRAM)
 * @param out_w  Output frame width (e.g. 640)
 * @param out_h  Output frame height (e.g. 480)
 * @return true if at least one decoded frame is ready, false otherwise
 */
bool usb_decoder_get_latest(uint16_t **out_fb, uint16_t *out_w, uint16_t *out_h);

#ifdef __cplusplus
}
#endif

#endif /* USB_DECODER_H_ */

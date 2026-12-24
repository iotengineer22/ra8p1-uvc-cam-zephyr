/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef USB_HOST_FSP_H_
#define USB_HOST_FSP_H_

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    USB_DEV_STATE_DISCONNECTED = 0,
    USB_DEV_STATE_ATTACHED,
    USB_DEV_STATE_RESET_COMPLETE,
    USB_DEV_STATE_ADDRESSED,
    USB_DEV_STATE_CONFIGURED,
    USB_DEV_STATE_PROBE_COMMIT,
    USB_DEV_STATE_STREAMING_START,
    USB_DEV_STATE_STREAMING
} usb_dev_state_t;

typedef enum {
    UVC_FORMAT_UNKNOWN = 0,
    UVC_FORMAT_YUY2,
    UVC_FORMAT_MJPEG
} uvc_format_type_t;

typedef struct {
    uint8_t format_index;
    uvc_format_type_t format_type;
    uint8_t frame_index;
    uint16_t width;
    uint16_t height;
    uint32_t default_interval_100ns;
} uvc_frame_desc_t;

#define MAX_UVC_FRAMES 16

/* UVC 1.1 / 1.5 Video Probe and Commit Controls (26 bytes) */
#define UVC_VS_PROBE_CONTROL            0x01
#define UVC_VS_COMMIT_CONTROL           0x02

#define UVC_RC_UNDEFINED                0x00
#define UVC_SET_CUR                     0x01
#define UVC_GET_CUR                     0x81
#define UVC_GET_MIN                     0x82
#define UVC_GET_MAX                     0x83
#define UVC_GET_RES                     0x84
#define UVC_GET_LEN                     0x85
#define UVC_GET_INFO                    0x86
#define UVC_GET_DEF                     0x87

typedef struct __attribute__((packed)) {
    uint16_t bmHint;
    uint8_t  bFormatIndex;
    uint8_t  bFrameIndex;
    uint32_t dwFrameInterval;
    uint16_t wKeyFrameRate;
    uint16_t wPFrameRate;
    uint16_t wCompQuality;
    uint16_t wCompWindowSize;
    uint16_t wDelay;
    uint32_t dwMaxVideoFrameSize;
    uint32_t dwMaxPayloadTransferSize;
} uvc_streaming_control_t;

typedef struct {
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t bcd_device;
    uint8_t  device_class;
    uint8_t  device_subclass;
    uint8_t  device_protocol;
    uint8_t  max_packet_size0;
    uint8_t  speed; // 0=FS, 1=HS, etc.
    bool     is_uvc;
    uint8_t  video_stream_ep;      // Isoch/Bulk IN EP address
    uint16_t video_stream_ep_mps;  // Max packet size
    bool     is_isochronous;
    uint8_t  vs_interface_num;
    uint8_t  vs_alt_setting;
    uint8_t  num_frames;
    uvc_frame_desc_t frames[MAX_UVC_FRAMES];
    uint32_t frames_received;
    uint32_t bytes_received;
    uint32_t packets_received;
    uint32_t payload_packets;
} usb_camera_info_t;

/**
 * @brief Initialize USBHS Host Controller
 * @return 0 on success, negative errno on failure
 */
int usb_host_fsp_init(void);

/**
 * @brief Get current USB device connection status
 */
usb_dev_state_t usb_host_get_state(void);

/**
 * @brief Get connected USB camera / device information
 */
const usb_camera_info_t *usb_host_get_device_info(void);

/**
 * @brief Poll USB host events and state machine
 */
void usb_host_process(void);

/**
 * @brief Wait for the next complete MJPEG frame from the USB camera (thread-safe ping-pong handoff).
 * @param dst_buf Destination buffer for the MJPEG bytes.
 * @param dst_max Capacity of dst_buf in bytes.
 * @param out_len Receives exact frame length in bytes.
 * @param timeout Zephyr timeout.
 * @return 0 on success, -EAGAIN on timeout.
 */
int usb_host_wait_frame(uint8_t *dst_buf, uint32_t dst_max, uint32_t *out_len, k_timeout_t timeout);

#ifdef __cplusplus
}
#endif

#endif /* USB_HOST_FSP_H_ */

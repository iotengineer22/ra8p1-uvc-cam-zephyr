/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "usb_host_fsp.h"
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/irq.h>
#include <stdio.h>
#include <string.h>

#include "bsp_api.h"
#include "bsp_elc.h"
#include "bsp_irq.h"
#include "r_usb_host.h"
#include "r_usb_host_api.h"
#include "r_usb_host_define.h"

LOG_MODULE_REGISTER(usb_host, LOG_LEVEL_INF);

#define USBHS_IRQ_NUM          28
#define USBHS_IRQ_PRIORITY     2

/* External FSP ISR handler declared in r_usb_host.c */
extern void r_usbh_isr(void);

static usbh_instance_ctrl_t g_usb_ctrl;
static struct k_sem g_xfer_sem;
static volatile bool g_device_attached = false;
static volatile uint8_t g_device_speed = 0;
static volatile bool g_xfer_success = false;
static volatile uint32_t g_xfer_len = 0;

static usb_dev_state_t g_dev_state = USB_DEV_STATE_DISCONNECTED;
static usb_camera_info_t g_camera_info;
static uvc_streaming_control_t g_probe_ctrl;

static uint8_t g_selected_alt = 0;
static uint16_t g_selected_mps = 0;
static uint16_t g_selected_raw_mps = 0;
static uint32_t g_selected_xfer_size = 0;
static uint8_t g_uvc_pu_id = 0;
static uint8_t g_uvc_ct_id = 0;
static uint8_t g_iso_buf[4096] __attribute__((aligned(4)));
static uint32_t g_current_frame_bytes = 0;

/* Triple MJPEG frame buffers (3 x 64 KB) for lock-free memcpy USB -> LCD handoff */
#define MJPEG_SLOT_COUNT 3
#define MJPEG_SLOT_SIZE  65536
static uint8_t g_mjpeg_slot[MJPEG_SLOT_COUNT][MJPEG_SLOT_SIZE] __attribute__((aligned(4)));
static volatile uint32_t g_mjpeg_slot_len[MJPEG_SLOT_COUNT] = {0, 0, 0};
static uint8_t g_write_slot = 0;
static volatile int8_t g_ready_slot = -1;
static volatile int8_t g_read_slot = -1;
static struct k_sem g_frame_ready_sem;
static struct k_spinlock g_slot_lock;

static uint32_t g_jpeg_len = 0;
static bool g_jpeg_capturing = false;
static uint8_t g_jpeg_cap_fid = 0;
static uint16_t g_active_width = 0;
static uint16_t g_active_height = 0;
static uint32_t g_active_target_fps = 0;

typedef struct {
    uint8_t alt;
    uint16_t raw_mps;
    uint16_t base_mps;
    uint8_t mult;
    uint32_t total_bandwidth;
} uvc_alt_setting_info_t;

typedef struct {
    uint8_t fmt_idx;
    uint8_t frame_idx;
    uint16_t width;
    uint16_t height;
    uint32_t def_interval;
    uint32_t max_interval; /* lowest fps */
    uint32_t intervals[12];
    uint8_t  num_intervals;
    uint32_t max_buf;
    bool is_mjpeg;
} uvc_frame_info_t;

static uvc_alt_setting_info_t g_vs_alts[16];
static uint8_t g_vs_alt_count = 0;

static uvc_frame_info_t g_vs_frames[32];
static uint8_t g_vs_frame_count = 0;
static uint8_t g_cur_parsed_fmt_idx = 0;
static bool g_cur_parsed_is_mjpeg = false;

/* USB Standard Descriptor Types */
#define USB_DESC_TYPE_DEVICE         0x01
#define USB_DESC_TYPE_CONFIGURATION  0x02
#define USB_DESC_TYPE_STRING         0x03
#define USB_DESC_TYPE_INTERFACE      0x04
#define USB_DESC_TYPE_ENDPOINT       0x05
#define USB_DESC_TYPE_INTERFACE_ASSOC 0x0B
#define USB_DESC_TYPE_CS_INTERFACE   0x24

/* Standard Request Codes */
#define USB_REQ_GET_STATUS           0x00
#define USB_REQ_CLEAR_FEATURE        0x01
#define USB_REQ_SET_FEATURE          0x03
#define USB_REQ_SET_ADDRESS          0x05
#define USB_REQ_GET_DESCRIPTOR       0x06
#define USB_REQ_SET_DESCRIPTOR       0x07
#define USB_REQ_GET_CONFIGURATION    0x08
#define USB_REQ_SET_CONFIGURATION    0x09
#define USB_REQ_SET_INTERFACE        0x0B

/* Zephyr wrapper for USBHS ISR */
static void usbhs_isr_wrapper(const void *param)
{
    ARG_UNUSED(param);
    r_usbh_isr();
}

/* FSP Host Callback */
static void usb_host_callback(usbh_callback_arg_t *p_args)
{
    switch (p_args->event.event_id)
    {
        case USBH_EVENT_DEVICE_ATTACH:
            g_device_attached = true;
            g_device_speed = p_args->event.attach.speed;
            LOG_INF(">>> USB Device Attached! Speed: %u (0:FS, 1:HS, 2:LS)", g_device_speed);
            break;

        case USBH_EVENT_DEVICE_REMOVE:
            g_device_attached = false;
            g_dev_state = USB_DEV_STATE_DISCONNECTED;
            LOG_WRN("<<< USB Device Removed!");
            break;

        case USBH_EVENT_XFER_COMPLETE:
            g_xfer_success = (p_args->event.complete.result == 0);
            g_xfer_len = p_args->event.complete.len;
            k_sem_give(&g_xfer_sem);
            break;

        default:
            break;
    }
}

int usb_host_fsp_init(void)
{
    LOG_INF("Initializing EK-RA8P1 USBHS Host Controller (Type-C J7)...");

    k_sem_init(&g_xfer_sem, 0, 1);
    k_sem_init(&g_frame_ready_sem, 0, 1);
    memset(&g_camera_info, 0, sizeof(g_camera_info));

    /* 1. Connect Zephyr IRQ to NVIC slot and link ELC event */
    IRQ_CONNECT(USBHS_IRQ_NUM, USBHS_IRQ_PRIORITY, usbhs_isr_wrapper, NULL, 0);
    R_ICU->IELSR[USBHS_IRQ_NUM] = (uint32_t)ELC_EVENT_USBHS_USB_INT_RESUME;
    BSP_ASSIGN_EVENT_TO_CURRENT_CORE((uint32_t)ELC_EVENT_USBHS_USB_INT_RESUME);
    R_FSP_IsrContextSet((IRQn_Type)USBHS_IRQ_NUM, &g_usb_ctrl);
    irq_enable(USBHS_IRQ_NUM);

    /* 2. Configure USB Host stack (High-Speed 480 Mbps mode) */
    static const usb_cfg_t usb_cfg = {
        .module_number = USB_HS_MODULE,
        .hs_irq = (IRQn_Type)USBHS_IRQ_NUM,
        .hsipl = USBHS_IRQ_PRIORITY,
        .high_speed = true,
        .p_callback = usb_host_callback,
        .p_context = NULL,
    };

    fsp_err_t err = R_USBH_Open(&g_usb_ctrl, &usb_cfg);
    if (FSP_SUCCESS != err)
    {
        LOG_ERR("R_USBH_Open failed: %d", err);
        return -EIO;
    }

    /* 3. Enable host controller (sets CNEN, DRPD, USBE, etc.) */
    err = R_USBH_Enable(&g_usb_ctrl);
    if (FSP_SUCCESS != err)
    {
        LOG_ERR("R_USBH_Enable failed: %d", err);
        return -EIO;
    }

    /* 4. Ensure VBUS output is cycled and enabled (Host Power to Type-C J7) */
    R_USB_HS0->DVSTCTR0_b.VBUSEN = 0;
    k_sleep(K_MSEC(1500)); /* Full 1.5s cold discharge for camera SoC */
    R_USB_HS0->DVSTCTR0_b.VBUSEN = 1;
    k_sleep(K_MSEC(900));  /* Allow C270 SoC to fully boot before Bus Reset */

    /* 5. Enable Attach interrupt */
    R_USB_HS0->INTENB1 |= R_USB_INTSTS1_ATTCH_Msk;

    LOG_INF("USBHS Host Controller initialized successfully. VBUS power enabled.");
    LOG_INF("SYSCFG: 0x%04X, INTENB1: 0x%04X, DVSTCTR0: 0x%04X",
            R_USB_HS0->SYSCFG, R_USB_HS0->INTENB1, R_USB_HS0->DVSTCTR0);
    LOG_INF("Waiting for USB Camera connection on Type-C (J7)...");

    return 0;
}

usb_dev_state_t usb_host_get_state(void)
{
    return g_dev_state;
}

const usb_camera_info_t *usb_host_get_device_info(void)
{
    return &g_camera_info;
}

int usb_host_wait_frame(uint8_t *dst_buf, uint32_t dst_max, uint32_t *out_len, k_timeout_t timeout)
{
    if (k_sem_take(&g_frame_ready_sem, timeout) != 0)
    {
        return -EAGAIN;
    }

    /* Acquire latest completed slot with minimal spinlock duration (no memcpy under IRQ lock!) */
    k_spinlock_key_t key = k_spin_lock(&g_slot_lock);
    int8_t slot = g_ready_slot;
    uint32_t len = (slot >= 0) ? g_mjpeg_slot_len[slot] : 0;
    if (slot < 0 || len == 0 || len > dst_max)
    {
        k_spin_unlock(&g_slot_lock, key);
        return -EAGAIN;
    }
    g_ready_slot = -1;
    g_read_slot = slot;
    k_spin_unlock(&g_slot_lock, key);

    /* Perform 45 KB memcpy with IRQs fully enabled so USBHS 125us & GLCDC VSYNC never stall */
    memcpy(dst_buf, g_mjpeg_slot[slot], len);

    /* Release read slot */
    key = k_spin_lock(&g_slot_lock);
    g_read_slot = -1;
    k_spin_unlock(&g_slot_lock, key);

    if (out_len)
    {
        *out_len = len;
    }
    return 0;
}

static int send_control_transfer(uint8_t dev_addr,
                                 uint8_t bmRequestType,
                                 uint8_t bRequest,
                                 uint16_t wValue,
                                 uint16_t wIndex,
                                 uint16_t wLength,
                                 uint8_t *data_buffer)
{
    uint8_t setup_pkt[8] __attribute__((aligned(2)));
    setup_pkt[0] = bmRequestType;
    setup_pkt[1] = bRequest;
    setup_pkt[2] = (uint8_t)(wValue & 0xFF);
    setup_pkt[3] = (uint8_t)((wValue >> 8) & 0xFF);
    setup_pkt[4] = (uint8_t)(wIndex & 0xFF);
    setup_pkt[5] = (uint8_t)((wIndex >> 8) & 0xFF);
    setup_pkt[6] = (uint8_t)(wLength & 0xFF);
    setup_pkt[7] = (uint8_t)((wLength >> 8) & 0xFF);

    k_sem_reset(&g_xfer_sem);

    fsp_err_t err = R_USBH_SetupSend(&g_usb_ctrl, dev_addr, setup_pkt);
    if (FSP_SUCCESS != err)
    {
        LOG_ERR("R_USBH_SetupSend failed: %d", err);
        return -EIO;
    }

    if (k_sem_take(&g_xfer_sem, K_MSEC(500)) != 0)
    {
        LOG_ERR("Setup transfer timeout");
        return -ETIMEDOUT;
    }
    k_msleep(2); /* Inter-stage delay for camera processing */

    /* Data stage if length > 0 */
    if (wLength > 0 && data_buffer != NULL)
    {
        uint8_t ep_addr = (bmRequestType & 0x80) ? 0x80 : 0x00;
        k_sem_reset(&g_xfer_sem);

        err = R_USBH_XferStart(&g_usb_ctrl, dev_addr, ep_addr, data_buffer, wLength);
        if (FSP_SUCCESS != err)
        {
            LOG_ERR("R_USBH_XferStart data stage failed: %d", err);
            return -EIO;
        }

        uint32_t to = (wLength > 64) ? 3000 : 1000;
        if (k_sem_take(&g_xfer_sem, K_MSEC(to)) != 0)
        {
            LOG_ERR("Data transfer timeout (req=0x%02X, val=0x%04X, len=%u)", bRequest, wValue, wLength);
            return -ETIMEDOUT;
        }
        if (!g_xfer_success)
        {
            LOG_ERR("Control Data stage (%s) STALLED/FAILED! (req=0x%02X, val=0x%04X, len=%u)",
                    (bmRequestType & 0x80) ? "IN" : "OUT", bRequest, wValue, wLength);
            return -EIO;
        }
        LOG_INF("Control Data stage (%s) completed: len=%u bytes", (bmRequestType & 0x80) ? "IN" : "OUT", g_xfer_len);
        k_msleep(2); /* Inter-stage delay */
    }

    /* Status stage (opposite direction from data stage) */
    uint8_t status_ep = (bmRequestType & 0x80) ? 0x00 : 0x80;
    k_sem_reset(&g_xfer_sem);

    err = R_USBH_XferStart(&g_usb_ctrl, dev_addr, status_ep, NULL, 0);
    if (FSP_SUCCESS == err)
    {
        if (k_sem_take(&g_xfer_sem, K_MSEC(500)) != 0)
        {
            LOG_WRN("Status stage timeout (req=0x%02X, val=0x%04X, addr=%u, ep=0x%02X) | DCPCTR: 0x%04X, DCPCFG: 0x%04X, CFIFOCTR: 0x%04X",
                    bRequest, wValue, dev_addr, status_ep, R_USB_HS0->DCPCTR, R_USB_HS0->DCPCFG, R_USB_HS0->CFIFOCTR);
            return -ETIMEDOUT;
        }
        else
        {
            if (!g_xfer_success)
            {
                LOG_ERR("Status stage FAILED/STALLED! (req=0x%02X, val=0x%04X)", bRequest, wValue);
                return -EIO;
            }
        }
    }
    k_msleep(5); /* Inter-request delay (QUIRK_FLAG_CTL_MSG_DELAY) */

    return 0;
}

static void parse_config_descriptor(const uint8_t *desc, uint16_t total_len)
{
    uint16_t idx = 0;
    uint8_t cur_interface = 0;
    uint8_t cur_alt_setting = 0;
    LOG_INF("--- Parsing Configuration Descriptor (%u bytes) ---", total_len);

    while (idx + 2 <= total_len)
    {
        uint8_t len = desc[idx];
        uint8_t type = desc[idx + 1];

        if (len == 0 || idx + len > total_len)
        {
            break;
        }

        if (type == USB_DESC_TYPE_INTERFACE)
        {
            cur_interface = desc[idx + 2];
            cur_alt_setting = desc[idx + 3];
            uint8_t num_ep = desc[idx + 4];
            uint8_t if_class = desc[idx + 5];
            uint8_t if_subclass = desc[idx + 6];
            uint8_t if_proto = desc[idx + 7];

            if (if_class == 0x0E) // Video Class (UVC)
            {
                g_camera_info.is_uvc = true;
                if (if_subclass == 0x01) {
                    LOG_INF("  [Interface #%u, Alt %u] UVC Video Control (VC) Interface", cur_interface, cur_alt_setting);
                } else if (if_subclass == 0x02) {
                    LOG_INF("  [Interface #%u, Alt %u] UVC Video Streaming (VS) Interface", cur_interface, cur_alt_setting);
                    g_camera_info.vs_interface_num = cur_interface;
                }
            }
        }
        else if (type == USB_DESC_TYPE_ENDPOINT)
        {
            uint8_t ep_addr = desc[idx + 2];
            uint8_t ep_attr = desc[idx + 3];
            uint16_t max_packet = desc[idx + 4] | (desc[idx + 5] << 8);

            const char *xfer_type_str = "Control";
            uint8_t xfer_type = ep_attr & 0x03;
            if (xfer_type == 1) xfer_type_str = "Isochronous";
            else if (xfer_type == 2) xfer_type_str = "Bulk";
            else if (xfer_type == 3) xfer_type_str = "Interrupt";

            uint16_t base_mps = max_packet & 0x07FF;
            uint8_t mult = (max_packet >> 11) & 0x03;

            if ((cur_interface == g_camera_info.vs_interface_num || cur_interface == 1) &&
                (ep_addr & 0x80) && (xfer_type == 1))
            {
                LOG_INF("  [VS Alt %u, EP 0x%02X] Iso MPS: %u (Base: %u, Mult: %u/uframe, Bandwidth: %u B/uframe)",
                        cur_alt_setting, ep_addr, max_packet, base_mps, mult + 1, (mult + 1) * base_mps);

                g_camera_info.video_stream_ep = ep_addr;
                g_camera_info.video_stream_ep_mps = max_packet;
                g_camera_info.is_isochronous = true;

                if (g_vs_alt_count < 16) {
                    g_vs_alts[g_vs_alt_count].alt = cur_alt_setting;
                    g_vs_alts[g_vs_alt_count].raw_mps = max_packet;
                    g_vs_alts[g_vs_alt_count].base_mps = base_mps;
                    g_vs_alts[g_vs_alt_count].mult = mult;
                    g_vs_alts[g_vs_alt_count].total_bandwidth = (mult + 1) * base_mps;
                    g_vs_alt_count++;
                }
            }
        }
        else if (type == USB_DESC_TYPE_CS_INTERFACE)
        {
            uint8_t subtype = desc[idx + 2];
            if (cur_interface == 0)
            {
                if (subtype == 0x01 && len >= 12) // VC_HEADER
                {
                    uint16_t bcd_uvc = desc[idx + 3] | (desc[idx + 4] << 8);
                    uint16_t vc_tot_len = desc[idx + 5] | (desc[idx + 6] << 8);
                    LOG_INF("  [VC_HEADER] bcdUVC: 0x%04X, TotalLength: %u bytes", bcd_uvc, vc_tot_len);
                }
                else if (subtype == 0x02 && len >= 15) // VC_INPUT_TERMINAL
                {
                    g_uvc_ct_id = desc[idx + 3];
                    uint16_t term_type = desc[idx + 4] | (desc[idx + 5] << 8);
                    LOG_INF("  [VC_INPUT_TERMINAL] ID: %u, Type: 0x%04X (Camera Terminal)", g_uvc_ct_id, term_type);
                }
                else if (subtype == 0x05 && len >= 11) // VC_PROCESSING_UNIT
                {
                    g_uvc_pu_id = desc[idx + 3];
                    LOG_INF("  [VC_PROCESSING_UNIT] ID: %u, Source: %u", g_uvc_pu_id, desc[idx + 4]);
                }
            }
            else if (cur_interface == g_camera_info.vs_interface_num || cur_interface == 1)
            {
                if (subtype == 0x04 && len >= 5) // VS_FORMAT_UNCOMPRESSED
                {
                    uint8_t fmt_idx = desc[idx + 3];
                    uint8_t num_frames = desc[idx + 4];
                    g_cur_parsed_fmt_idx = fmt_idx;
                    g_cur_parsed_is_mjpeg = false;
                    LOG_INF("  [VS_FORMAT_UNCOMPRESSED] FmtIdx=%u, NumFrames=%u", fmt_idx, num_frames);
                }
                else if (subtype == 0x05 && len >= 25) // VS_FRAME_UNCOMPRESSED
                {
                    uint8_t frame_idx = desc[idx + 3];
                    uint16_t w = desc[idx + 5] | (desc[idx + 6] << 8);
                    uint16_t h = desc[idx + 7] | (desc[idx + 8] << 8);
                    uint32_t max_buf = desc[idx + 17] | (desc[idx + 18] << 8) | (desc[idx + 19] << 16) | (desc[idx + 20] << 24);
                    uint32_t def_interval = desc[idx + 21] | (desc[idx + 22] << 8) | (desc[idx + 23] << 16) | (desc[idx + 24] << 24);
                    uint32_t max_interval = def_interval;
                    uint8_t interval_type = (len > 25) ? desc[idx + 25] : 0;
                    if (interval_type > 0)
                    {
                        for (uint8_t k = 0; k < interval_type && (26 + k * 4 + 3) < len; k++)
                        {
                            uint32_t iv = desc[idx + 26 + k * 4] | (desc[idx + 26 + k * 4 + 1] << 8) |
                                          (desc[idx + 26 + k * 4 + 2] << 16) | (desc[idx + 26 + k * 4 + 3] << 24);
                            if (iv > max_interval) max_interval = iv;
                        }
                    }
                    else if (len >= 34)
                    {
                        uint32_t iv_max = desc[idx + 30] | (desc[idx + 31] << 8) | (desc[idx + 32] << 16) | (desc[idx + 33] << 24);
                        if (iv_max > max_interval) max_interval = iv_max;
                    }
                    uint32_t fps = def_interval ? (10000000 / def_interval) : 0;
                    uint32_t min_fps = max_interval ? (10000000 / max_interval) : 0;
                    LOG_INF("  [Fmt%u:YUY2 Frame #%u] %ux%u @ def=%u fps (min=%u fps, max_iv=%u), max_buf=%u",
                            g_cur_parsed_fmt_idx, frame_idx, w, h, fps, min_fps, max_interval, max_buf);
                    if (g_vs_frame_count < 32)
                    {
                        g_vs_frames[g_vs_frame_count++] = (uvc_frame_info_t){
                            .fmt_idx = g_cur_parsed_fmt_idx,
                            .frame_idx = frame_idx,
                            .width = w,
                            .height = h,
                            .def_interval = def_interval,
                            .max_interval = max_interval,
                            .max_buf = max_buf,
                            .is_mjpeg = false
                        };
                    }
                }
                else if (subtype == 0x06 && len >= 5) // VS_FORMAT_MJPEG
                {
                    uint8_t fmt_idx = desc[idx + 3];
                    uint8_t num_frames = desc[idx + 4];
                    g_cur_parsed_fmt_idx = fmt_idx;
                    g_cur_parsed_is_mjpeg = true;
                    LOG_INF("  [VS_FORMAT_MJPEG] FmtIdx=%u, NumFrames=%u", fmt_idx, num_frames);
                }
                else if (subtype == 0x07 && len >= 25) // VS_FRAME_MJPEG
                {
                    uint8_t frame_idx = desc[idx + 3];
                    uint16_t w = desc[idx + 5] | (desc[idx + 6] << 8);
                    uint16_t h = desc[idx + 7] | (desc[idx + 8] << 8);
                    uint32_t max_buf = desc[idx + 17] | (desc[idx + 18] << 8) | (desc[idx + 19] << 16) | (desc[idx + 20] << 24);
                    uint32_t def_interval = desc[idx + 21] | (desc[idx + 22] << 8) | (desc[idx + 23] << 16) | (desc[idx + 24] << 24);
                    uint32_t max_interval = def_interval;
                    uint32_t iv_list[12] = {0};
                    uint8_t iv_cnt = 0;
                    uint8_t interval_type = (len > 25) ? desc[idx + 25] : 0;
                    if (interval_type > 0)
                    {
                        for (uint8_t k = 0; k < interval_type && (26 + k * 4 + 3) < len; k++)
                        {
                            uint32_t iv = desc[idx + 26 + k * 4] | (desc[idx + 26 + k * 4 + 1] << 8) |
                                          (desc[idx + 26 + k * 4 + 2] << 16) | (desc[idx + 26 + k * 4 + 3] << 24);
                            if (iv > max_interval) max_interval = iv;
                            if (iv_cnt < 12) iv_list[iv_cnt++] = iv;
                        }
                    }
                    else if (len >= 34)
                    {
                        uint32_t iv_max = desc[idx + 30] | (desc[idx + 31] << 8) | (desc[idx + 32] << 16) | (desc[idx + 33] << 24);
                        if (iv_max > max_interval) max_interval = iv_max;
                        iv_list[0] = def_interval;
                        iv_cnt = 1;
                        if (iv_max != def_interval) { iv_list[1] = iv_max; iv_cnt = 2; }
                    }
                    uint32_t fps = def_interval ? (10000000 / def_interval) : 0;
                    uint32_t min_fps = max_interval ? (10000000 / max_interval) : 0;
                    LOG_INF("  [Fmt%u:MJPEG Frame #%u] %ux%u @ def=%u fps (min=%u fps, %u intervals), max_buf=%u",
                            g_cur_parsed_fmt_idx, frame_idx, w, h, fps, min_fps, iv_cnt, max_buf);
                    if (g_vs_frame_count < 32)
                    {
                        uvc_frame_info_t *dst = &g_vs_frames[g_vs_frame_count++];
                        memset(dst, 0, sizeof(*dst));
                        dst->fmt_idx = g_cur_parsed_fmt_idx;
                        dst->frame_idx = frame_idx;
                        dst->width = w;
                        dst->height = h;
                        dst->def_interval = def_interval;
                        dst->max_interval = max_interval;
                        dst->num_intervals = iv_cnt;
                        memcpy(dst->intervals, iv_list, sizeof(iv_list));
                        dst->max_buf = max_buf;
                        dst->is_mjpeg = true;
                    }
                }
            }
        }

        idx += len;
    }
}

void usb_host_process(void)
{
    switch (g_dev_state)
    {
        case USB_DEV_STATE_DISCONNECTED:
            /* Direct hardware LNST polling fallback */
            if (!g_device_attached)
            {
                uint8_t lnst = R_USB_HS0->SYSSTS0_b.LNST;
                if (lnst == 1 || lnst == 2)
                {
                    LOG_INF("Hardware LNST detected device: %u (J/K state)!", lnst);
                    g_device_attached = true;
                    g_device_speed = (lnst == 2) ? USB_SPEED_FS : USB_SPEED_LS;
                }
            }

            if (g_device_attached)
            {
                LOG_INF("Starting USB Bus Reset & Enumeration...");
                g_selected_alt = 0;
                g_selected_mps = 0;
                g_vs_alt_count = 0;
                g_vs_frame_count = 0;
                memset(&g_camera_info, 0, sizeof(g_camera_info));
                k_sleep(K_MSEC(100)); // Debounce

                /* Issue Bus Reset */
                R_USBH_PortReset(&g_usb_ctrl);
                k_sleep(K_MSEC(100));

                /* Get negotiated speed */
                usb_speed_t speed = USB_SPEED_FS;
                R_USBH_GetDeviceSpeed(&g_usb_ctrl, &speed);
                g_camera_info.speed = (uint8_t)speed;
                LOG_INF("Device Speed after reset: %s",
                        (speed == USB_SPEED_HS) ? "HIGH-SPEED (480 Mbps)" :
                        (speed == USB_SPEED_FS) ? "FULL-SPEED (12 Mbps)" : "LOW-SPEED");

                /* Open Port for address 0 */
                R_USBH_PortOpen(&g_usb_ctrl, 0);
                k_sleep(K_MSEC(20));

                g_dev_state = USB_DEV_STATE_ATTACHED;
            }
            break;

        case USB_DEV_STATE_ATTACHED:
        {
            LOG_INF("Step 1: Reading Device Descriptor (Addr 0, 18 bytes)...");
            uint8_t desc_buf[18] = {0};

            int ret = send_control_transfer(0, 0x80, USB_REQ_GET_DESCRIPTOR,
                                           (USB_DESC_TYPE_DEVICE << 8), 0, 18, desc_buf);
            if (ret == 0)
            {
                g_camera_info.vendor_id  = desc_buf[8] | (desc_buf[9] << 8);
                g_camera_info.product_id = desc_buf[10] | (desc_buf[11] << 8);
                g_camera_info.bcd_device = desc_buf[12] | (desc_buf[13] << 8);
                g_camera_info.device_class    = desc_buf[4];
                g_camera_info.device_subclass = desc_buf[5];
                g_camera_info.device_protocol = desc_buf[6];
                g_camera_info.max_packet_size0 = desc_buf[7];

                LOG_INF("==============================================");
                LOG_INF(" USB Device Descriptor Detected!");
                LOG_INF("  Vendor ID       : 0x%04X", g_camera_info.vendor_id);
                LOG_INF("  Product ID      : 0x%04X", g_camera_info.product_id);
                LOG_INF("  Device Class    : 0x%02X (Sub: 0x%02X, Proto: 0x%02X)",
                        g_camera_info.device_class, g_camera_info.device_subclass, g_camera_info.device_protocol);
                LOG_INF("  Max Packet Size0: %u bytes", g_camera_info.max_packet_size0);
                LOG_INF("==============================================");

                g_dev_state = USB_DEV_STATE_RESET_COMPLETE;
            }
            else
            {
                LOG_ERR("Failed to get Device Descriptor (%d), retrying...", ret);
                k_sleep(K_MSEC(500));
            }
            break;
        }

        case USB_DEV_STATE_RESET_COMPLETE:
        {
            LOG_INF("Step 2: Assigning Device Address 1...");
            int ret = send_control_transfer(0, 0x00, USB_REQ_SET_ADDRESS, 1, 0, 0, NULL);
            if (ret == 0)
            {
                k_sleep(K_MSEC(20)); // Recovery interval
                R_USBH_PortOpen(&g_usb_ctrl, 1);
                LOG_INF("Device address 1 assigned successfully.");
                g_dev_state = USB_DEV_STATE_ADDRESSED;
            }
            else
            {
                LOG_ERR("Failed to set address: %d", ret);
                k_sleep(K_MSEC(500));
            }
            break;
        }

        case USB_DEV_STATE_ADDRESSED:
        {
            LOG_INF("Step 3: Reading Configuration Descriptor Header...");
            uint8_t cfg_hdr[9] = {0};
            int ret = send_control_transfer(1, 0x80, USB_REQ_GET_DESCRIPTOR,
                                           (USB_DESC_TYPE_CONFIGURATION << 8), 0, 9, cfg_hdr);
            if (ret == 0)
            {
                uint16_t total_len = cfg_hdr[2] | (cfg_hdr[3] << 8);
                LOG_INF("Configuration Descriptor Total Length: %u bytes", total_len);

                if (total_len > 4096) total_len = 4096;
                static uint8_t full_cfg_desc[4096];

                ret = send_control_transfer(1, 0x80, USB_REQ_GET_DESCRIPTOR,
                                           (USB_DESC_TYPE_CONFIGURATION << 8), 0, total_len, full_cfg_desc);
                if (ret == 0)
                {
                    parse_config_descriptor(full_cfg_desc, total_len);

                    LOG_INF("Step 4: Setting Configuration 1...");
                    ret = send_control_transfer(1, 0x00, USB_REQ_SET_CONFIGURATION, 1, 0, 0, NULL);
                    if (ret == 0)
                    {
                        LOG_INF("Configuration 1 set successfully!");
                        g_dev_state = USB_DEV_STATE_CONFIGURED;

                        LOG_INF("==============================================");
                        LOG_INF(" USB CAMERA CONFIGURATION COMPLETE!");
                        LOG_INF("  Camera Type     : %s", g_camera_info.is_uvc ? "UVC (USB Video Class) Camera" : "Standard USB Device");
                        LOG_INF("  Streaming EP    : 0x%02X (%s)",
                                g_camera_info.video_stream_ep,
                                g_camera_info.is_isochronous ? "Isochronous" : "Bulk");
                        LOG_INF("  Selected Alt    : Alt %u, MPS: %u bytes", g_selected_alt, g_selected_mps);
                        LOG_INF("==============================================");
                    }
                }
            }
            break;
        }

        case USB_DEV_STATE_CONFIGURED:
        {
            LOG_INF("==============================================");
            LOG_INF(" High-Speed High-FPS UVC PROBE/COMMIT Survey  ");
            LOG_INF("==============================================");

            uint16_t vs_if = (g_camera_info.vs_interface_num > 0) ? g_camera_info.vs_interface_num : 1;
            k_sleep(K_MSEC(100));

            /* Step 0: Set VS to Alt 0 (Idle) */
            send_control_transfer(1, 0x01, USB_REQ_SET_INTERFACE, 0, vs_if, 0, NULL);
            k_sleep(K_MSEC(50));

            uint16_t probe_len = 26;
            uvc_streaming_control_t probe;
            uvc_streaming_control_t best_probe;
            memset(&best_probe, 0, sizeof(best_probe));
            bool found_fit = false;

            /* Step 1: Survey 1280x720, 640x480, and 320x240 MJPEG bandwidth requirements */
            const uint16_t survey_wh[][2] = { {1280, 720}, {640, 480}, {320, 240} };
            int ret = 0;

            for (int c = 0; c < 3; c++)
            {
                for (int i = 0; i < g_vs_frame_count; i++)
                {
                    if (g_vs_frames[i].is_mjpeg &&
                        g_vs_frames[i].width == survey_wh[c][0] &&
                        g_vs_frames[i].height == survey_wh[c][1])
                    {
                        uvc_frame_info_t *f = &g_vs_frames[i];
                        LOG_INF("--- Surveying MJPEG %ux%u (Fmt=%u, Frame=%u, %u intervals) ---",
                                f->width, f->height, f->fmt_idx, f->frame_idx, f->num_intervals);

                        for (uint8_t k = 0; k < f->num_intervals; k++)
                        {
                            uint32_t iv = f->intervals[k];
                            uint32_t fps = iv ? (10000000 / iv) : 0;

                            memset(&probe, 0, sizeof(probe));
                            probe.bmHint = 0x0001;
                            probe.bFormatIndex = f->fmt_idx;
                            probe.bFrameIndex = f->frame_idx;
                            probe.dwFrameInterval = iv;

                            ret = send_control_transfer(1, 0x21, UVC_SET_CUR, (UVC_VS_PROBE_CONTROL << 8), vs_if, probe_len, (uint8_t *)&probe);
                            k_sleep(K_MSEC(20));

                            memset(&probe, 0, sizeof(probe));
                            ret = send_control_transfer(1, 0xA1, UVC_GET_CUR, (UVC_VS_PROBE_CONTROL << 8), vs_if, probe_len, (uint8_t *)&probe);
                            uint32_t resp_fps = probe.dwFrameInterval ? (10000000 / probe.dwFrameInterval) : 0;
                            bool fits = (ret == 0 && probe.dwMaxPayloadTransferSize > 0 && probe.dwMaxPayloadTransferSize <= 1024);
                            LOG_INF("  [SURVEY] %ux%u @ %u fps (iv=%u) -> Resp: %u fps, Payload=%u B/uframe, MaxSize=%u [%s]",
                                    f->width, f->height, fps, iv, resp_fps,
                                    probe.dwMaxPayloadTransferSize, probe.dwMaxVideoFrameSize,
                                    fits ? "FITS <=1024B!" : "EXCEEDS 1024B");

                            /* Select the HIGHEST FPS at 640x480 that fits <= 1024 B/uframe */
                            if (f->width == 640 && f->height == 480 && fits && !found_fit)
                            {
                                best_probe = probe;
                                g_active_width = f->width;
                                g_active_height = f->height;
                                g_active_target_fps = resp_fps;
                                found_fit = true;
                            }
                        }
                        break;
                    }
                }
            }

            if (found_fit)
            {
                /* Re-apply best_probe via PROBE SET_CUR -> GET_CUR -> COMMIT SET_CUR */
                LOG_INF(">>> LOCKING BEST HIGH-FPS 640x480 MODE: %ux%u @ %u fps (Payload=%u B/uframe)",
                        g_active_width, g_active_height, g_active_target_fps, best_probe.dwMaxPayloadTransferSize);
                probe = best_probe;
                ret = send_control_transfer(1, 0x21, UVC_SET_CUR, (UVC_VS_PROBE_CONTROL << 8), vs_if, probe_len, (uint8_t *)&probe);
                k_sleep(K_MSEC(20));
                memset(&probe, 0, sizeof(probe));
                ret = send_control_transfer(1, 0xA1, UVC_GET_CUR, (UVC_VS_PROBE_CONTROL << 8), vs_if, probe_len, (uint8_t *)&probe);
            }

            /* Step 3: COMMIT SET_CUR */
            LOG_INF("Sending COMMIT SET_CUR (Fmt=%u, Frame=%u, Iv=%u, Payload=%u)...",
                    probe.bFormatIndex, probe.bFrameIndex, probe.dwFrameInterval, probe.dwMaxPayloadTransferSize);
            ret = send_control_transfer(1, 0x21, UVC_SET_CUR, (UVC_VS_COMMIT_CONTROL << 8), vs_if, probe_len, (uint8_t *)&probe);
            LOG_INF("COMMIT SET_CUR ret=%d", ret);
            k_sleep(K_MSEC(50));

            /* Step 4: Dynamically select matching Alt Setting from parsed g_vs_alts[] */
            uint32_t req_payload = probe.dwMaxPayloadTransferSize;
            uint8_t chosen_alt = 0;
            uint16_t chosen_mps = 0;
            uint16_t max_valid_mps = 0;
            uint8_t max_valid_alt = 0;

            for (uint8_t i = 0; i < g_vs_alt_count; i++)
            {
                if (g_vs_alts[i].mult == 0 && g_vs_alts[i].base_mps <= 1024)
                {
                    if (g_vs_alts[i].base_mps > max_valid_mps)
                    {
                        max_valid_mps = g_vs_alts[i].base_mps;
                        max_valid_alt = g_vs_alts[i].alt;
                    }
                    if (g_vs_alts[i].base_mps >= req_payload)
                    {
                        if (chosen_alt == 0 || g_vs_alts[i].base_mps < chosen_mps)
                        {
                            chosen_alt = g_vs_alts[i].alt;
                            chosen_mps = g_vs_alts[i].base_mps;
                        }
                    }
                }
            }

            if (chosen_alt == 0)
            {
                chosen_alt = max_valid_alt;
                chosen_mps = max_valid_mps;
            }

            g_selected_alt = chosen_alt;
            g_selected_mps = chosen_mps;
            g_selected_raw_mps = chosen_mps;
            g_selected_xfer_size = chosen_mps;

            if (ret == 0 && g_selected_alt > 0)
            {
                LOG_INF(">>> UVC Probe / Commit Success! ReqPayload=%u -> Selected Alt %u (MPS=%u bytes)",
                        req_payload, g_selected_alt, g_selected_mps);
                g_dev_state = USB_DEV_STATE_STREAMING_START;
            }
            else
            {
                LOG_ERR("UVC COMMIT or Alt selection failed (ret=%d, alt=%u)", ret, g_selected_alt);
                k_sleep(K_MSEC(1000));
            }
            break;
        }

        case USB_DEV_STATE_STREAMING_START:
        {
            uint16_t vs_if = (g_camera_info.vs_interface_num > 0) ? g_camera_info.vs_interface_num : 1;
            LOG_INF("Activating Video Streaming: Selecting Interface %u Alt %u (Single-Packet MPS: %u bytes)...",
                    vs_if, g_selected_alt, g_selected_mps);

            /* Standard Request: SET_INTERFACE (Alt 6 or matching Alt) */
            int ret = send_control_transfer(1, 0x01, USB_REQ_SET_INTERFACE, g_selected_alt, vs_if, 0, NULL);
            if (ret == 0)
            {
                LOG_INF("SET_INTERFACE (Alt %u) succeeded! Camera streaming started.", g_selected_alt);

                /* Renesas FSP Spec: Wait for camera hardware stabilization before ISO IN start */
                k_sleep(K_MSEC(50));

                /* Open Isochronous Pipe with single-packet wMaxPacketSize (e.g. 944) */
                usb_desc_endpoint_t ep_desc = {
                    .bLength = 7,
                    .bDescriptorType = USB_DESC_TYPE_ENDPOINT,
                    .bEndpointAddress = g_camera_info.video_stream_ep ? g_camera_info.video_stream_ep : 0x81,
                    .bmAttributes = { .xfer = USB_XFER_ISOCHRONOUS },
                    .wMaxPacketSize = g_selected_raw_mps,
                    .bInterval = 1
                };

                fsp_err_t err = R_USBH_EdptOpen(&g_usb_ctrl, 1, &ep_desc);
                if (err == FSP_SUCCESS)
                {
                    LOG_INF("R_USBH_EdptOpen Isochronous Pipe opened for EP 0x%02X (MPS: %u bytes)!",
                            ep_desc.bEndpointAddress, ep_desc.wMaxPacketSize);
                    g_dev_state = USB_DEV_STATE_STREAMING;
                    g_current_frame_bytes = 0;
                    g_jpeg_len = 0;
                    g_jpeg_capturing = false;
                    g_write_slot = 0;
                    g_ready_slot = -1;
                    g_camera_info.frames_received = 0;
                    g_camera_info.bytes_received = 0;
                    g_camera_info.packets_received = 0;
                    g_camera_info.payload_packets = 0;
                }
                else
                {
                    LOG_ERR("R_USBH_EdptOpen failed: %d", err);
                    k_sleep(K_MSEC(1000));
                }
            }
            else
            {
                LOG_ERR("SET_INTERFACE failed: %d", ret);
                k_sleep(K_MSEC(1000));
            }
            break;
        }

        case USB_DEV_STATE_STREAMING:
        {
            /* Fast continuous isochronous receive loop (NO UART delays!) */
            k_sem_reset(&g_xfer_sem);
            fsp_err_t err = R_USBH_XferStart(&g_usb_ctrl, 1, g_camera_info.video_stream_ep,
                                             g_iso_buf, g_selected_xfer_size ? g_selected_xfer_size : g_selected_mps);
            if (err == FSP_SUCCESS)
            {
                int sem_ret = k_sem_take(&g_xfer_sem, K_MSEC(5));
                static uint32_t pkt_count = 0;
                static uint32_t payload_pkt_count = 0;
                pkt_count++;
                g_camera_info.packets_received = pkt_count;

                if (sem_ret == 0 && g_xfer_len >= 2)
                {
                    uint8_t hdr_len = g_iso_buf[0];
                    if (hdr_len < 2 || hdr_len > g_xfer_len)
                    {
                        break;
                    }
                    uint8_t hdr_info = g_iso_buf[1];
                    bool err_bit = (hdr_info & 0x40) != 0;
                    bool eof = (hdr_info & 0x02) != 0;
                    uint8_t cur_fid = hdr_info & 0x01;
                    uint32_t payload = (g_xfer_len > hdr_len) ? (g_xfer_len - hdr_len) : 0;

                    if (err_bit)
                    {
                        /* Camera flagged a UVC payload error: drop current frame cleanly */
                        g_jpeg_capturing = false;
                        g_jpeg_len = 0;
                        payload = 0;
                    }

                    if (payload > 0)
                    {
                        payload_pkt_count++;
                        g_camera_info.payload_packets = payload_pkt_count;
                        g_current_frame_bytes += payload;
                        g_camera_info.bytes_received += payload;

                        /* Detect fresh JPEG SOI (0xFF 0xD8) to start assembling into current write slot */
                        if (!g_jpeg_capturing &&
                            payload >= 2 && g_iso_buf[hdr_len] == 0xFF && g_iso_buf[hdr_len + 1] == 0xD8)
                        {
                            g_jpeg_capturing = true;
                            g_jpeg_len = 0;
                            g_jpeg_cap_fid = cur_fid;
                        }

                        if (g_jpeg_capturing)
                        {
                            if (cur_fid != g_jpeg_cap_fid)
                            {
                                /* Frame transitioned without EOF: restart if new SOI */
                                g_jpeg_capturing = false;
                                if (payload >= 2 && g_iso_buf[hdr_len] == 0xFF && g_iso_buf[hdr_len + 1] == 0xD8)
                                {
                                    g_jpeg_capturing = true;
                                    g_jpeg_len = 0;
                                    g_jpeg_cap_fid = cur_fid;
                                    memcpy(g_mjpeg_slot[g_write_slot], &g_iso_buf[hdr_len], payload);
                                    g_jpeg_len = payload;
                                }
                            }
                            else if (g_jpeg_len + payload <= MJPEG_SLOT_SIZE)
                            {
                                memcpy(&g_mjpeg_slot[g_write_slot][g_jpeg_len], &g_iso_buf[hdr_len], payload);
                                g_jpeg_len += payload;
                            }
                            else
                            {
                                /* Frame overflowed 64KB slot; drop cleanly */
                                g_jpeg_capturing = false;
                                g_jpeg_len = 0;
                            }
                        }
                    }

                    if (eof)
                    {
                        g_camera_info.frames_received++;
                        g_current_frame_bytes = 0;

                        if (g_jpeg_capturing && g_jpeg_len > 1000)
                        {
                            /* Verify JPEG SOI (FF D8) and EOI (FF D9 near tail) before publishing */
                            uint8_t *slot_buf = g_mjpeg_slot[g_write_slot];
                            bool valid_eoi = false;
                            uint32_t tail_start = (g_jpeg_len > 16) ? (g_jpeg_len - 16) : 2;
                            for (uint32_t k = tail_start; k + 1 < g_jpeg_len; k++)
                            {
                                if (slot_buf[k] == 0xFF && slot_buf[k + 1] == 0xD9)
                                {
                                    valid_eoi = true;
                                    break;
                                }
                            }

                            if (slot_buf[0] == 0xFF && slot_buf[1] == 0xD8 && valid_eoi)
                            {
                                /* Publish completed MJPEG frame and select a free slot not held by LCD */
                                k_spinlock_key_t key = k_spin_lock(&g_slot_lock);
                                g_mjpeg_slot_len[g_write_slot] = g_jpeg_len;
                                g_ready_slot = (int8_t)g_write_slot;
                                for (uint8_t s = 0; s < MJPEG_SLOT_COUNT; s++)
                                {
                                    if ((int8_t)s != g_ready_slot && (int8_t)s != g_read_slot)
                                    {
                                        g_write_slot = s;
                                        break;
                                    }
                                }
                                k_spin_unlock(&g_slot_lock, key);

                                k_sem_give(&g_frame_ready_sem);
                            }
                        }
                        g_jpeg_capturing = false;
                        g_jpeg_len = 0;
                    }
                }
            }
            break;
        }

        default:
            break;
    }
}

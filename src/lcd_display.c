/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "lcd_display.h"
#include "tjpgd/tjpgd.h"

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>
#include <string.h>

#include "bsp_api.h"

LOG_MODULE_REGISTER(lcd_display, LOG_LEVEL_INF);

#define PIXEL_SIZE      2 /* RGB565 */
#define FB_SIZE         (LCD_WIDTH * LCD_HEIGHT * PIXEL_SIZE) /* 1,228,800 bytes */
#define SDRAM_BASE_ADDR 0x68000000UL

/* Triple framebuffers in external 64 MB SDRAM */
static uint16_t *const g_fb[3] = {
    (uint16_t *)(SDRAM_BASE_ADDR),
    (uint16_t *)(SDRAM_BASE_ADDR + FB_SIZE),
    (uint16_t *)(SDRAM_BASE_ADDR + FB_SIZE * 2)
};

static const struct device *g_display_dev = NULL;
static uint8_t g_draw_buf = 0;
static const uint8_t g_init_display_buf = 2;

/* TJpgDec work pool (16 KB, sufficient for JD_FASTDECODE == 2) */
static uint8_t g_jd_work[16384] __attribute__((aligned(4)));

/* Staging buffer for injecting standard MJPEG DHT table when absent (UVC AVI1) */
static uint8_t g_jpeg_stage[66560] __attribute__((aligned(4)));

/* Standard ISO/IEC 10918-1 Annex K Huffman Table (DHT) for UVC MJPEG frames */
static const uint8_t g_standard_mjpeg_dht[420] = {
    0xFF, 0xC4, 0x01, 0xA2,
    0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
    0x07, 0x08, 0x09, 0x0A, 0x0B,
    0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
    0x07, 0x08, 0x09, 0x0A, 0x0B,
    0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04,
    0x04, 0x00, 0x00, 0x01, 0x7D, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05,
    0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14,
    0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1,
    0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19,
    0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38,
    0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54,
    0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84,
    0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA,
    0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4,
    0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7,
    0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9,
    0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA,
    0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04,
    0x04, 0x00, 0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05,
    0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32,
    0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52,
    0xF0, 0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1,
    0x17, 0x18, 0x19, 0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37,
    0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53,
    0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67,
    0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82,
    0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95,
    0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8,
    0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2,
    0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5,
    0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8,
    0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA
};

typedef struct {
    const uint8_t *data;
    uint32_t len;
    uint32_t pos;
    uint16_t *fb;
} jpeg_decode_ctx_t;

/* Precomputed aspect-preserving fullscreen (Cover) scale LUTs */
#define MAX_SRC_W 1280
#define MAX_SRC_H 1024
static uint16_t g_x_start[MAX_SRC_W + 1];
static uint16_t g_y_start[MAX_SRC_H + 1];
static uint16_t g_lut_src_w = 0;
static uint16_t g_lut_src_h = 0;

static inline uint16_t rgb565_avg(uint16_t a, uint16_t b)
{
    return (uint16_t)(((a & 0xF7DEu) >> 1) + ((b & 0xF7DEu) >> 1) + (a & b & 0x0821u));
}

static void update_scale_luts(uint16_t src_w, uint16_t src_h)
{
    if (src_w == g_lut_src_w && src_h == g_lut_src_h)
    {
        return;
    }
    if (src_w == 0 || src_h == 0 || src_w > MAX_SRC_W || src_h > MAX_SRC_H)
    {
        return;
    }

    /*
     * Aspect-ratio-preserving fullscreen ("Cover") mapping to 1024x600:
     * For 640x480 -> scale = 1.6x (1024/640), using center 375 lines (y = 52..426 -> 0..599).
     */
    uint32_t crop_x0 = 0;
    uint32_t crop_w = src_w;
    uint32_t crop_y0 = 0;
    uint32_t crop_h = src_h;

    if ((uint32_t)src_w * LCD_HEIGHT < (uint32_t)LCD_WIDTH * src_h)
    {
        /* Source is taller than LCD aspect (e.g. 4:3 -> 1024x600): crop top/bottom evenly */
        crop_h = ((uint32_t)src_w * LCD_HEIGHT) / LCD_WIDTH;
        if (crop_h < 1) crop_h = 1;
        crop_y0 = (src_h - crop_h) / 2;
    }
    else if ((uint32_t)src_w * LCD_HEIGHT > (uint32_t)LCD_WIDTH * src_h)
    {
        /* Source is wider than LCD aspect: crop left/right evenly */
        crop_w = ((uint32_t)src_h * LCD_WIDTH) / LCD_HEIGHT;
        if (crop_w < 1) crop_w = 1;
        crop_x0 = (src_w - crop_w) / 2;
    }

    uint32_t crop_x1 = crop_x0 + crop_w;
    uint32_t crop_y1 = crop_y0 + crop_h;

    for (uint32_t sx = 0; sx <= src_w; sx++)
    {
        if (sx <= crop_x0)
        {
            g_x_start[sx] = 0;
        }
        else if (sx >= crop_x1)
        {
            g_x_start[sx] = LCD_WIDTH;
        }
        else
        {
            g_x_start[sx] = (uint16_t)(((sx - crop_x0) * LCD_WIDTH) / crop_w);
        }
    }

    for (uint32_t sy = 0; sy <= src_h; sy++)
    {
        if (sy <= crop_y0)
        {
            g_y_start[sy] = 0;
        }
        else if (sy >= crop_y1)
        {
            g_y_start[sy] = LCD_HEIGHT;
        }
        else
        {
            g_y_start[sy] = (uint16_t)(((sy - crop_y0) * LCD_HEIGHT) / crop_h);
        }
    }

    g_lut_src_w = src_w;
    g_lut_src_h = src_h;
    LOG_INF("Fullscreen scale LUT ready: %ux%u (crop %u,%u %ux%u) -> %dx%d",
            src_w, src_h, crop_x0, crop_y0, crop_w, crop_h, LCD_WIDTH, LCD_HEIGHT);
}

static size_t tjpgd_in_func(JDEC *jd, uint8_t *buff, size_t nbyte)
{
    jpeg_decode_ctx_t *ctx = (jpeg_decode_ctx_t *)jd->device;
    uint32_t rem = (ctx->pos < ctx->len) ? (ctx->len - ctx->pos) : 0;
    size_t to_read = (nbyte < rem) ? nbyte : rem;

    if (buff != NULL && to_read > 0)
    {
        memcpy(buff, &ctx->data[ctx->pos], to_read);
    }
    ctx->pos += (uint32_t)to_read;
    return to_read;
}

static int tjpgd_out_func(JDEC *jd, void *bitmap, JRECT *rect)
{
    jpeg_decode_ctx_t *ctx = (jpeg_decode_ctx_t *)jd->device;

    /* Early-abort JPEG decoding once raster scan passes bottom of fullscreen crop */
    if (g_y_start[rect->top] >= LCD_HEIGHT)
    {
        return 0; /* Returns JDR_INTR from jd_decomp() */
    }

    /* Fast skip MCUs above top crop or outside horizontal crop */
    if (g_y_start[rect->bottom + 1] <= g_y_start[rect->top] ||
        g_x_start[rect->right + 1] <= g_x_start[rect->left])
    {
        return 1;
    }

    const uint16_t *src = (const uint16_t *)bitmap;
    int w = rect->right - rect->left + 1;
    int h = rect->bottom - rect->top + 1;
    uint16_t row_dx_start = g_x_start[rect->left];
    uint16_t row_dx_end = g_x_start[rect->right + 1];
    uint32_t out_w = (uint32_t)(row_dx_end - row_dx_start);
    size_t copy_bytes = out_w * sizeof(uint16_t);

    /* Expand each MCU row in zero-wait internal SRAM first, then burst-write to SDRAM */
    uint16_t line_buf[64] __attribute__((aligned(4)));
    if (out_w > 64U)
    {
        return 1;
    }

    for (int y = 0; y < h; y++)
    {
        int sy = rect->top + y;
        uint16_t dy0 = g_y_start[sy];
        uint16_t dy1 = g_y_start[sy + 1];
        if (dy1 <= dy0)
        {
            continue;
        }

        const uint16_t *src_row = &src[y * w];
        uint16_t *out = line_buf;

        for (int x = 0; x < w; x++)
        {
            int sx = rect->left + x;
            uint16_t dx0 = g_x_start[sx];
            uint16_t dx1 = g_x_start[sx + 1];
            uint16_t span = dx1 - dx0;
            if (span == 0)
            {
                continue;
            }

            uint16_t p = src_row[x];
            *out++ = p;
            if (span > 1)
            {
                uint16_t p_next = (x + 1 < w) ? src_row[x + 1] : p;
                *out++ = rgb565_avg(p, p_next);
                for (uint16_t k = 2; k < span; k++)
                {
                    *out++ = p_next;
                }
            }
        }

        for (uint16_t dy = dy0; dy < dy1; dy++)
        {
            memcpy(&ctx->fb[(uint32_t)dy * LCD_WIDTH + row_dx_start],
                   line_buf,
                   copy_bytes);
        }
    }
    return 1;
}

static void draw_background_and_frame(uint16_t *fb)
{
    /* Clean black initial background for fullscreen video */
    memset(fb, 0, FB_SIZE);
}

int lcd_display_init(void)
{
    LOG_INF("Initializing SDRAM Triple Buffer & GLCDC LCD (1024x600 RGB565)...");

    /* Set AXI Bus Arbitration to Fixed Priority (Group 3 = GLCDC) as proven in d2_test */
    for (int i = 0; i < 18; i++)
    {
        R_BUS->BUSS[i].CNT = 0x0013;
    }

    /* Initialize all 3 SDRAM framebuffers */
    for (int b = 0; b < 3; b++)
    {
        draw_background_and_frame(g_fb[b]);
    }
    __DSB();

    g_display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    if (!device_is_ready(g_display_dev))
    {
        LOG_ERR("GLCDC Display device is not ready!");
        return -ENODEV;
    }

    /* Turn off backlight while resetting the LCD panel (prevents white flash on cold boot) */
    display_blanking_on(g_display_dev);

    /* Robust cold-boot hardware reset sequence for LCD panel (DISP_RST -> P606, matching d2_test) */
    const struct device *gpio6 = DEVICE_DT_GET(DT_NODELABEL(ioport6));
    if (device_is_ready(gpio6))
    {
        gpio_pin_configure(gpio6, 6, GPIO_OUTPUT_ACTIVE);
        gpio_pin_set(gpio6, 6, 1);
        k_msleep(500);
        gpio_pin_set(gpio6, 6, 0);
        k_msleep(200);
        gpio_pin_set(gpio6, 6, 1);
        k_msleep(500);
    }

    /* Start GLCDC pixel clock & sync signals first with an initial black frame */
    struct display_buffer_descriptor desc = {
        .buf_size = FB_SIZE,
        .width = LCD_WIDTH,
        .height = LCD_HEIGHT,
        .pitch = LCD_WIDTH,
    };
    (void)display_write(g_display_dev, 0, 0, &desc, g_fb[g_init_display_buf]);
    k_msleep(50);

    /* Enable backlight only after panel reset & GLCDC sync are completely stable */
    display_blanking_off(g_display_dev);

    /* Enable GLCDC Layer 1 underflow detection flag (polling monitor, no IRQ) */
    R_GLCDC->SYSCNT.STCLR_b.L1UNDFCLR = 1U;
    R_GLCDC->SYSCNT.DTCTEN_b.L1UNDFDTC = 1U;

    LOG_INF("GLCDC LCD (1024x600) initialized and backlight enabled! (BUSSABT0.ECBI=0x%08X, BUSMABT=0x%08X)",
            (unsigned int)R_BUS->BUSSABT0.ECBI, (unsigned int)R_BUS->BUSMABT);
    return 0;
}

int lcd_display_mjpeg_frame(const uint8_t *mjpeg_data, uint32_t mjpeg_len, uint32_t *out_decode_ms)
{
    if (!g_display_dev || !mjpeg_data || mjpeg_len < 64)
    {
        return -EINVAL;
    }

    int64_t t0 = k_uptime_get();

    /* Check for DHT (0xFF 0xC4) and SOS (0xFF 0xDA) in header (first ~1 KB) */
    bool has_dht = false;
    int sos_pos = -1;
    uint32_t scan_limit = (mjpeg_len > 2048) ? 2048 : mjpeg_len;
    for (uint32_t i = 2; i + 1 < scan_limit; i++)
    {
        if (mjpeg_data[i] == 0xFF)
        {
            if (mjpeg_data[i + 1] == 0xC4)
            {
                has_dht = true;
            }
            else if (mjpeg_data[i + 1] == 0xDA)
            {
                sos_pos = (int)i;
                break;
            }
        }
    }

    /* Verify JPEG RST marker sequence (FF D0..D7) after SOS to reject any packet-loss frames */
    if (sos_pos > 0)
    {
        uint8_t expected_rst = 0;
        for (uint32_t i = (uint32_t)sos_pos + 2; i + 1 < mjpeg_len; i++)
        {
            if (mjpeg_data[i] == 0xFF)
            {
                uint8_t m = mjpeg_data[i + 1];
                if (m >= 0xD0 && m <= 0xD7)
                {
                    if ((m & 0x07U) != expected_rst)
                    {
                        return -EILSEQ;
                    }
                    expected_rst = (expected_rst + 1U) & 0x07U;
                    i++;
                }
                else if (m == 0xD9)
                {
                    break;
                }
                else if (m == 0x00)
                {
                    i++;
                }
            }
        }
    }

    const uint8_t *dec_ptr = mjpeg_data;
    uint32_t dec_len = mjpeg_len;

    if (!has_dht && sos_pos > 0 && (mjpeg_len + sizeof(g_standard_mjpeg_dht)) <= sizeof(g_jpeg_stage))
    {
        memcpy(g_jpeg_stage, mjpeg_data, (size_t)sos_pos);
        memcpy(g_jpeg_stage + sos_pos, g_standard_mjpeg_dht, sizeof(g_standard_mjpeg_dht));
        memcpy(g_jpeg_stage + sos_pos + sizeof(g_standard_mjpeg_dht),
               mjpeg_data + sos_pos,
               mjpeg_len - (uint32_t)sos_pos);
        dec_ptr = g_jpeg_stage;
        dec_len = mjpeg_len + sizeof(g_standard_mjpeg_dht);
    }

    jpeg_decode_ctx_t ctx = {
        .data = dec_ptr,
        .len = dec_len,
        .pos = 0,
        .fb = g_fb[g_draw_buf],
    };

    JDEC jdec;
    JRESULT res = jd_prepare(&jdec, tjpgd_in_func, g_jd_work, sizeof(g_jd_work), &ctx);
    if (res != JDR_OK)
    {
        return -(int)res;
    }

    /* Prepare aspect-preserving fullscreen (1024x600 Cover) LUTs */
    update_scale_luts(jdec.width, jdec.height);

    res = jd_decomp(&jdec, tjpgd_out_func, 0);
    if (res != JDR_OK && res != JDR_INTR)
    {
        return -(int)res;
    }

    /* RA8P1 D-Cache is forced Write-Through: DSB ensures all write-buffer pixels reach SDRAM */
    __DSB();

    if (R_GLCDC->SYSCNT.STMON_b.L1UNDF)
    {
        R_GLCDC->SYSCNT.STCLR_b.L1UNDFCLR = 1U;
        LOG_WRN("GLCDC Layer 1 FIFO UNDERFLOW detected!");
    }

    struct display_buffer_descriptor desc = {
        .buf_size = FB_SIZE,
        .width = LCD_WIDTH,
        .height = LCD_HEIGHT,
        .pitch = LCD_WIDTH,
    };
    int err = display_write(g_display_dev, 0, 0, &desc, g_fb[g_draw_buf]);
    if (err != 0)
    {
        return err;
    }

    /* Simple cyclic triple-buffer rotation (0 -> 1 -> 2 -> 0) so we never draw into active/previous FB */
    g_draw_buf = (uint8_t)((g_draw_buf + 1U) % 3U);

    if (out_decode_ms)
    {
        *out_decode_ms = (uint32_t)(k_uptime_get() - t0);
    }
    return 0;
}

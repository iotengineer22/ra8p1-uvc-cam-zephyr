/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <string.h>

#include "bsp_api.h"
#include "dave_driver.h"
#include "r_drw_base.h"
#include "mipi_vin_config.h"
#include "camera_layer.h"
#include "usb_host_fsp.h"
#include "usb_decoder.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

/* Display geometry: 1024x600 RGB565, split Left (MIPI) / Right (USB) at 512x384 (4:3) */
#define DISPLAY_HSIZE   1024
#define DISPLAY_VSIZE   600
#define FB_SIZE         (DISPLAY_HSIZE * DISPLAY_VSIZE * 2) /* 1,228,800 bytes */
#define SDRAM_BASE_ADDR 0x68000000UL

#define PANE_W          512
#define PANE_H          384
#define PANE_Y          ((DISPLAY_VSIZE - PANE_H) / 2) /* 108 */
#define LEFT_X          0
#define RIGHT_X         512

/* Triple Framebuffers in External 64 MB SDRAM */
static uint8_t *const g_fb[3] = {
    (uint8_t *)(SDRAM_BASE_ADDR),
    (uint8_t *)(SDRAM_BASE_ADDR + FB_SIZE),
    (uint8_t *)(SDRAM_BASE_ADDR + FB_SIZE * 2)
};

/* PI4IOE5V6408 I/O Expander U15 on EK-RA8P1 (I2C1, 7-bit address 0x43) */
#define EXPANDER_I2C_ADDR    0x43
#define EXP_REG_DEV_ID       0x01
#define EXP_REG_IO_DIR       0x03
#define EXP_REG_OUT_STATE    0x05
#define EXP_REG_OUT_HIZ      0x07

static const struct device *i2c1_dev = DEVICE_DT_GET(DT_NODELABEL(iic1));
static const struct gpio_dt_spec led1 = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led0), gpios, {0});
static const struct device *g_display_dev = NULL;
static d2_device *g_d2_handle = NULL;

/* Dedicated MJPEG copy buffer for the USB decode thread */
static uint8_t g_decode_buf[65536] __attribute__((aligned(4)));

/* Live telemetry counters */
static volatile uint32_t g_lcd_frames = 0;

/* Thread 1: High-priority USBHS Isochronous Capture Thread */
#define USB_THREAD_STACK_SIZE  8192
#define USB_THREAD_PRIORITY    3
K_THREAD_STACK_DEFINE(g_usb_thread_stack, USB_THREAD_STACK_SIZE);
static struct k_thread g_usb_thread_data;

/* Thread 2: D/AVE 2D Split-Screen Compositor & GLCDC VSYNC Thread */
#define COMP_THREAD_STACK_SIZE 16384
#define COMP_THREAD_PRIORITY   6
K_THREAD_STACK_DEFINE(g_comp_thread_stack, COMP_THREAD_STACK_SIZE);
static struct k_thread g_comp_thread_data;

/* Cache flush hooks required by D/AVE 2D (safe under Write-Through DCache) */
d1_int_t d1_cacheflush(d1_device *handle, d1_int_t memtype)
{
    ARG_UNUSED(handle);
    ARG_UNUSED(memtype);
    __DSB();
    return 1;
}

d1_int_t d1_cacheblockflush(d1_device *handle, d1_int_t memtype, const void *ptr, d1_uint_t size)
{
    ARG_UNUSED(handle);
    ARG_UNUSED(memtype);
    ARG_UNUSED(ptr);
    ARG_UNUSED(size);
    __DSB();
    return 1;
}

static void sdram_self_test(void)
{
    volatile uint32_t *p_sdram = (volatile uint32_t *)SDRAM_BASE_ADDR;
    bool ok = true;

    for (uint32_t i = 0; i < 1024; i++)
    {
        p_sdram[i] = 0x55AA55AAU ^ i;
    }
    __DSB();
    SCB_InvalidateDCache_by_Addr((void *)SDRAM_BASE_ADDR, 1024 * (int32_t)sizeof(uint32_t));

    for (uint32_t i = 0; i < 1024; i++)
    {
        if (p_sdram[i] != (0x55AA55AAU ^ i))
        {
            LOG_ERR("SDRAM check failed at %u: got 0x%08X", i, (unsigned int)p_sdram[i]);
            ok = false;
            break;
        }
    }
    if (ok)
    {
        LOG_INF("External SDRAM (0x68000000) verification SUCCESS!");
    }
}

static void configure_io_expander_for_usbhs_host(void)
{
    if (!device_is_ready(i2c1_dev))
    {
        LOG_ERR("I2C1 device not ready for U15!");
        return;
    }

    uint8_t dev_id = 0;
    if (i2c_reg_read_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_DEV_ID, &dev_id) != 0)
    {
        LOG_ERR("Failed to communicate with U15 I/O Expander (0x%02X)!", EXPANDER_I2C_ADDR);
        return;
    }

    LOG_INF("Found U15 (PI4IOE5V6408) I/O Expander! Device ID: 0x%02X", dev_id);

    /* Configure Pin 7 (SW4-8 / USBHS Host Mode) to OUTPUT HIGH without altering other pins */
    uint8_t dir = 0, out = 0, hiz = 0;
    i2c_reg_read_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_IO_DIR, &dir);
    i2c_reg_read_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_OUT_STATE, &out);
    i2c_reg_read_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_OUT_HIZ, &hiz);

    dir |= (1U << 7);
    out |= (1U << 7);
    hiz &= ~(1U << 7);

    i2c_reg_write_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_OUT_STATE, out);
    i2c_reg_write_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_IO_DIR, dir);
    i2c_reg_write_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_OUT_HIZ, hiz);
    k_msleep(50);

    LOG_INF("Configured U15 Pin 7 (USBHS Host Mode) to OUTPUT HIGH");
}

static int init_lcd_and_dave2d(void)
{
    /* Set AXI Bus Slave Arbitration to Fixed Priority (Group 3 = GLCDC) */
    for (int i = 0; i < 18; i++)
    {
        R_BUS->BUSS[i].CNT = 0x0013;
    }

    /* Clear all 3 SDRAM framebuffers to black */
    memset(g_fb[0], 0, FB_SIZE);
    memset(g_fb[1], 0, FB_SIZE);
    memset(g_fb[2], 0, FB_SIZE);
    __DSB();

    g_display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    if (!device_is_ready(g_display_dev))
    {
        LOG_ERR("GLCDC Display device is not ready!");
        return -ENODEV;
    }

    /* Turn off backlight during cold-boot LCD reset */
    display_blanking_on(g_display_dev);

    /* Robust hardware reset sequence for LCD panel (DISP_RST -> P606) */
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

    /* Initialize D/AVE 2D hardware graphics engine */
    g_d2_handle = d2_opendevice(0);
    if (!g_d2_handle)
    {
        LOG_ERR("Failed to open D/AVE 2D engine!");
        return -EIO;
    }
    d2_inithw(g_d2_handle, 0);
    d2_setblendmode(g_d2_handle, d2_bm_one, d2_bm_zero);
    d2_setalphamode(g_d2_handle, d2_am_constant);
    d2_setalpha(g_d2_handle, 0xFF);
    d2_setantialiasing(g_d2_handle, 0);

    /* Start GLCDC pixel clock & sync with initial black buffer, then enable backlight */
    struct display_buffer_descriptor desc = {
        .buf_size = FB_SIZE,
        .width    = DISPLAY_HSIZE,
        .height   = DISPLAY_VSIZE,
        .pitch    = DISPLAY_HSIZE,
    };
    (void)display_write(g_display_dev, 0, 0, &desc, g_fb[2]);
    k_msleep(50);
    display_blanking_off(g_display_dev);

    LOG_INF("GLCDC (1024x600) & D/AVE 2D initialized successfully!");
    return 0;
}

static void draw_pane_border(d2_device *d2, int x, int y, int w, int h, d2_color color)
{
    int x2 = x + w - 1;
    int y2 = y + h - 1;
    d2_setcolor(d2, 0, color);
    d2_renderline(d2, (d2_point)(x << 4),  (d2_point)(y << 4),  (d2_point)(x2 << 4), (d2_point)(y << 4),  2 << 4, 0);
    d2_renderline(d2, (d2_point)(x << 4),  (d2_point)(y2 << 4), (d2_point)(x2 << 4), (d2_point)(y2 << 4), 2 << 4, 0);
    d2_renderline(d2, (d2_point)(x << 4),  (d2_point)(y << 4),  (d2_point)(x << 4),  (d2_point)(y2 << 4), 2 << 4, 0);
    d2_renderline(d2, (d2_point)(x2 << 4), (d2_point)(y << 4),  (d2_point)(x2 << 4), (d2_point)(y2 << 4), 2 << 4, 0);
}

static void compositor_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    uint8_t draw_buf = 0;
    bool cleared[3] = {false, false, false};

    struct display_buffer_descriptor desc = {
        .buf_size = FB_SIZE,
        .width    = DISPLAY_HSIZE,
        .height   = DISPLAY_VSIZE,
        .pitch    = DISPLAY_HSIZE,
    };

    LOG_INF("[Compositor] Started (Left: MIPI-CSI2 512x384 | Right: USB UVC 512x384)");

    while (1)
    {
        uint8_t *mipi_buf = p_camera_capture_buffer_stored;
        uint16_t *usb_buf = NULL;
        uint16_t usb_w = 0, usb_h = 0;
        bool has_usb = usb_decoder_get_latest(&usb_buf, &usb_w, &usb_h);

        d2_startframe(g_d2_handle);
        d2_framebuffer(g_d2_handle, g_fb[draw_buf], DISPLAY_HSIZE, DISPLAY_HSIZE, DISPLAY_VSIZE, d2_mode_rgb565);

        if (!cleared[draw_buf])
        {
            d2_clear(g_d2_handle, 0xFF0A0D14);
            cleared[draw_buf] = true;
        }

        /* Left Pane (X=0..511, Y=108..491): MIPI-CSI2 OV5640 (320x240 -> 512x384 bilinear) */
        if (mipi_buf != NULL)
        {
            d2_setblitsrc(g_d2_handle, (void *)mipi_buf, 320, 320, 240, d2_mode_rgb565);
            d2_blitcopy(g_d2_handle,
                        320, 240,
                        0, 0,
                        PANE_W << 4, PANE_H << 4,
                        LEFT_X << 4, PANE_Y << 4,
                        d2_tm_filter);
        }
        else
        {
            d2_setcolor(g_d2_handle, 0, 0xFF141C14);
            d2_renderbox(g_d2_handle, LEFT_X << 4, PANE_Y << 4, PANE_W << 4, PANE_H << 4);
        }
        draw_pane_border(g_d2_handle, LEFT_X + 1, PANE_Y, PANE_W - 2, PANE_H, 0xFF00E676); /* Green */

        /* Right Pane (X=512..1023, Y=108..491): USB UVC C270 (640x480 -> 512x384 bilinear) */
        if (has_usb && usb_buf != NULL)
        {
            d2_setblitsrc(g_d2_handle, (void *)usb_buf, (d2_s32)usb_w, (d2_s32)usb_w, (d2_s32)usb_h, d2_mode_rgb565);
            d2_blitcopy(g_d2_handle,
                        (d2_s32)usb_w, (d2_s32)usb_h,
                        0, 0,
                        PANE_W << 4, PANE_H << 4,
                        RIGHT_X << 4, PANE_Y << 4,
                        d2_tm_filter);
        }
        else
        {
            d2_setcolor(g_d2_handle, 0, 0xFF101824);
            d2_renderbox(g_d2_handle, RIGHT_X << 4, PANE_Y << 4, PANE_W << 4, PANE_H << 4);
        }
        draw_pane_border(g_d2_handle, RIGHT_X + 1, PANE_Y, PANE_W - 2, PANE_H, 0xFF00E5FF); /* Cyan */

        d2_endframe(g_d2_handle);
        __DSB();
        d2_flushframe(g_d2_handle);

        /* Submit composed frame to GLCDC with VSYNC synchronization */
        int err = display_write(g_display_dev, 0, 0, &desc, g_fb[draw_buf]);
        if (err == 0)
        {
            g_lcd_frames++;
            draw_buf = (uint8_t)((draw_buf + 1U) % 3U);
        }
        else
        {
            k_msleep(5);
        }
    }
}

static void usb_capture_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    LOG_INF("[USB Thread] Entering USBHS Host polling loop...");
    while (1)
    {
        usb_host_process();
        if (usb_host_get_state() != USB_DEV_STATE_STREAMING)
        {
            k_sleep(K_MSEC(10));
        }
    }
}

int main(void)
{
    LOG_INF("==================================================================");
    LOG_INF(" EK-RA8P1 Dual Camera: Left MIPI-CSI2 (OV5640) | Right USB (C270) ");
    LOG_INF("==================================================================");

    /* 0. Immediately turn off LCD backlight before camera power-up to minimize 5V inrush */
    const struct device *disp_early = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    if (device_is_ready(disp_early))
    {
        display_blanking_on(disp_early);
    }

    /* 1. Cold-start power stabilization wait */
    k_msleep(500);

    if (device_is_ready(led1.port))
    {
        gpio_pin_configure_dt(&led1, GPIO_OUTPUT_ACTIVE);
    }

    /* 2. SDRAM verification & USB RGB565 double-buffer init */
    sdram_self_test();
    usb_decoder_init();

    /* 3. Power up USBHS VBUS (C270) & MIPI OV5640 FIRST while LCD is off/in-reset,
     *    so camera 5V inrush current finishes completely before LCD panel init! */
    configure_io_expander_for_usbhs_host();
    LOG_INF("[Init] Initializing USBHS Host & enabling 5V VBUS (LCD still off)...");
    bool usb_ok = (usb_host_fsp_init() == 0);
    if (!usb_ok)
    {
        LOG_ERR("[Init] usb_host_fsp_init failed!");
    }

    LOG_INF("[Init] Initializing MIPI-CSI2 Camera (OV5640)...");
    if (camera_init(false) == 0)
    {
        camera_image_buffer_initialize();
        camera_capture_start();
        LOG_INF("[Init] MIPI-CSI2 OV5640 capture started successfully!");
    }
    else
    {
        LOG_WRN("[Init] MIPI-CSI2 OV5640 not detected or init failed (continuing with USB camera).");
    }

    /* 4. Wait for 5V rail to settle completely after both cameras powered on, then reset & start LCD */
    k_msleep(300);
    if (init_lcd_and_dave2d() != 0)
    {
        LOG_ERR("LCD / D/AVE 2D initialization failed!");
        return -1;
    }

    /* 5. Launch Compositor Thread (Priority 6) & USBHS Capture Thread (Priority 3) */
    k_thread_create(&g_comp_thread_data, g_comp_thread_stack,
                    K_THREAD_STACK_SIZEOF(g_comp_thread_stack),
                    compositor_thread, NULL, NULL, NULL,
                    COMP_THREAD_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&g_comp_thread_data, "compositor");

    if (usb_ok)
    {
        k_thread_create(&g_usb_thread_data, g_usb_thread_stack,
                        K_THREAD_STACK_SIZEOF(g_usb_thread_stack),
                        usb_capture_thread, NULL, NULL, NULL,
                        USB_THREAD_PRIORITY, 0, K_NO_WAIT);
        k_thread_name_set(&g_usb_thread_data, "usb_uvc");
    }

    /* 7. Main Thread (Priority 8): Decode USB MJPEG frames to SDRAM RGB565 double-buffer */
    k_thread_priority_set(k_current_get(), 8);

    int64_t last_stat_ms = k_uptime_get();
    uint32_t last_lcd_frames = 0;
    uint32_t last_mipi_frames = 0;
    uint32_t last_usb_frames = 0;
    uint32_t dec_frames = 0;
    uint32_t dec_errors = 0;
    uint32_t dec_ms_acc = 0;
    uint32_t last_frame_bytes = 0;

    while (1)
    {
        uint32_t frame_len = 0;
        if (usb_host_wait_frame(g_decode_buf, sizeof(g_decode_buf), &frame_len, K_MSEC(500)) == 0)
        {
            uint32_t dec_ms = 0;
            int rc = usb_decoder_decode_mjpeg(g_decode_buf, frame_len, &dec_ms);
            if (rc == 0)
            {
                dec_frames++;
                dec_ms_acc += dec_ms;
                last_frame_bytes = frame_len;
                /* Yield briefly so lower-priority Zephyr deferred-log thread always runs */
                k_msleep(1);
            }
            else
            {
                dec_errors++;
                if (dec_errors <= 5)
                {
                    LOG_WRN("[USB Decode] Frame drop/error: %d (len=%u)", rc, frame_len);
                }
            }
        }

        int64_t now = k_uptime_get();
        if (now - last_stat_ms >= 2000)
        {
            if (device_is_ready(led1.port))
            {
                gpio_pin_toggle_dt(&led1);
            }
            const usb_camera_info_t *cam = usb_host_get_device_info();
            uint32_t elapsed = (uint32_t)(now - last_stat_ms);

            uint32_t cur_lcd  = g_lcd_frames;
            uint32_t cur_mipi = g_mipi_frames_received;
            uint32_t cur_usb  = cam->frames_received;

            float lcd_fps  = (float)(cur_lcd  - last_lcd_frames)  * 1000.0f / (float)elapsed;
            float mipi_fps = (float)(cur_mipi - last_mipi_frames) * 1000.0f / (float)elapsed;
            float usb_fps  = (float)(cur_usb  - last_usb_frames)  * 1000.0f / (float)elapsed;
            float dec_fps  = (float)dec_frames * 1000.0f / (float)elapsed;
            uint32_t avg_dec_ms = dec_frames ? (dec_ms_acc / dec_frames) : 0;

            LOG_INF("[DUAL LIVE] LCD: %.1f fps | MIPI: %.1f fps | USB: %.1f fps | Dec: %.1f fps (%u ms, %u B) | Err: %u",
                    (double)lcd_fps, (double)mipi_fps, (double)usb_fps,
                    (double)dec_fps, avg_dec_ms, last_frame_bytes, dec_errors);

            last_stat_ms = now;
            last_lcd_frames = cur_lcd;
            last_mipi_frames = cur_mipi;
            last_usb_frames = cur_usb;
            dec_frames = 0;
            dec_ms_acc = 0;
        }
    }

    return 0;
}

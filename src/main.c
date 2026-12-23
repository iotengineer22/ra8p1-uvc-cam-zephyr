/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include <stdio.h>

#include "usb_host_fsp.h"
#include "lcd_display.h"
#include "bsp_api.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

/* PI4IOE5V6408 I/O Expander U15 on EK-RA8P1 (I2C1, 7-bit address 0x43) */
#define EXPANDER_I2C_ADDR    0x43
#define EXP_REG_DEV_ID       0x01
#define EXP_REG_IO_DIR       0x03
#define EXP_REG_OUT_STATE    0x05
#define EXP_REG_OUT_HIZ      0x07
#define EXP_REG_IN_STATE     0x0F

static const struct device *i2c1_dev = DEVICE_DT_GET(DT_NODELABEL(iic1));
static const struct gpio_dt_spec led1 = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led0), gpios, {0});

/* Dedicated MJPEG copy buffer for the LCD decode thread */
static uint8_t g_decode_buf[65536] __attribute__((aligned(4)));

/* High-priority USB High-Speed Capture Thread */
#define USB_THREAD_STACK_SIZE 8192
#define USB_THREAD_PRIORITY   3

K_THREAD_STACK_DEFINE(g_usb_thread_stack, USB_THREAD_STACK_SIZE);
static struct k_thread g_usb_thread_data;

static void configure_io_expander_for_usbhs_host(void)
{
    if (!device_is_ready(i2c1_dev))
    {
        LOG_ERR("I2C1 device not ready!");
        return;
    }

    uint8_t dev_id = 0;
    if (i2c_reg_read_byte(i2c1_dev, EXPANDER_I2C_ADDR, EXP_REG_DEV_ID, &dev_id) != 0)
    {
        LOG_ERR("Failed to communicate with U15 I/O Expander (0x%02X)!", EXPANDER_I2C_ADDR);
        return;
    }

    LOG_INF("Found U15 (PI4IOE5V6408) I/O Expander! Device ID: 0x%02X", dev_id);

    /* Configure Pin 7 (SW4-8 / USBHS Host Mode) to OUTPUT HIGH */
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
    k_sleep(K_MSEC(50));

    LOG_INF("Configured U15 Pin 7 (USBHS Host Mode) to OUTPUT HIGH");
}

static void usb_capture_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    LOG_INF("[USB Thread] Starting USBHS Host Controller...");
    if (usb_host_fsp_init() != 0)
    {
        LOG_ERR("[USB Thread] usb_host_fsp_init failed!");
        return;
    }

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
    LOG_INF("==========================================================");
    LOG_INF(" EK-RA8P1 Phase 3: Live USB UVC Camera -> GLCDC LCD (RGB565)");
    LOG_INF("==========================================================");

    /* Cold-start power rail stabilization wait (3.3V / 5V / SDRAM / LCD / I2C) */
    k_msleep(500);

    if (device_is_ready(led1.port))
    {
        gpio_pin_configure_dt(&led1, GPIO_OUTPUT_ACTIVE);
    }

    /* 1. Configure U15 I/O Expander for USBHS Host Mode (before GLCDC/USB start) */
    configure_io_expander_for_usbhs_host();

    /* 2. Initialize SDRAM Triple Buffer + GLCDC LCD (1024x600 RGB565) */
    if (lcd_display_init() != 0)
    {
        LOG_ERR("LCD initialization failed!");
        return -1;
    }

    /* 3. Launch High-Priority USBHS Capture Thread (Priority 3) */
    k_thread_create(&g_usb_thread_data, g_usb_thread_stack,
                    K_THREAD_STACK_SIZEOF(g_usb_thread_stack),
                    usb_capture_thread, NULL, NULL, NULL,
                    USB_THREAD_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&g_usb_thread_data, "usb_uvc");

    /* 4. Main Thread (Priority 8): Decode MJPEG frames and render to GLCDC LCD */
    k_thread_priority_set(k_current_get(), 8);

    int64_t last_stat_ms = k_uptime_get();
    uint32_t last_usb_frames = 0;
    uint32_t lcd_frames = 0;
    uint32_t decode_errors = 0;
    uint32_t decode_ms_acc = 0;
    uint32_t last_frame_bytes = 0;

    LOG_INF("[LCD Thread] Ready. Waiting for live MJPEG frames from USBHS...");

    while (1)
    {
        uint32_t frame_len = 0;
        if (usb_host_wait_frame(g_decode_buf, sizeof(g_decode_buf), &frame_len, K_MSEC(500)) == 0)
        {
            uint32_t dec_ms = 0;
            int rc = lcd_display_mjpeg_frame(g_decode_buf, frame_len, &dec_ms);
            if (rc == 0)
            {
                lcd_frames++;
                decode_ms_acc += dec_ms;
                last_frame_bytes = frame_len;
            }
            else
            {
                decode_errors++;
                if (decode_errors <= 5)
                {
                    LOG_WRN("[LCD Thread] JPEG decode error: %d (len=%u)", rc, frame_len);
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
            uint32_t usb_delta = cam->frames_received - last_usb_frames;
            float usb_fps = (float)usb_delta * 1000.0f / (float)elapsed;
            float lcd_fps = (float)lcd_frames * 1000.0f / (float)elapsed;
            uint32_t avg_dec_ms = lcd_frames ? (decode_ms_acc / lcd_frames) : 0;

            LOG_INF("[LIVE] USB: %.1f fps | LCD: %.1f fps | Decode+Swap: %u ms | Frame: %u B | Err: %u",
                    (double)usb_fps, (double)lcd_fps, avg_dec_ms, last_frame_bytes, decode_errors);

            last_stat_ms = now;
            last_usb_frames = cam->frames_received;
            lcd_frames = 0;
            decode_ms_acc = 0;
        }
    }

    return 0;
}

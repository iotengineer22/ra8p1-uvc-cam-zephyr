[日本語版 (README_jp.md)](README_jp.md) | [Repository Root (../README.md)](../README.md)

# EK-RA8P1 Dual Camera Live Display: MIPI-CSI2 (OV5640) + USB 2.0 HS UVC (C270)

Simultaneous dual-camera live streaming and side-by-side split-screen display on the **Renesas EK-RA8P1** (Arm Cortex-M85 @ 1 GHz) running **Zephyr RTOS**.

Two completely different camera interfaces run concurrently on a single MCU and are composited in real time onto a **1024×600 parallel TFT-LCD (`RTKLCDPAR1S00001BE`)** using the **D/AVE 2D (DRW) hardware GPU**:
- **Left Pane (Green Border, `512×384`)**: **MIPI-CSI2** camera (OmniVision **OV5640**, `320×240` → D/AVE 2D 1.6× bilinear upscale)
- **Right Pane (Cyan Border, `512×384`)**: **USB 2.0 High-Speed UVC** webcam (Logitech / Logicool **C270**, `640×480 @ 25 fps` MJPEG → TJpgDec RGB565 → D/AVE 2D 0.8× bilinear downscale)

## Demo Videos

### 1. Full Walkthrough & Live Demo (47 fps D/AVE 2D Split-Screen)
[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Walkthrough](https://img.youtube.com/vi/hJ7Y1E1FOMw/maxresdefault.jpg)](https://youtu.be/hJ7Y1E1FOMw)

▶ Watch on YouTube: https://youtu.be/hJ7Y1E1FOMw

### 2. Hardware Test Clip
[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Live Demo](https://img.youtube.com/vi/mBpvCpDdOd4/maxresdefault.jpg)](https://youtu.be/mBpvCpDdOd4)

▶ Watch on YouTube: https://youtu.be/mBpvCpDdOd4

---

## 1. Verified Performance (Hardware Measurements)

| Item | Measured Result / Specification |
| :--- | :--- |
| Board / MCU | Renesas EK-RA8P1 (`ek_ra8p1/r7ka8p1kflcac/cm85`, Cortex-M85 @ 1 GHz, Write-Through D-Cache + `-O2`) |
| **LCD Composite Refresh Rate** | **46.5 – 47.1 fps** (1024×600 GLCDC VSYNC-locked, D/AVE 2D hardware blit, SDRAM triple buffer) |
| **Left: MIPI-CSI2 Camera** | OmniVision OV5640 (`320×240` YUV422 → RGB565 via VIN DMA) / **~20.1 fps** → `512×384` bilinear upscale |
| **Right: USB 2.0 HS Camera** | Logitech / Logicool C270 (`640×480 @ 25 fps` MJPEG, Isochronous `944 B/uframe`) / **USB 24.4–25.0 fps, Decode 21.3–24.0 fps (40–45 ms)** → `512×384` bilinear downscale |
| JPEG Decode / Packet Errors | **0** |

---

## 2. Build Memory Usage (Flash / Internal SRAM / External SDRAM)

Measured from the Zephyr linker report (`ek_ra8p1/r7ka8p1kflcac/cm85`, `-O2` + `CONFIG_DCACHE=y`):

| Memory Region | Physical Area / Usage | Allocated Size | Used Size | Usage (%) | Remaining |
| :--- | :--- | :---: | :---: | :---: | :---: |
| **FLASH (Code Flash)** | Internal Flash (`0x02000000`)<br>Firmware code, tables, ISR vectors | 768 KB<br>(`786,432 B`) | **129,248 B**<br>(~126.2 KB) | **16.43%** | **657,184 B**<br>(~641.8 KB) |
| **RAM (Internal SRAM)** | Internal SRAM (`0x22000000`)<br>Kernel, stacks, heap, VIN 3× buffers, USB MJPEG 3× slots | 1 MB<br>(`1,048,576 B`) | **873,948 B**<br>(~853.5 KB) | **83.35%** | **174,628 B**<br>(~170.5 KB) |
| **External SDRAM** *(runtime-mapped)* | External 32-bit SDRAM (`0x68000000`)<br>GLCDC 3× FBs + USB RGB565 2× FBs + DHT staging | 64 MB<br>(`67,108,864 B`) | **4,981,760 B**<br>(~4.75 MB) | **7.42%** | **~59.25 MB**<br>(92.58%) |

### Memory Breakdown
- **Internal SRAM (`873,948 B` / 83.35%)**:
  - MIPI VIN 3× DMA framebuffers (`320×240×2 B × 3`): `460,800 B` (450.0 KB) — *zero-copy; unused 154 KB RGB565 copy buffer removed*
  - USBHS MJPEG 3-slot lock-free ring (`64 KB × 3`): `196,608 B` (192.0 KB)
  - USB decode input copy buffer (`64 KB`): `65,536 B` (64.0 KB)
  - Zephyr heap (`CONFIG_HEAP_MEM_POOL_SIZE`): `65,536 B` (64.0 KB)
  - Thread stacks (`compositor` 16 KB, `usb_uvc` 8 KB, `main` 8 KB, workqueue 4 KB), TJpgDec work pool (16 KB), kernel & driver BSS: `~85.5 KB`
- **External SDRAM (`4,981,760 B` / 7.42%)**:
  - `0x68000000` — GLCDC Triple Framebuffers (`1024×600×2 B × 3`): `3,686,400 B` (3.52 MB)
  - `0x68400000`, `0x68500000` — USB Decoded RGB565 Double Buffer (`640×480×2 B × 2`): `1,228,800 B` (1.17 MB)
  - `0x68600000` — UVC `AVI1` DHT Staging Buffer: `66,560 B` (65.0 KB)

---

## 3. System Architecture (3 Threads + D/AVE 2D Hardware Compositor)

```text
[MIPI-CSI2 OV5640] --(2-lane CSI2 + VIN DMA)--> [VIN 3x Buffers (SRAM: 320x240 RGB565)]
                                                            │ (independent updates)
[USB C270 (J7)]    --(USBHS Pri 3: usb_uvc)---> [MJPEG 3 Slots (SRAM: 3x64 KB)]
                   --(Decode Pri 8: main)-----> [USB RGB565 2x (SDRAM: 0x68400000/0x68500000)]
                                                            │ (independent updates)
                                                            ▼
                   [Compositor Thread (Pri 6) + D/AVE 2D Hardware GPU]
                     - Left  (X=0..511,   Y=108..491): d2_blitcopy (MIPI 320x240 -> 512x384) + Green Border
                     - Right (X=512..1023, Y=108..491): d2_blitcopy (USB  640x480 -> 512x384) + Cyan Border
                                                            │ AXI Bus Priority (R_BUS->BUSS = 0x0013)
                                                            ▼
                   [GLCDC (1024x600 SDRAM Triple Buffer: 0x68000000)] --> [Parallel LCD]
```

### Key Design Points
1. **Conflict-Free Hardware Allocation**
   - **I2C1 (`P511/P512`)**: OV5640 (`0x3C`) and U15 I/O Expander (`0x43`) are initialized sequentially at boot with zero runtime contention.
   - **NVIC Interrupt Priorities**: GLCDC (`71`, Pri 1) > USBHS (`28`, Pri 2) > VIN & MIPI-CSI2 (`73–79`, Pri 3) > DRW (`31`, Pri 12), protecting 125 μs USBHS Isochronous microframe reception from drops.
2. **SRAM Optimization & Offloading to SDRAM**
   - Removes the unused 154 KB intermediate copy buffer in `camera_layer.c` so D/AVE 2D reads VIN DMA buffers directly.
   - Offloads the decoded USB RGB565 double-buffers and DHT staging buffer into the 64 MB external SDRAM.
3. **Power-Sequenced Cold-Boot Startup (Inrush Current Protection)**
   - Immediately turns off the LCD backlight on boot, powers up **USBHS 5 V VBUS (C270)** and **MIPI-CSI2 (OV5640)** first so all camera inrush current finishes while the LCD is off, waits 300 ms for the 5 V rail to settle, and finally runs the LCD hardware reset (`P606`: 500/200/500 ms), GLCDC start (`output-clock-divisor = <6>` / 40 MHz), and backlight enable.
   - Each camera pane operates independently: if either camera is disconnected, the other continues streaming normally.

---

## 4. Project Structure

```text
dual_camera_mipi_usb/
├── README.md                # English documentation (this file)
├── README_jp.md             # Japanese documentation
├── CMakeLists.txt           # Unified build config (MIPI/VIN + D/AVE 2D + USBHS + TJpgDec)
├── prj.conf                 # DCache, -O2, GLCDC, SDRAM, GPIO, I2C, PWM, deferred logging
├── app.overlay              # GLCDC (1024x600, div=6), DRW, I2C1, SDRAM1
├── build.bat / flash.bat    # Windows build and J-Link flash helper scripts
└── src/
    ├── main.c               # 3-thread pipeline, power-sequenced init, D/AVE 2D split compositor
    ├── usb_decoder.h / .c   # TJpgDec RGB565 decoder, SOI/EOI/RST validation, SDRAM double-buffer
    ├── usb_host_fsp.h / .c  # USBHS UVC 640x480@25fps receiver & 3-slot MJPEG ring
    ├── r_usb_host.c         # Patched Renesas RA8P1 USBHS host driver (HAL untouched)
    ├── tjpgd/               # TJpgDec JPEG decoder (RGB channel order fixed)
    ├── camera/              # OV5640 I2C init, GPT12 24 MHz XCLK, VIN callbacks
    ├── mipi/                # Renesas MIPI-PHY / MIPI-CSI2 / VIN drivers
    ├── drw/                 # Renesas DRW low-level driver
    └── dave2d/              # D/AVE 2D graphics engine
```

---

## 5. Build & Flash Instructions

### Windows Helper Scripts
```bat
REM 1. Build firmware (output: %USERPROFILE%\zephyrproject\build_dual_camera_mipi_usb)
build.bat

REM 2. Flash to EK-RA8P1 via J-Link
flash.bat
```

### Standard `west` Commands (Linux / macOS / Windows)
```bash
west build -b ek_ra8p1/r7ka8p1kflcac/cm85 -s /path/to/ra8p1-uvc-cam-zephyr/dual_camera_mipi_usb -d build_dual_camera_mipi_usb -p auto
west flash -d build_dual_camera_mipi_usb --speed 4000
```

### Live Serial Log Example (115200 bps)
```text
[00:00:10.782,000] <inf> main: [DUAL LIVE] LCD: 46.5 fps | MIPI: 20.1 fps | USB: 22.5 fps | Dec: 21.1 fps (41 ms, 20683 B) | Err: 0
[00:00:12.793,000] <inf> main: [DUAL LIVE] LCD: 46.7 fps | MIPI: 19.9 fps | USB: 24.4 fps | Dec: 23.9 fps (40 ms, 20318 B) | Err: 0
[00:00:14.833,000] <inf> main: [DUAL LIVE] LCD: 47.1 fps | MIPI: 20.1 fps | USB: 25.0 fps | Dec: 24.0 fps (40 ms, 19675 B) | Err: 0
```

---

## 6. Notes & Troubleshooting

- **5 V Power Budget**: Running the EK-RA8P1, 1024×600 LCD backlight, OV5640 MIPI camera, and Logitech C270 USB webcam simultaneously draws significant current. Use a USB port or powered hub capable of delivering stable 5 V power.
- **White Screen After Rapid USB Replug**: Quickly unplugging and replugging the power/debug USB cable (`DEBUG1`) can still occasionally latch up the LCD panel driver IC. If this occurs, unplug the USB cable completely, **wait at least 5 seconds**, and **plug it back in slowly and firmly**.

---

## 7. License & Third-Party Notices

- Application code (`src/main.c`, `src/usb_decoder.*`, `src/usb_host_fsp.*`): **Apache License 2.0** (see `../LICENSE`)
- `src/r_usb_host.c`, `src/mipi/`, `src/drw/`, `src/camera/`: Renesas Electronics Corporation (**BSD-3-Clause**)
- `src/dave2d/`: D/AVE 2D Graphics Driver (Renesas Electronics Europe / TES Electronic Solutions — see header notices in each file)
- `src/tjpgd/`: TJpgDec - Tiny JPEG Decompressor R0.03, Copyright (C) 2021 ChaN

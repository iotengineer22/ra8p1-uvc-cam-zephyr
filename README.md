[日本語版 (README_jp.md)](README_jp.md)

# EK-RA8P1 Zephyr USB 2.0 High-Speed UVC Camera -> GLCDC Fullscreen LCD

Real-time USB Video Class (UVC) camera streaming and fullscreen LCD display on the **Renesas EK-RA8P1** (Arm Cortex-M85 @ 1 GHz) running **Zephyr RTOS**.

An off-the-shelf USB webcam (**Logitech HD Webcam C270**, sold as Logicool C270 in Japan) is connected directly to the EK-RA8P1 USB 2.0 High-Speed (480 Mbps) host port (Type-C **J7**). The **640×480 @ 25 fps MJPEG** stream is decoded to RGB565 in real time using TJpgDec and displayed fullscreen on the **1024×600 GLCDC parallel TFT-LCD (`RTKLCDPAR1S00001BE`)**.

## Demo Videos

### 1. Dual Camera Full Walkthrough & Demo: MIPI-CSI2 + USB 2.0 HS UVC (47 fps D/AVE 2D Split-Screen)
> See [`dual_camera_mipi_usb/`](dual_camera_mipi_usb/README.md) for the side-by-side split-screen dual-camera project (D/AVE 2D hardware compositor @ 47 fps).

[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Walkthrough](https://img.youtube.com/vi/hJ7Y1E1FOMw/maxresdefault.jpg)](https://youtu.be/hJ7Y1E1FOMw)

▶ Watch on YouTube: https://youtu.be/hJ7Y1E1FOMw

### 2. Dual Camera Live Display Test: MIPI-CSI2 (OV5640) + USB 2.0 HS UVC (C270)
[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Live Demo](https://img.youtube.com/vi/mBpvCpDdOd4/maxresdefault.jpg)](https://youtu.be/mBpvCpDdOd4)

▶ Watch on YouTube: https://youtu.be/mBpvCpDdOd4

### 3. Single USB Camera Fullscreen Demo (Cold Boot & Real-Time Streaming)
[![EK-RA8P1 USB Camera Live Demo 1](https://img.youtube.com/vi/XrhGqI_8atk/maxresdefault.jpg)](https://youtu.be/XrhGqI_8atk)

▶ Watch on YouTube: https://youtu.be/XrhGqI_8atk

### 4. Single USB Camera Live Streaming Demo
[![EK-RA8P1 USB Camera Live Demo 2](https://img.youtube.com/vi/DSCZtaVOVgM/maxresdefault.jpg)](https://youtu.be/DSCZtaVOVgM)

▶ Watch on YouTube: https://youtu.be/DSCZtaVOVgM

---

## 1. Verified Performance (Hardware Measurements)

| Item | Measured Result / Specification |
| :--- | :--- |
| Board / MCU | Renesas EK-RA8P1 (`ek_ra8p1/r7ka8p1kflcac/cm85`, Cortex-M85 @ 1 GHz, Write-Through D-Cache + `-O2`) |
| Tested Camera | Logitech HD Webcam C270 (`VID: 0x046D`, `PID: 0x0825`, UVC 1.0) |
| USB Port / Speed | Type-C **J7** (USBHS Host) / **USB 2.0 High-Speed (480 Mbps)** |
| UVC Stream Mode | **640×480 MJPEG @ 25 fps** (Alt Setting 6, Isochronous `944 B / uframe`) |
| USB Capture Frame Rate | **24.1 – 25.0 fps** |
| **LCD Display Frame Rate** | **17.5 – 23.6 fps** (1024×600 fullscreen 1.6× scaling; 17.6 fps on detailed ~45 KB scenes, up to 23.6 fps on lighter scenes) |
| JPEG Decode Errors | **0** (automatic ISO/IEC 10918-1 standard DHT injection for UVC `AVI1` frames) |
| LCD Output | **1024×600 Fullscreen RGB565** (aspect-preserving 1.6× cover scaling from center 640×375, triple-buffered in external SDRAM at `0x68000000`) |

---

## 2. System Architecture

```text
[Logitech C270] --(USB 2.0 HS 480Mbps / J7)--> [RA8P1 USBHS (src/r_usb_host.c)]
                                                        │ Isochronous IN (944 B/uframe)
                                                        ▼
                                      [USB Thread (Priority 3: usb_uvc)]
                                      Lossless assembly into 3x64 KB triple MJPEG slots
                                                        │ k_sem handoff (usb_host_wait_frame)
                                                        ▼
                                      [LCD Thread (Priority 8: main)]
                                      1. SOI/EOI & RST sequence check + standard DHT (420 B) injection
                                      2. TJpgDec direct RGB565 decode (JD_FASTDECODE=2)
                                      3. 1.6x interpolated fullscreen expand via SRAM line buffer + early abort
                                      4. SDRAM triple-buffer flip (display_write)
                                                        │ AXI bus arbitration priority (R_BUS)
                                                        ▼
                                      [GLCDC (1024x600 RGB888 output)] --> [Parallel LCD]
```

### Key Technical Highlights
1. **Self-Contained RA8P1 USBHS Host Driver Fixes (`src/r_usb_host.c`)**
   - Keeps Zephyr's `modules/hal/renesas` tree completely untouched while fixing three RA8P1 USBHS issues locally:
     - Little-Endian write offsets (`+2` / `+3`) for the 32-bit USBHS `CFIFO`/`D0FIFO` registers
     - Explicit `PIPEBUF` (1,024 B/plane) and `PIPEPERI = 0` configuration in `R_USBH_EdptOpen()`
     - Strict single-packet-per-completion return for Isochronous IN transfers
2. **Dual-Thread Pipeline + Triple MJPEG Buffer (`src/main.c`, `src/usb_host_fsp.c`)**
   - Separates high-priority USB Isochronous capture (`usb_uvc`, Priority 3) from JPEG decoding and display rendering (`main`, Priority 8).
   - Uses a 3-slot (write / ready / read) MJPEG buffer so frame `memcpy` runs with interrupts enabled, preventing stalls on 125 μs USBHS microframe interrupts.
3. **Fast TJpgDec RGB565 Decoding + Fullscreen 1.6× Scaling (`src/tjpgd/`, `src/lcd_display.c`)**
   - Configured with `JD_FORMAT=1` (direct RGB565 output, corrected from LVGL's BGR order to standard RGB), `JD_FASTDECODE=2`, and `JD_TBLCLIP=1`.
   - Automatically inserts the standard ISO/IEC 10918-1 Annex K Huffman table (420 B DHT) before `0xFF 0xDA` (SOS) for UVC `AVI1` frames.
   - Expands the centered `640×375` crop to `1024×600` (1.6× aspect-preserving fullscreen) using precomputed LUTs, an internal SRAM line buffer with horizontal RGB565 interpolation, and early JPEG abort (`JDR_INTR`) past the bottom crop edge.
4. **SDRAM Triple Buffering & Robust Cold-Boot LCD Initialization (`src/lcd_display.c`, `app.overlay`)**
   - Places three `1024×600×2 B` framebuffers in external SDRAM (`0x68000000`) with AXI bus priority (`R_BUS->BUSS[i].CNT = 0x0013`) for tear-free GLCDC scans.
   - Combines a **40 MHz dot clock (`output-clock-divisor = <6>`)** required for reliable 1024×600 panel cold-boot lock, official `rtklcdpar1s00001be` porch timings (`hfront-porch = <156>`, `vfront-porch = <9>`), a 500 ms power-rail stabilization delay, and a full hardware reset (`P606`: 500 ms High → 200 ms Low → 500 ms High).

---

## 3. Repository Structure

```text
ra8p1-uvc-cam-zephyr/
├── README.md                # English documentation (this file)
├── README_jp.md             # Japanese documentation
├── LICENSE                  # Apache-2.0 license
├── .gitignore               # Ignores build outputs and temporary files
├── CMakeLists.txt           # Single USB camera fullscreen app build config
├── prj.conf                 # DCache, -O2, GLCDC, SDRAM, and deferred logging config
├── app.overlay              # GLCDC (1024x600), SDRAM1, DISP_BLEN(P514), DISP_RST(P606), I2C1
├── build.bat / flash.bat    # Windows helper scripts (single USB camera app)
├── src/                     # Single USB camera fullscreen app sources
└── dual_camera_mipi_usb/    # Dual-camera split-screen app (Left: MIPI-CSI2 OV5640 | Right: USB C270)
    ├── README.md            # Dual-camera English docs (with Flash/RAM/SDRAM footprint)
    ├── README_jp.md         # Dual-camera Japanese docs
    ├── CMakeLists.txt / prj.conf / app.overlay / build.bat / flash.bat
    └── src/                 # MIPI/VIN + D/AVE 2D + USBHS UVC + TJpgDec sources
```

---

## 4. Build & Flash Instructions

### Hardware Setup
1. Connect the 1024×600 Parallel Graphics LCD board (`RTKLCDPAR1S00001BE`) to the **EK-RA8P1**.
2. Connect the **Logitech C270** webcam to Type-C **J7 (USB HIGH SPEED)** via a USB-C to USB-A adapter.
3. Connect the **J10 (DEBUG1)** USB port to your PC (J-Link OB + virtual COM port at 115200 bps).

### Windows Helper Scripts
Assuming your Zephyr workspace is at `%USERPROFILE%\zephyrproject` (override via `ZEPHYR_WORKSPACE` if located elsewhere):

```bat
REM 1. Build firmware
build.bat

REM 2. Flash to EK-RA8P1 via J-Link
flash.bat
```

### Standard `west` Commands (Linux / macOS / Windows)
```bash
west build -b ek_ra8p1/r7ka8p1kflcac/cm85 -s /path/to/ek_ra8p1_zephyr_usb_camera -d build_ek_ra8p1_usb_camera -p auto
west flash -d build_ek_ra8p1_usb_camera --speed 4000
```

---

## 5. Notes & Troubleshooting

### White Screen After Unplugging/Replugging USB Power to PC
- Quickly unplugging and replugging the power/debug USB cable (`DEBUG1`) can cause power-rail contact bounce or inrush-current transients that latch up the LCD panel's internal driver IC. When this happens, **the screen stays solid white even though the MCU and USB camera pipeline are running normally** (and pressing the board's Reset button will not clear the panel latch-up).
- **Recovery**:
  1. Completely unplug the USB cable from the PC, wait **at least 5 seconds** for full capacitor discharge, and **plug it back in slowly and firmly**.
  2. If the screen remains white, disconnect power and reseat both ends of the white 40-pin FFC ribbon cable connecting the EK-RA8P1 board and the LCD panel.

---

## 6. License & Third-Party Notices

- Application source code in this repository: **Apache License 2.0** (see `LICENSE`)
- `src/r_usb_host.c`: Renesas Electronics Corporation (**BSD-3-Clause**, FSP USB Host driver with RA8P1 USBHS fixes)
- `src/tjpgd/`: TJpgDec - Tiny JPEG Decompressor R0.03, Copyright (C) 2021 ChaN (see license header in each source file)

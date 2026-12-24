[English Version (README.md)](README.md) | [リポジトリルート (../README_jp.md)](../README_jp.md)

# EK-RA8P1 Dual Camera Live Display: MIPI-CSI2 (OV5640) + USB 2.0 HS UVC (C270)

Renesas **EK-RA8P1**（Cortex-M85 @ 1 GHz）＋ **Zephyr RTOS** 上で、**2 系統の異なるカメラ（MIPI-CSI2 カメラ ＋ 市販 USB 2.0 High-Speed UVC カメラ）を同時駆動** し、**D/AVE 2D ハードウェア GPU** で 1024×600 LCD（`RTKLCDPAR1S00001BE`）の左右にリアルタイム 2 分割表示するプロジェクトです。

- **左側（緑枠・`512×384`）**: **MIPI-CSI2** カメラ（OmniVision **OV5640**, `320×240` → D/AVE 2D 1.6× バイリニア拡大）
- **右側（シアン枠・`512×384`）**: **USB 2.0 High-Speed UVC** カメラ（Logicool **C270**, `640×480 @ 25 fps` MJPEG → TJpgDec RGB565 → D/AVE 2D 0.8× バイリニア縮小）

## Demo Videos

### 1. 解説＆実機ライブデモ（はーどうぇあ活動録 #35）
[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Walkthrough](https://img.youtube.com/vi/hJ7Y1E1FOMw/maxresdefault.jpg)](https://youtu.be/hJ7Y1E1FOMw)

▶ YouTube で視聴する: https://youtu.be/hJ7Y1E1FOMw

### 2. 実機動作テスト動画
[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Live Demo](https://img.youtube.com/vi/mBpvCpDdOd4/maxresdefault.jpg)](https://youtu.be/mBpvCpDdOd4)

▶ YouTube で視聴する: https://youtu.be/mBpvCpDdOd4

---

## 1. 実機検証結果（達成スペック）

| 項目 | 実測値 / 仕様 |
| :--- | :--- |
| ボード / CPU | Renesas EK-RA8P1 (`ek_ra8p1/r7ka8p1kflcac/cm85`, Cortex-M85 @ 1 GHz, DCache Write-Through + `-O2`) |
| **LCD 合成リフレッシュレート** | **46.5 〜 47.1 fps**（1024×600 GLCDC VSYNC 同期, D/AVE 2D ハードウェア合成, SDRAM トリプルバッファ） |
| **左：MIPI-CSI2 カメラ** | OmniVision OV5640 (`320×240` YUV422→RGB565 via VIN DMA) / 実測 **約 20.1 fps** → `512×384` バイリニア拡大 |
| **右：USB 2.0 HS カメラ** | Logicool C270 (`640×480 @ 25 fps` MJPEG, Isochronous `944 B/uframe`) / 実測 **USB 24.4〜25.0 fps・Dec 21.3〜24.0 fps (40〜45 ms)** → `512×384` バイリニア縮小 |
| JPEG デコード / パケットエラー | **0 件** |

---

## 2. ビルド時のメモリ / Flash 使用率

Zephyr リンカ出力（`ek_ra8p1/r7ka8p1kflcac/cm85`, `-O2` + `CONFIG_DCACHE=y`）の実測値です。

| メモリ種別 | 物理領域 / 用途 | 割り当てサイズ | 実使用量 | 使用率 (%) | 残り空き容量 |
| :--- | :--- | :---: | :---: | :---: | :---: |
| **FLASH (Code Flash)** | 内蔵 Flash (`0x02000000`)<br>プログラムコード、定数、ベクタテーブル | 768 KB<br>(`786,432 B`) | **129,248 B**<br>(約 126.2 KB) | **16.43%** | **657,184 B**<br>(約 641.8 KB) |
| **RAM (Internal SRAM)** | 内蔵 SRAM (`0x22000000`)<br>カーネル、スタック、ヒープ、VIN 3面、USB MJPEG 3スロット | 1 MB<br>(`1,048,576 B`) | **873,948 B**<br>(約 853.5 KB) | **83.35%** | **174,628 B**<br>(約 170.5 KB) |
| **外部 SDRAM** *(実行時マッピング)* | 外部 32-bit SDRAM (`0x68000000`)<br>GLCDC 3面 + USB RGB565 2面 + DHT ステージング | 64 MB<br>(`67,108,864 B`) | **4,981,760 B**<br>(約 4.75 MB) | **7.42%** | **約 59.25 MB**<br>(92.58%) |

### メモリ使用量の内訳
- **内蔵 SRAM (`873,948 B` / 83.35%)**:
  - MIPI VIN 3 面 DMA バッファ (`320×240×2 B × 3`): `460,800 B` (450.0 KB) ※未使用の 154 KB RGB565 コピーバッファは削除しゼロコピー化
  - USBHS MJPEG 3 スロットリング (`64 KB × 3`): `196,608 B` (192.0 KB)
  - USB デコード入力コピーバッファ (`64 KB`): `65,536 B` (64.0 KB)
  - Zephyr システムヒープ (`CONFIG_HEAP_MEM_POOL_SIZE`): `65,536 B` (64.0 KB)
  - スレッドスタック（`compositor` 16 KB, `usb_uvc` 8 KB, `main` 8 KB, ワークキュー 4 KB 等）、TJpgDec ワーク領域 (16 KB)、カーネル/ドライバ BSS: 約 `85.5 KB`
- **外部 SDRAM (`4,981,760 B` / 7.42%)**:
  - `0x68000000` — GLCDC トリプルフレームバッファ (`1024×600×2 B × 3`): `3,686,400 B` (3.52 MB)
  - `0x68400000`, `0x68500000` — USB 復号済み RGB565 ダブルバッファ (`640×480×2 B × 2`): `1,228,800 B` (1.17 MB)
  - `0x68600000` — UVC `AVI1` 用 DHT ステージングバッファ: `66,560 B` (65.0 KB)

---

## 3. システムアーキテクチャ（3 スレッド＋D/AVE 2D ハードウェア合成）

```text
[MIPI-CSI2 OV5640] --(2-lane CSI2 + VIN DMA)--> [VIN 3面バッファ (SRAM: 320x240 RGB565)]
                                                            │ (独立更新)
[USB C270 (J7)]    --(USBHS Pri 3: usb_uvc)---> [MJPEG 3スロット (SRAM: 3x64KB)]
                   --(Decode Pri 8: main)-----> [USB RGB565 2面 (SDRAM: 0x68400000/0x68500000)]
                                                            │ (独立更新)
                                                            ▼
                   [Compositor Thread (Pri 6) + D/AVE 2D ハードウェア GPU]
                     ・左半分 (X=0..511,   Y=108..491): d2_blitcopy (MIPI 320x240 -> 512x384) + 緑枠
                     ・右半分 (X=512..1023, Y=108..491): d2_blitcopy (USB  640x480 -> 512x384) + シアン枠
                                                            │ AXI バス優先度 (R_BUS->BUSS = 0x0013)
                                                            ▼
                   [GLCDC (1024x600 SDRAM トリプルバッファ: 0x68000000)] --> [Parallel LCD]
```

### 主な設計ポイント
1. **ハードウェアリソースの完全非競合配置**
   - **I2C1 (`P511/P512`)**: OV5640 (`0x3C`) と U15 I/O Expander (`0x43`) を起動時に順次初期化。
   - **NVIC 割り込み優先度**: GLCDC (`71`, Pri 1) > USBHS (`28`, Pri 2) > VIN & MIPI-CSI2 (`73..79`, Pri 3) > DRW (`31`, Pri 12) と完全に分離し、USBHS 125 μs マイクロフレーム受信の欠損を防止。
2. **内蔵 SRAM 1 MB 最適化＆外部 SDRAM 活用**
   - `camera_layer.c` の未使用 154 KB コピーバッファを削除し、D/AVE 2D が VIN DMA バッファを直接読み取る構成へ最適化。
   - USB デコード済み RGB565 ダブルバッファと DHT ステージングバッファを外部 64 MB SDRAM にオフロード。
3. **電源シーケンス最適化（突入電流＆コールドブート白画面対策）**
   - 起動直後に LCD バックライトを OFF にした状態で、先に **USBHS 5 V VBUS (C270)** と **MIPI-CSI2 (OV5640)** を起動してカメラ側の突入電流を完全に消化し、300 ms の安定待ちを経てから最後に LCD ハードウェアリセット（`P606`: 500/200/500 ms）→ GLCDC 起動（`output-clock-divisor = <6>` / 40 MHz）→ バックライト ON を行うことで、USB 抜き差し時のコールドブートを大幅に安定化しています。
   - 片方のカメラが未接続でも、もう片方は独立してライブ表示を継続します。

---

## 4. ファイル構成

```text
dual_camera_mipi_usb/
├── README.md                # 英語ドキュメント
├── README_jp.md             # 日本語ドキュメント（本ファイル）
├── CMakeLists.txt           # 統合ビルド定義 (MIPI/VIN + D/AVE 2D + USBHS + TJpgDec)
├── prj.conf                 # DCache, -O2, GLCDC, SDRAM, GPIO, I2C, PWM, Deferred Log
├── app.overlay              # GLCDC (1024x600, div=6), DRW, I2C1, SDRAM1
├── build.bat / flash.bat    # Windows 用ビルド＆J-Link 書き込みスクリプト
└── src/
    ├── main.c               # 3スレッド統合・電源シーケンス制御・D/AVE 2D 左右2分割合成
    ├── usb_decoder.h / .c   # TJpgDec RGB565 復号・SOI/EOI/RST 検証・SDRAM ダブルバッファ
    ├── usb_host_fsp.h / .c  # USBHS UVC 640x480@25fps 受信・3スロット MJPEG バッファ
    ├── r_usb_host.c         # RA8P1 USBHS 修正済みホストドライバ
    ├── tjpgd/               # TJpgDec JPEG デコーダ（RGB 順修正済み）
    ├── camera/              # OV5640 I2C 初期化・GPT12 24MHz XCLK・VIN コールバック
    ├── mipi/                # Renesas MIPI-PHY / MIPI-CSI2 / VIN ドライバ
    ├── drw/                 # Renesas DRW 低レベルドライバ
    └── dave2d/              # D/AVE 2D グラフィックスエンジン
```

---

## 5. ビルド・書き込み手順

### Windows ヘルパースクリプト
```bat
REM 1. ビルド（出力先: %USERPROFILE%\zephyrproject\build_dual_camera_mipi_usb）
build.bat

REM 2. J-Link 経由で EK-RA8P1 へ書き込み
flash.bat
```

### 手動 `west` コマンド（Linux / macOS / Windows 共通）
```bash
west build -b ek_ra8p1/r7ka8p1kflcac/cm85 -s /path/to/ra8p1-uvc-cam-zephyr/dual_camera_mipi_usb -d build_dual_camera_mipi_usb -p auto
west flash -d build_dual_camera_mipi_usb --speed 4000
```

### 実機シリアルログ出力例（115200 bps）
```text
[00:00:10.782,000] <inf> main: [DUAL LIVE] LCD: 46.5 fps | MIPI: 20.1 fps | USB: 22.5 fps | Dec: 21.1 fps (41 ms, 20683 B) | Err: 0
[00:00:12.793,000] <inf> main: [DUAL LIVE] LCD: 46.7 fps | MIPI: 19.9 fps | USB: 24.4 fps | Dec: 23.9 fps (40 ms, 20318 B) | Err: 0
[00:00:14.833,000] <inf> main: [DUAL LIVE] LCD: 47.1 fps | MIPI: 20.1 fps | USB: 25.0 fps | Dec: 24.0 fps (40 ms, 19675 B) | Err: 0
```

---

## 6. 注意事項・トラブルシューティング

- **5 V 給電（電流容量）**: EK-RA8P1＋1024×600 LCD バックライト＋OV5640＋USB カメラ（C270）の合計消費電流が大きいため、給電能力の高い USB ポートまたはセルフパワーハブでの接続を推奨します。
- **PC への USB 挿し直し時の白画面**: 給電用 USB ケーブル（DEBUG1）を素早く抜き差しした場合、電源チャタリング等で LCD パネルがラッチアップして白画面になることがあります。その場合は USB を一度完全に抜き、**5 秒以上待ってからゆっくり丁寧に挿し直してください**。

---

## 7. ライセンス / Third-Party Notices

- アプリケーションコード (`src/main.c`, `src/usb_decoder.*`, `src/usb_host_fsp.*`): **Apache License 2.0** (`../LICENSE` を参照)
- `src/r_usb_host.c`, `src/mipi/`, `src/drw/`, `src/camera/`: Renesas Electronics Corporation (**BSD-3-Clause**)
- `src/dave2d/`: D/AVE 2D Graphics Driver (Renesas Electronics Europe / TES Electronic Solutions — 各ファイル先頭のライセンス表記を参照)
- `src/tjpgd/`: TJpgDec - Tiny JPEG Decompressor R0.03, Copyright (C) 2021 ChaN

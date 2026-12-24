[English Version (README.md)](README.md)

# EK-RA8P1 Zephyr USB 2.0 High-Speed UVC Camera -> GLCDC Fullscreen LCD

Renesas **EK-RA8P1**（Cortex-M85 @ 1 GHz）＋ **Zephyr RTOS** 上で、市販 USB UVC カメラ（**Logicool HD Webcam C270**）を USB 2.0 High-Speed（480 Mbps）ホストポート（Type-C **J7**）に直結し、**640×480 @ 25 fps MJPEG** ストリームをリアルタイムに RGB565 デコードして **1024×600 GLCDC 液晶ディスプレイ（RTKLCDPAR1S00001BE）** へ全画面ライブ表示するプロジェクトです。

## Demo Videos

### 1. デュアルカメラ解説＆実機デモ：MIPI-CSI2＋USBカメラ2系統同時ライブ表示（はーどうぇあ活動録 #35）
> 左：MIPI-CSI2／右：USB カメラの左右 2 分割同時表示版（D/AVE 2D ハードウェア合成 47 fps）は [`dual_camera_mipi_usb/`](dual_camera_mipi_usb/README_jp.md) をご覧ください。

[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Walkthrough](https://img.youtube.com/vi/hJ7Y1E1FOMw/maxresdefault.jpg)](https://youtu.be/hJ7Y1E1FOMw)

▶ YouTube で視聴する: https://youtu.be/hJ7Y1E1FOMw

### 2. デュアルカメラ動作テスト動画：MIPI-CSI2 (OV5640) ＋ USB 2.0 HS UVC (C270)
[![EK-RA8P1 Dual Camera MIPI-CSI2 + USB Live Demo](https://img.youtube.com/vi/mBpvCpDdOd4/maxresdefault.jpg)](https://youtu.be/mBpvCpDdOd4)

▶ YouTube で視聴する: https://youtu.be/mBpvCpDdOd4

### 3. USB カメラ単体フルスクリーン動作デモ（電源投入からの自動起動＆リアルタイム表示）
[![EK-RA8P1 USB Camera Live Demo 1](https://img.youtube.com/vi/XrhGqI_8atk/maxresdefault.jpg)](https://youtu.be/XrhGqI_8atk)

▶ YouTube で視聴する: https://youtu.be/XrhGqI_8atk

### 4. USB カメラ単体ライブストリーミングデモ
[![EK-RA8P1 USB Camera Live Demo 2](https://img.youtube.com/vi/DSCZtaVOVgM/maxresdefault.jpg)](https://youtu.be/DSCZtaVOVgM)

▶ YouTube で視聴する: https://youtu.be/DSCZtaVOVgM

---

## 1. 実機検証結果（達成スペック）

| 項目 | 実測値 / 仕様 |
| :--- | :--- |
| ボード / CPU | Renesas EK-RA8P1 (`ek_ra8p1/r7ka8p1kflcac/cm85`, Cortex-M85 @ 1 GHz, DCache Write-Through + `-O2`) |
| 検証カメラ | Logicool HD Webcam C270 (`VID: 0x046D`, `PID: 0x0825`, UVC 1.0) |
| USB 接続ポート / 速度 | Type-C **J7** (USBHS Host) / **USB 2.0 High-Speed (480 Mbps)** |
| UVC ストリーム設定 | **640×480 MJPEG @ 25 fps** (Alt Setting 6, Isochronous `944 B / uframe`) |
| USB 受信フレームレート | **24.1 〜 25.0 fps** |
| **LCD 描画フレームレート** | **17.5 〜 23.6 fps**（1024×600 全画面 1.6 倍拡大 / 45 KB 高精細シーン時 17.6 fps・軽量シーン時 23.6 fps） |
| JPEG デコードエラー | **0 件**（標準 DHT テーブル自動補完により UVC `AVI1` ストリームを完全デコード） |
| LCD 出力仕様 | **1024×600 全画面 RGB565**（640×480 の中央 640×375 をアスペクト比維持で 1.6 倍拡大・SDRAM `0x68000000` トリプルバッファ） |

---

## 2. システム構成・アーキテクチャ

```text
[Logicool C270] --(USB 2.0 HS 480Mbps / J7)--> [RA8P1 USBHS (src/r_usb_host.c)]
                                                        │ Isochronous IN (944 B/uframe)
                                                        ▼
                                      [USB Thread (Priority 3: usb_uvc)]
                                      3×64KB トリプル MJPEG バッファへ無欠損格納
                                                        │ k_sem 通知 (usb_host_wait_frame)
                                                        ▼
                                      [LCD Thread (Priority 8: main)]
                                      1. SOI/EOI・RST 連続性検証＋標準 DHT(420B) 自動挿入
                                      2. TJpgDec (RGB565 直接出力, JD_FASTDECODE=2)
                                      3. 内部 SRAM ラインバッファで 1.6 倍補間拡大＋下端早期打ち切り
                                      4. SDRAM トリプルバッファ切替 (display_write)
                                                        │ AXI バス優先度最適化 (R_BUS)
                                                        ▼
                                      [GLCDC (1024×600 RGB888 出力)] --> [Parallel LCD]
```

### 主な技術的特徴
1. **HAL 本体非改変の RA8P1 USBHS ドライバ修正 (`src/r_usb_host.c`)**
   - Zephyr の `modules/hal/renesas` 配下は一切変更せず、プロジェクト内の `src/r_usb_host.c` で RA8P1 USBHS 向けの 3 つのバグを修正済み：
     - USBHS 32-bit FIFO の Little-Endian 書き込みオフセット修正（`+2` / `+3`）
     - `R_USBH_EdptOpen()` での `PIPEBUF`（1,024 B/面）および `PIPEPERI = 0` 設定
     - Isochronous 受信時の 1 USB パケット単位返却制御
2. **高優先度 2 スレッド分離＋3 スロット MJPEG バッファ (`src/main.c`, `src/usb_host_fsp.c`)**
   - USB 受信スレッド（Priority 3）と LCD デコード／描画スレッド（Priority 8）を分離。
   - 3 スロット（書き込み／待機／読出し）のトリプル MJPEG バッファにより、`memcpy` を割り込み有効状態で実行して USBHS 125 μs 周期割り込みの遅延とパケット欠損を防止しています。
3. **TJpgDec による高速 RGB565 直接デコード＋1024×600 全画面拡大 (`src/tjpgd/`, `src/lcd_display.c`)**
   - `JD_FORMAT=1`（RGB565 直接出力、LVGL 由来 BGR 配列を正しい RGB 順に修正）、`JD_FASTDECODE=2`、`JD_TBLCLIP=1`。
   - UVC `AVI1` MJPEG に欠落している標準ハフマンテーブル（ISO/IEC 10918-1 Annex K DHT, 420 B）を `0xFF 0xDA` (SOS) 直前に自動補完。
   - 事前計算 LUT＋内部 SRAM ラインバッファ＋横方向 RGB565 補間により、`640×480` の中央 `640×375` を歪みなく `1024×600` 全画面へ 1.6 倍拡大し、下端通過時の早期デコード打ち切り（`JDR_INTR`）で処理負荷を削減しています。
4. **SDRAM トリプルバッファ＋GLCDC 最適タイミング＆コールドブート対策 (`src/lcd_display.c`, `app.overlay`)**
   - 外部 SDRAM (`0x68000000`) に 3 面（3 × 1,228,800 B）のフレームバッファを配置し、`R_BUS->BUSS[i].CNT = 0x0013` で GLCDC 向け AXI バス優先度を確保。
   - 1024×600 パネルのコールドブート起動に必要な **40 MHz ドットクロック (`output-clock-divisor = <6>`)** と、Zephyr 公式 `rtklcdpar1s00001be` の正規ポーチ（`hfront-porch = <156>`, `vfront-porch = <9>`）、起動時 500 ms 安定待ち＋LCD ハードウェアリセット（`P606`: 500 ms High → 200 ms Low → 500 ms High）を組み合わせています。

---

## 3. ファイル構成

```text
ra8p1-uvc-cam-zephyr/
├── README.md                # 英語ドキュメント
├── README_jp.md             # 日本語ドキュメント（本ファイル）
├── LICENSE                  # Apache-2.0 ライセンス
├── .gitignore               # ビルド成果物・一時ファイル除外設定
├── CMakeLists.txt           # USB カメラ単体フルスクリーン版 ビルド定義
├── prj.conf                 # DCache, -O2, GLCDC, SDRAM, Deferred Log 設定
├── app.overlay              # GLCDC (1024×600), SDRAM1, DISP_BLEN(P514), DISP_RST(P606), I2C1
├── build.bat / flash.bat    # Windows 用ビルド＆書き込みヘルパー（USB カメラ単体版）
├── src/                     # USB カメラ単体フルスクリーン版ソース
└── dual_camera_mipi_usb/    # デュアルカメラ左右2分割版（左: MIPI-CSI2 OV5640 | 右: USB C270）
    ├── README.md            # デュアルカメラ版 英語ドキュメント（Flash/RAM/SDRAM使用率付き）
    ├── README_jp.md         # デュアルカメラ版 日本語ドキュメント
    ├── CMakeLists.txt / prj.conf / app.overlay / build.bat / flash.bat
    └── src/                 # MIPI/VIN + D/AVE 2D + USBHS UVC + TJpgDec ソース
```

---

## 4. ビルド・書き込み・実行手順

### 事前準備（ハードウェア接続）
1. **EK-RA8P1** に 1024×600 Parallel Graphics LCD ボード（`RTKLCDPAR1S00001BE`）を接続する。
2. Type-C **J7（USB HIGH SPEED）** ポートに USB-C to A 変換アダプタ経由で **Logicool C270** を接続する。
3. デバッグ USB ポート（**J10 DEBUG1**）を PC に接続する（J-Link ＋ 仮想 COM ポート 115200 bps）。

### ビルド＆書き込み（Windows）
`%USERPROFILE%\zephyrproject` に Zephyr ワークスペースがある場合の例です（別パスの場合は環境変数 `ZEPHYR_WORKSPACE` を設定してください）。

```bat
REM 1. ビルド
build.bat

REM 2. J-Link 経由で EK-RA8P1 へ書き込み
flash.bat
```

### 手動 `west` コマンド（Linux / macOS / Windows 共通）
```bash
west build -b ek_ra8p1/r7ka8p1kflcac/cm85 -s /path/to/ek_ra8p1_zephyr_usb_camera -d build_ek_ra8p1_usb_camera -p auto
west flash -d build_ek_ra8p1_usb_camera --speed 4000
```

---

## 5. 注意事項・トラブルシューティング

### PC への USB 挿し直し時に画面が真っ白になる場合
- 給電用 USB ケーブル（DEBUG1）を素早く抜き差しした場合、電源立ち上がり時のチャタリングや突入電流などにより LCD パネル内部ドライバがラッチアップし、**MCU やカメラ処理自体は正常に動作しているにもかかわらず画面が真っ白のままになる** ことがあります（この状態になると、ボード上の Reset ボタンでは復帰しません）。
- **対処法**:
  1. PC 側の USB ケーブルを一度完全に抜き、**5 秒以上待って十分に放電** させてから、**ゆっくり丁寧に挿し直してください**。
  2. それでも改善しない場合は、電源を切った状態で EK-RA8P1 基板と LCD ボードを繋ぐ白いフラットケーブル（FFC）の両端の差し込み状態もご確認ください。

---

## 6. ライセンス / Third-Party Notices

- 本リポジトリのアプリケーションコード: **Apache License 2.0** (`LICENSE` を参照)
- `src/r_usb_host.c`: Renesas Electronics Corporation (**BSD-3-Clause**, FSP USB Host driver with RA8P1 USBHS fixes)
- `src/tjpgd/`: TJpgDec - Tiny JPEG Decompressor R0.03, Copyright (C) 2021 ChaN（各ファイル先頭のライセンス表記を参照）

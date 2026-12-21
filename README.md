# Touch8

使用 ESP32-P4 对 TouchBar 屏幕进行驱动，并模拟出USB设备

这个仓库是用AI进行的原理验证。ESP32-P4还是太贵了，后期打算人工移植到AC7923AE更便宜的芯片

<img width="2048" height="1171" alt="image" src="https://github.com/user-attachments/assets/14582f2d-b020-4555-aba4-9e137df3b23c" />

## 硬件与环境

- 带 PSRAM 的 WT9932P4X-TINY 或 WT9932P4-TINY 开发板。
- A1706 Touch Bar 模组，以及提供模组供电、信号连接和电平匹配的转接板。
- 已激活的 ESP-IDF 6.1 或更新版本开发环境。ESP-IDF Component Manager 会拉取 `espressif/esp_tinyusb` 3.0.1。
- 能通过 USB 收发 DFR 协议的主机软件，用于向面板发送画面。

| 板卡 | ESP32-P4 版本 | 项目预设 |
| --- | --- | --- |
| WT9932P4X-TINY（当前默认） | v3.x（最低 v3.0） | `sdkconfig.wt9932p4x_tiny` |
| WT9932P4-TINY | v1.x（最低 v1.0） | `sdkconfig.wt9932p4_tiny` |

## 构建与烧录

在仓库根目录运行以下命令。日常构建与验证复用同一个 `build/` 目录及其缓存。

```text
idf.py -B build build
```

使用 WT9932P4-TINY 或切换板卡时，先运行选板命令，选择与实物对应的型号，再重新配置并构建。

```text
idf.py -B build set-board
idf.py -B build reconfigure build
```

应用镜像位于 `build/touch8.bin`。将开发板的 FUSB 接到电脑，替换示例中的串口后烧录并查看日志。

```text
idf.py -B build -p COM3 flash monitor
```

将 HUSB 接到使用 Touch Bar 的主机。USB 设备使用 `05ac:8600`，接口 0（`MI_00`）为触摸 HID，接口 1（`MI_01`）为 DFR Bulk 显示。启动日志中的 `Initialized 2170x60 Touch Bar panel` 和 `USB configured at ... speed` 分别对应面板初始化和主机完成 USB 配置。面板启动时会清黑，收到主机发送的画面后才会显示内容。

### 配置与分支切换

AIPOC 使用 `build/sdkconfig.aipoc` 保存本地 menuconfig 选项。`display-test` 的彩虹测试使用 `build/sdkconfig`。两个分支复用同一构建目录，切换后运行 `idf.py -B build reconfigure build`，确保重新解析组件依赖和板卡配置。

项目默认值在 `sdkconfig.defaults` 中。需要共享 menuconfig 改动时，把对应选项写入该文件并提交。芯片版本由板卡预设和 `sdkconfig.board` 管理。已有本地配置会覆盖默认值，需要恢复默认时先将 `build/sdkconfig.aipoc` 改名备份，再重新配置。

默认启用 PSRAM 和一个 TinyUSB HID 接口，关闭 WT BSP 的 USB CDC 虚拟串口。HUSB 上的触摸和显示由应用提供，FUSB 仍用于烧录和日志。

## 启用 J79 触摸

仓库不包含 J79 RAM 固件。没有该固件时仍可构建并使用显示功能，串口会记录 `SPI touch unavailable: ESP_ERR_NOT_FOUND`。

将采用 SPI 传输字节序的 A1706 J79 RAM 固件放到仓库根目录下的 `firmware/a1706.bin`，然后重新配置并构建。构建会校验固件的 SHA-256，并将它嵌入应用镜像。

```text
idf.py -B build reconfigure build
```

固件存放在其他位置时，可以通过 `-D "TOUCH8_J79_FIRMWARE=固件的绝对路径"` 覆盖默认路径。

如有从模组读取的 1732 字节原始 `MtCl` 校准数据，可在构建命令中同时加上 `-D "TOUCH8_J79_CALIBRATION=C:/firmware/module-mtcl.bin"`。校准文件也可以使用相对于仓库根目录的路径。CMake 会缓存这两个选项，后续增量构建会沿用。重新烧录后，串口出现 `J79 ready` 表示触摸控制器已启动。

## GPIO 接线

下表列出转接板与 ESP32-P4 之间由应用使用的 GPIO。显示数据走一条 MIPI DSI 数据通道，触摸 SPI 使用 125 kHz、Mode 0。

| 信号 | ESP32-P4 引脚 |
| --- | --- |
| 面板 RESET | GPIO31 |
| J79 SPI MISO / SCLK / MOSI / CS | GPIO27 / GPIO28 / GPIO29 / GPIO30 |
| J79 IRQ | GPIO16 |
| J79 CLKIN（32.768 kHz） | GPIO34 |
| J79 RESET（开漏） | GPIO36 |
| J79 GPIO2 / DETECT / LID | GPIO26 / GPIO32 / GPIO33 |

## 源码入口

- [`main/display.c`](main/display.c) 初始化和刷新 MIPI DSI 面板。
- [`main/usb_av.c`](main/usb_av.c) 和 [`main/usb_dfr.c`](main/usb_dfr.c) 接收 USB Bulk 数据并处理 DFR 显示命令。
- [`main/touch.c`](main/touch.c) 和 [`main/touch_j79.c`](main/touch_j79.c) 启动 J79、读取触摸帧并解析触点。
- [`main/usb_device.c`](main/usb_device.c) 和 [`main/usb_descriptors.c`](main/usb_descriptors.c) 初始化 USB 复合设备并上报 HID 触摸事件。
- [`components/wt_bsp/`](components/wt_bsp/README.md) 提供 Wireless-Tag 板级支持和选板工具。

## 致谢
 - [yukidama/schlitzblende](https://gitlab.com/yukidama/schlitzblende)
 - [realTiX 的转接板和固件提取](https://oshwhub.com/realtix/cyberwand_touchbar)
 - [linux/apple_z2.c](https://github.com/torvalds/linux/blob/master/drivers/input/touchscreen/apple_z2.c)
 - [linux/appletbdrm.c](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/tiny/appletbdrm.c)

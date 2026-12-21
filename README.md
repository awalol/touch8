# Touch8 彩虹亮屏测试

本分支默认使用 WT9932P4X-TINY（ESP32-P4 v3.0 及以上的 v3.x 芯片）。板卡与 WT9932P4-TINY 共用 BSP 引脚定义，后者的 v1.x 固件不能混用。

在已激活 ESP-IDF 6.1.1 的终端中执行以下命令。

```sh
idf.py build
idf.py -p COMx flash monitor
```

把 COMx 换成实际串口。切换芯片版本后需要完整烧录 bootloader、分区表和应用。

上电后，2170 × 60 面板应沿长边显示连续滚动的红、黄、绿、青、蓝、紫渐变。程序使用 GPIO31 复位、LDO3 供电和单通道 513 Mbps MIPI DSI。每次只生成一列 RGB888 数据，无需 USB 主机、触摸固件或 PSRAM。

## 保存配置

- WT BSP 将 menuconfig 的结果写入 build/sdkconfig。该文件是本地缓存，切换 Git 分支时可能沿用之前的值。
- 项目通用选项保存在 sdkconfig.defaults。修改后可用 idf.py save-defconfig 导出差异，提交前检查是否混入了板卡专属选项。
- 芯片版本保存在 sdkconfig.wt9932p4x_tiny。执行 idf.py set-board 并选择 WT9932P4X-TINY 后，将生成的 sdkconfig.board 和 sdkconfig.board.Kconfig 一并纳入版本控制。
- 如果旧缓存覆盖了默认值，先将 build/sdkconfig 改名备份，再运行 idf.py reconfigure build。保留 build 目录中的其他缓存。
- 编译后检查 build/sdkconfig 中的 CONFIG_ESP32P4_REV_MIN_FULL，当前测试固件应为 300。

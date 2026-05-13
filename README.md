# Christian Alarm — 基督教主题智能闹钟

基于 [ESP-Brookesia](https://github.com/espressif/esp-brookesia) 框架的基督教主题 AI 闹钟设备，运行在 ESP32-S3 / ESP32-P4 芯片上。融合 AI 语音交互与 LVGL 触屏界面，以语音对话形式提供每日灵修、圣经经文诵读、祷告提醒与基督教冥想引导等功能。

## 功能

- 基督教主题 AI 对话 — 每日灵修、经文解读、祷告引导
- 智能闹钟 — 定时祷告提醒、晨间灵修唤醒
- LVGL 触屏界面 — 十字架/Emote 表情动画屏 + 设置屏（WiFi、亮度、音量、闹钟设置）
- 语音交互 — 唤醒词检测、语音采集、TTS 经文诵读播放
- WiFi 配网 — STA 扫码连接 + SoftAP 兜底
- 性能监控 — 线程/内存实时性能剖析

## 支持的硬件

| 开发板 | 芯片 |
|---|---|
| ESP-BOX-3 | ESP32-S3 |
| ESP Vocat Board v1.0 | ESP32-S3 |
| ESP Vocat Board v1.2 | ESP32-S3 |
| ESP32-S3-Korvo-2 v3 | ESP32-S3 |
| ESP32-P4 Function EV Board | ESP32-P4 |

## 前置条件

1. [ESP-IDF v5.5+](https://docs.espressif.com/projects/esp-idf/)
2. [ESP-Brookesia](https://github.com/espressif/esp-brookesia) 仓库放在同级目录：

```
esp32/
├── Alarm/           # 本项目
└── esp-brookesia/   # ESP-Brookesia 框架
```

## 编译 & 烧录

```bash
. $IDF_PATH/export.sh
idf.py set-target esp32s3      # 或 esp32p4
idf.py menuconfig              # 配置 AI Agent 凭据
idf.py build
idf.py flash monitor
```

## 配置

通过 `menuconfig` → `Alarm Configuration` 配置语音 Agent：

```bash
idf.py menuconfig
```

语音 Agent 默认启用，无需额外凭据配置。

## 说明

- UI 由 SquareLine Studio 1.6.0 生成（LVGL 9.3），编辑源文件请使用 `squareline_project/` 下的 `.spj` 项目
- 唤醒词使用 WN9_HIESP 模型
- 分区表 `partitions_16m.csv` 适用于 16MB Flash
# Alarm
# Alarm

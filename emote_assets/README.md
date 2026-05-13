# 自定义 Emote 动画资源

本目录存放项目定制的 emote 布局配置，用于覆盖 `managed_components/espressif2022__esp_emote_assets/` 中的默认配置。

## 修改说明

相对原始配置的改动：

- **关闭镜像**：`eye_anim` 和 `emerg_dlg` 的 `mirror` 从 `"auto"` 改为 `"false"`
- **居中播放**：`align` 从 `GFX_ALIGN_LEFT_MID` 改为 `GFX_ALIGN_CENTER`，`x`/`y` 设为 0

这样 EAF 动画文件会以全屏居中方式播放，不再左右镜像生成双眼效果。

## 使用方法

由于 `managed_components/` 在 `.gitignore` 中不会被提交，每次首次构建（或清理后重新下载依赖）需要手动应用配置：

### 1. 覆盖 layout.json

```bash
cp emote_assets/360_360/layout.json managed_components/espressif2022__esp_emote_assets/360_360/layout.json
```

### 2. 替换 EAF 动画文件

将自定义的 `.eaf` 动画文件放到以下目录：

```
managed_components/espressif2022__esp_emote_assets/emoji_large/
```

该目录下的 EAF 文件列表（替换对应文件即可）：

| 文件名 | 对应表情 |
|--------|---------|
| Happy.eaf | happy, laughing, funny, loving, embarrassed, confident, delicious, silly, surprised, relaxed |
| Sad.eaf | sad |
| cry.eaf | crying |
| sleep.eaf | sleepy |
| angry.eaf | angry |
| shocked.eaf | shocked |
| confused.eaf | thinking, confused |
| neutral.eaf | neutral (idle) |
| winking.eaf | winking |
| listen.eaf | 语音监听动画 |

表情与 EAF 文件的映射关系定义在 `managed_components/espressif2022__esp_emote_assets/360_360/emote.json` 中。

### 3. 构建 & 烧录

```bash
idf.py build
idf.py flash monitor
```

## 注意事项

- EAF 文件的分辨率应为 **360x360** 以匹配屏幕
- 如果只需要一种全屏动画，可以让所有表情都映射到同一个 EAF 文件（修改 `emote.json`）
- `managed_components/` 执行 `idf.py fullclean` 或删除后会被重新下载，需重新执行上述覆盖步骤

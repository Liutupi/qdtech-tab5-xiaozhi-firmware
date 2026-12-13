# 小智桌面固件：QDTech S3 → M5Stack Tab5 移植

这是面向 M5Stack Tab5 的开发中固件。`qdtech-tab5-native` 变体直接按 1280 × 720 绘制 Nabo 主界面、时分秒翻页时钟与应用页；支持配网、亮度、音量、网络电台、音乐歌词、ICU 计算器和人体感应。原 `qdtech-tab5` 变体保留旧桌面。当前公开版本为 [v1.0.21](https://github.com/Liutupi/qdtech-tab5-xiaozhi-firmware/releases/tag/v1.0.21)。各功能的实机验证程度见 [移植状态](PORTING_STATUS.md) 和 [交接本](HANDOFF.md)。

## v1.0.21 电台播放与稳定性

- 支持分段直播的蜻蜓电台优先预取同一台的音频片段，保留 MP3 和中继回退。预取可抵抗短时网络波动，直播会有一定延迟。
- 播放前校验音频帧，更换 MP3 解码器，修复连续解码出错后释放内存时可能触发的重启。调整语音唤醒检测窗口，并错开 Wi-Fi 连接和 SD 卡初始化。
- 新增「NAS 歌曲库」，支持分类、搜索、歌词和连续播放。推荐歌单优先查找 NAS 音源。相关功能需要兼容的 Muse relay 和已入库的歌曲。

实机验证版在「广东音乐之声」连续播放超过 4 分钟，随后切换至「河北音乐广播」和「两广之声音乐台」。这次测试未记录到缓冲耗尽或异常重启。部分设备仍可能出现 SD 卡读取超时或耳机检测超时。安装范围和校验方法见 [v1.0.21 发布页](https://github.com/Liutupi/qdtech-tab5-xiaozhi-firmware/releases/tag/v1.0.21)。

## 历史版本

v1.0.18 新增 NABO 每日推送：今日运势的九个模块、今日学习、今日待办和本地往日回顾；主页每日卡片可显示提醒并跳到对应板块。推送页左下角播放真实 SD 人物动画，用户已确认提醒、跳转、动画及返回正常。沿用现有 SD 动作库，无需重复拷卡；需要部署中转站推送接口，见[推送约定](docs/nabo-daily-push.md)。白天主页动作插播、早间运势等未完成的实机验收范围见 [v1.0.18 验证记录](docs/tab5-v1.0.18-validation.json)。

v1.0.15 修复 3.5mm 耳机口只有一侧出声，以及插入耳机后扬声器仍播放的问题。已用绿联 CM403 和蓝牙耳机实测双耳出声、插入关闭外放、拔出恢复外放。左右耳播放相同内容；原有音乐解码中的单声道混音保持不变。已有兼容设备只需更新主程序，SD 动画与升级程序无需重装。


v1.0.17 修复每日推荐开始播放后重启：音乐播放期间延后完整节目刷新，内存不足时保留缓存；歌曲命令和解析继续工作。已在用户复现的 P4 rev 1.3 上确认同功能修复版连续播放超过 162 秒，用户回复正常；201 项宿主测试通过。保留此前已选入的 26 个装饰动作及原 4 个状态片段，空闲等待为 15–30 秒并对齐原待机循环。验证范围见 [v1.0.17 验证记录](docs/tab5-v1.0.17-validation.json)。

v1.0.16 重排 NABO 网络电台与每日节目页，复用同一套录音室动画；网络电台支持 1,079 台及地区/类型波段，每日节目页新增可重启保留的歌曲收藏与 48 px 歌词。用户已确认画面、声音、动画、收藏保存及点播正常。新版录音室和台表位于 SD `tab5/nabo/radio-v1/`，配套完整 SD 包见本版 Release；在线升级只更新主程序，尚未安装此目录的设备需要另行复制。所有电台、播客和歌曲通过 NAS 统一为 96 kbps / 44.1 kHz / 双声道，播放器保留真实左右通道，并提供暂停续播与独立停止；歌词随实际音频进度暂停。**升级前需先部署 NAS 的 `/stream96` 接口并配置 Muse 地址**；收藏点播还依赖 `/song`。首次转码可能需要等待，部署和使用方法见[板级说明](main/boards/qdtech/tab5/README.md)。

## 固件与在线升级

设置页的 **固件升级** 会检查 GitHub 最新 Release，把主固件下载到 SD 卡并校验 SHA-256，然后由 `ota_0` 里的升级程序改写主固件；Wi‑Fi 等 NVS 设置不会被在线升级覆盖。原理与限制见 [HANDOFF.md](HANDOFF.md#v1002026-09-30与在线升级-ota)。

v1.0.18 已把升级检查地址修正到本 Tab5 仓库。v1.0.17 及更早版仍指向 S3 仓库。请先核对分区布局，兼容设备通过 USB 仅将新版主程序写到 `factory` 的 `0x20000`。SD 卡出现读写错误时也请选用 USB。串口与其他设备共用时须先核对 MAC，使用 `--after hard-reset`。

首次从旧分区布局升级需要一次 USB 刷写（分区表、主固件和升级程序）；已有兼容分区布局的设备可在设置页升级。NAS 网易云点歌路径还要求 NAS 上的 Muse relay 和网易云 MCP 容器按 [板级说明](main/boards/qdtech/tab5/README.md) 配置；单独刷固件不会建立 NAS 服务。

## NABO 动作库

v1.0.17 的 `lively-v1` 库包含 26 个已选半身动作与原待机、工作、入睡和睡眠片段，共 30 个文件，沿用统一 B 宽框与音频/交互优先规则。原 18 个文件内容保留，新增动作不改变原动作索引；原片边缘截断的 E02R1 继续暂缓接入。

配套完整 SD 包见 [v1.0.18 发布页](https://github.com/Liutupi/qdtech-tab5-xiaozhi-firmware/releases/tag/v1.0.18)，将 ZIP 中的 `tab5/` 合并复制到卡根目录，保留私人文件与收藏。已安装 2026-10-21-v2 的设备无需再次复制动作；只有旧版库的设备需更新 SD 才能显示新增动作。在线升级只更新主程序。动作列表、格式和编排见[动作库说明](docs/nabo-action-library.md)。

## MD 世嘉与 NES 游戏

MD 世嘉和 NES 游戏已接入最新游戏页。MD 需随版升级程序 **1.2.2**；在线升级仅更新主程序，旧设备还需用 USB 将升级程序写到 **`0xc20000`**。按键、ROM 目录和构建说明见[板级说明](main/boards/qdtech/tab5/README.md#md-与-nes-手柄游戏)。

## Muse 电台与播客

v1.0.9 起，Muse 电台页分开提供“播放播客”和“播放推荐歌曲”，支持手动刷新节目。原声播客使用 NAS relay 托管的 MP3，v1.0.21 的推荐歌曲优先按歌名和歌手查询 NAS 歌曲库，未收录时按中继支持的来源解析。字幕以实际播放的音频帧为时钟，当前段落高亮并自动滚动；手动浏览文案时会暂缓自动滚动。未提供时间轴的节目仍显示全文。

Relay 支持分片上传音频和单独推送字幕，可接收 Muse 的 `lines` 时间轴 JSON。接口、认证、上传客户端与参数见 [Muse relay 说明](tools/muse-relay/README.md)。设备固件和 relay 均需更新才能使用这些功能。

## 来源与硬件

- 产品来源：[Liutupi/qdtech-s3-touch-lcd-3.5-xiaozhi-firmware](https://github.com/Liutupi/qdtech-s3-touch-lcd-3.5-xiaozhi-firmware)，取自提交 `d5435ca9a4f456804b280066b73a69cdf1b1dba6`。
- 小智底座：提交 `4632dc51f0a5ad26e08542e131e6e48da41e4ff3`。本仓库保留其 Git 历史和根目录 MIT 许可证。
- 硬件：[M5Stack Tab5](https://docs.m5stack.com/zh_CN/core/Tab5)，ESP32-P4 + ESP32-C6、720 × 1280 MIPI 屏、ES8388/ES7210 音频、SD 卡。已在一台 P4 v1.3、ST7121 屏设备上测试。
- `components/nofrendo` 源于上述 QDTech 项目，文件头声明 GNU Library General Public License v2；其他第三方组件由 ESP-IDF 组件管理器取得，各自许可证以组件内容为准。

## 从新电脑继续开发

安装 **ESP-IDF 6.1**（最低支持 6.0.1，包含 ESP32-P4 工具链；不支持 5.x），克隆本仓库后在已激活 IDF 的终端运行：

```sh
python scripts/build.py qdtech/tab5 --name qdtech-tab5-native
```

`qdtech-tab5` 面向 P4 rev 1.x；`qdtech-tab5-p4x` 面向 rev 3 或更新芯片。先运行 `esptool.py --chip esp32p4 --port <串口> chip_id` 确认硬件版本。构建脚本使用 `main/boards/qdtech/tab5/config.json`、`sdkconfig.defaults*` 和 `partitions/qdtech_tab5.csv`。第一次构建需联网下载组件。不要将本地 `sdkconfig`、`build/`、设备备份、Wi‑Fi 凭据或 NVS 数据加入公开仓库。

烧录前阅读 [交接本的刷机与数据保护部分](HANDOFF.md#刷机与数据保护)。

P4 rev 1.x 的主程序与 SHA-256 清单见 [最新 Release](https://github.com/Liutupi/qdtech-tab5-xiaozhi-firmware/releases/latest)。首次安装所需的资源、bootloader、分区表、独立升级程序和 SD 素材见 [v1.0.19 底包](https://github.com/Liutupi/qdtech-tab5-xiaozhi-firmware/releases/tag/v1.0.19)。其他芯片版本请按对应变体从源码构建。

## 文档

- [HANDOFF.md](HANDOFF.md)：环境、代码入口、构建、已验证结果、继续工作的顺序。
- [PORTING_STATUS.md](PORTING_STATUS.md)：逐项状态、实机问题及可执行的后续计划。
- [Tab5 板级说明](main/boards/qdtech/tab5/README.md)。

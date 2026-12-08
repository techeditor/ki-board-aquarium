# Ki-board 摸鱼（Off the Hook）

[English](README.md)

Ki-board 上的桌面电子鱼缸，把 Kiro Crew 会话显示成游动的鱼。硬件：Tuya T5AI-Core（BK7258）加 Ki-board 扩展板
（320x240 ST7789 屏、6 个键、EC11 旋钮、7 颗 WS2812、麦克风）。产品名是“摸鱼 Off the Hook”；仓库名、文件名和部分协议字段
仍沿用工作名 aquarium。

- **固件 0.4.6**（TuyaOpen 应用）：缸里固定 7 条鱼（6 条 Kiro Crew 会话鱼、1 条自由鱼），按 boids 规则游动；会饿、会追食、
  被拍手吓散再聚回；对麦克风吹气产生气泡（带合成的“咕噜”声）；手机贴近屏幕撒鱼食（BLE 信号强度）；7 颗灯随昼夜、饥饿、
  受惊和会话颜色变化；按键配置菜单；自动昼夜；Kiro 小鬼彩蛋。画面全部来自主题包：固件内置“经典”，仓库另带“软糖果冻 Jelly Pop”，板子上有两个槽（A、B）
  放 Companion 写入的主题包。
- **Companion 0.4.5**（Windows 桌面应用，Tauri 2 + Rust）：读本机 Kiro Crew 的会话状态（只读：不发消息、不批准、不改配置），
  经 USB 串口发给板子；日志；Wi-Fi 页（扫描、连接、已保存网络）；主题页（把 `.aqtheme` 文件写进槽 A 或 B，在内置和槽之间
  切换，删除）。macOS 版能编译，没有在 Mac 上运行过。

固件和 Companion 按同一版本设计，请用同一次发布的固件和 Companion。用户指南是中文主版，英文副本见 [docs/user-guide.en.md](docs/user-guide.en.md)。

## 文档

| 文档 | 内容 |
|---|---|
| [用户指南](docs/user-guide.md)（[English](docs/user-guide.en.md)） | 烧录、屏幕、按键、菜单、声音和手机互动、Kiro Crew 联动、主题、串口命令 |
| [Crew 联动协议](docs/crew-link-protocol.md) | Companion 和板子之间的行协议 |
| [Companion](companion/README.md) | 构建、测试、设置、安全说明 |
| [主题](themes/README.md) | 两个样式包（经典、软糖果冻 Jelly Pop），以及用 Companion 把 `.aqtheme` 文件写进板子 |

## 快速开始

1. 构建固件（Linux，需要 [TuyaOpen](https://github.com/tuya/TuyaOpen) 检出目录，只读不改）：

   ```bash
   TUYAOPEN_ROOT=<TuyaOpen 路径> scripts/build_firmware.sh
   # 产物：build/release/firmware/ki_board_aquarium_QIO_<版本>.bin（和 SHA256SUMS）
   ```

2. 用涂鸦官方工具 [tyutool](https://tuyaopen.ai/tyutool)（或 TuyaOpen 文档里的烧录方式，见
   [TuyaOpen 环境搭建](https://tuyaopen.ai/docs/quick-start/enviroment-setup)）烧录 QIO 镜像，先打开板上电源开关。
   本仓库不提供烧录脚本。只写应用镜像：**不要覆盖 `0x7C9000` 之后的区域**（设备授权、射频校准和键值数据），
   不要整片擦除，也不要把自定义地址范围设到 `0x4EA000`（主题槽）或更后面。详见 [scripts/README.md](scripts/README.md)。

3. 构建并运行 Companion（见 `companion/README.md`），选板子的串口，再开一个 Kiro Crew 会话。

`scripts/build_firmware.sh` 带中文用法：`-h`、`-help`、`--help` 或 `-?`。

## 目录

```
firmware/aquarium/   TuyaOpen 应用（C），T5AI-Core + Ki-board
firmware/tests/      PC 上的测试（模拟、渲染、检测器、协议），run.sh，不需要板子
companion/           桌面应用（Tauri 2 + Rust，纯 HTML/JS 前端）
scripts/             build_firmware.sh（Linux）
third_party/fonts/   必须随源码发布的字体授权文本
assets/kiro/、tools/gen_kiro/、tools/gen_font12.py   Kiro 小鬼素材和两个生成文件的生成脚本
themes/             样式包 .aqtheme 文件：“经典”（固件内置）和“软糖果冻 Jelly Pop”
docs/                用户指南（中英文）、Crew 联动协议
```

## 离线测试（不需要板子）

```bash
firmware/tests/run.sh
cd companion/src-tauri && cargo test
```

## 许可

Apache-2.0，见 [LICENSE](LICENSE) 和 [NOTICE](NOTICE)。Kiro 名称和 Kiro 幽灵图形不在该许可范围内，见 [NOTICE](NOTICE) 里的商标声明。像素字体使用 SIL Open Font License 1.1（文本在 `third_party/fonts/`）。

# scripts/

| 脚本 | 作用 |
|---|---|
| `build_firmware.sh` | 在 Linux 上对 TuyaOpen 构建固件（需要 TuyaOpen 检出目录，只读不改）。`-help` 看用法 |

```bash
TUYAOPEN_ROOT=<TuyaOpen 路径> scripts/build_firmware.sh
```

产物：`build/firmware/`（`tos.py` 的全部输出）和 `build/release/firmware/ki_board_aquarium_QIO_<版本>.bin` 加 `SHA256SUMS`。脚本检查镜像小于 0x4EA000 字节，再往后是主题槽。

构建在 TuyaOpen 检出目录的构建锁里运行（默认 `platform/T5AI/.aquarium-build.lock`，用环境变量 `AQUARIUM_BUILD_LOCK` 改路径；系统没有 `flock` 命令时不加锁），因为 `platform/T5AI/t5_os/build` 是同一个 TuyaOpen 检出目录下所有构建共用的，构建前会清空它。

## 烧录

本仓库不提供烧录脚本。请用涂鸦官方工具把构建出的 QIO 镜像（`*_QIO_<版本>.bin`）烧进 T5AI-Core，**只写应用分区**：

- [tyutool](https://tuyaopen.ai/tyutool)：图形界面和命令行都有，选芯片 `t5ai`、选串口和 `.bin` 文件即可；命令行大致是 `tyutool write -d t5ai -p <串口> -b <波特率> -f <镜像文件>`，具体参数以 tyutool 文档为准。
- 或者按 TuyaOpen 文档的方式，用 `tos.py flash` 烧录，见 [TuyaOpen 环境搭建](https://tuyaopen.ai/docs/quick-start/enviroment-setup) 和 [TuyaOpen 仓库](https://github.com/tuya/TuyaOpen)。

烧录前先打开板上的电源拨动开关。

**重要：不要覆盖 0x7C9000 之后的区域。** 这里存放设备授权、射频校准和键值数据，被覆盖后板子可能无法恢复。flash 分区如下（与 TuyaOpen 里 T5AI 的 `tuya_app` 分区文件 `platform/T5AI/t5_os/projects/tuya_app/partitions/bk7258/auto_partitions.csv` 一致）：

| 地址范围 | 内容 |
|---|---|
| 0x000000-0x022000 | 引导程序（bootloader 和 tuyaboot） |
| 0x022000-0x4EA000 | 应用（QIO 镜像写到这里） |
| 0x4EA000-0x7C9000 | SDK 的 ota 分区，本固件用它放主题槽 A、B（由 Companion 写入） |
| 0x7C9000-0x800000 | ota_mgr、usr_config、tuya_data（键值、授权）、sys_rf（射频校准）、sys_net：**绝不写** |

只烧 QIO 应用镜像；不要选整片擦除，不要把自定义地址范围设到 0x4EA000 或更后面。这个镜像会替换板上原来的固件。

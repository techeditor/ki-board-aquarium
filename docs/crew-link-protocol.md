# Kiro Crew 互动链路协议（Crew Link，版本 1）

用途：Aquarium Companion（电脑）把 Kiro Crew 会话状态发给鱼缸，鱼缸把「知道了」回给 Companion。
固件和 Companion 都按最新版设计，不做新旧版本兼容；版本字段 `v` 不等于 1 的帧直接丢弃。
语义尽量与键盘 display 协议对齐：JSON Lines，字段 `v` / `seq` / `type` / `payload`，`ping`/`pong` 心跳，`hello`/`hello_ack` 握手，未知 `type` 忽略。

## 1. 载体和分帧

- 第一版：USB 串口（UART0，115200 8N1，与现有串口命令和日志共用，Companion 的波特率可选）。传输层在 Companion 里是一个 `Transport` 接口，BLE GATT 以后作为另一个实现接入，帧内容不变。
- 一帧一行，以 `\n` 结尾，总长不超过 300 字节：

```
{"v":1,"seq":12,"type":"state","payload":{"slot":0,...}}*5A\n
```

- `*HH` 是帧校验：`{` 到 `}`（含）所有字节的 XOR，两位大写十六进制。校验不对的帧丢弃（串口日志可能插进帧中间，校验用来发现这种情况）。
- 与日志区分：板子现有输出全部以 `#` 开头（`#STAT`、`#M`、`#KIROCODE` 等）；Crew Link 帧以 `{"v":` 开头。固件收到以 `{` 开头的行才交给 Crew Link，其余仍是原有串口命令。
- JSON 只用平面对象，值只有整数和不含 `"` 和 `\` 的字符串。字符串里的 `"` `\` 和控制字符由发送方替换成空格。固件用最小的键查找解析，不带 JSON 库。

## 2. 帧

### PC → 板

| type | payload | 说明 |
|---|---|---|
| `hello` | `app`（字符串）、`ver`（整数，协议版本） | 连接时发一次，串口重开也发。板子回 `hello_ack`。 |
| `state` | `slot` 0..5、`st`、`title`、`tool`、`rev` | 一个会话槽位的状态。`title` 最多 48 字节（0.3.3 起，原 15；约 16 个汉字），`tool` 最多 15 字节（UTF-8 在字符边界截断；固件收到更长的 `title` 会在字符边界截断，不拒绝）。`rev` 是 Companion 的全局修订号，每发一次 `state` 加 1。 |
| `ping` | `rev` | 心跳，Companion 每 5 秒一次（有 `state` 帧时也算心跳）。 |

`st` 枚举：`idle`（空闲）、`running`（运行中）、`tool`（调用工具）、`waiting`（等用户确认或提问）、`error`（出错）、`done`（完成）、`off`（槽位释放，会话不再关注）。

### 板 → PC

| type | payload | 说明 |
|---|---|---|
| `hello_ack` | `fw`（固件版本）、`crew`（0/1，Kiro Crew 互动开关）、`slots`（6）、`proto`（1） | `crew` 为 0 时板子不处理任何 `state`/`ping`，Companion 应提示「请在鱼缸菜单打开 Kiro Crew 互动」。 |
| `pong` | `rev`（板子最后收到的 `rev`）、`up`（开机毫秒）、`alert`（未确认提醒数）、`conn`（1） | 回应每个 `ping` 和每个 `state`。Companion 发现 `rev` 落后超过 2 秒就重发全部槽位的 `state`。 |
| `ack` | `slot`（0..5，被清除的那个槽位；0.3.5 起一次只清一个）、`why`（`knob` 或 `whistle`） | 用户在鱼缸上说了「知道了」。Companion 只记录和显示，**不对 Crew 做任何写操作**。 |

## 3. 会话槽位

- 6 个槽位（`AQ_CREW_SLOTS`，0.3.6 起，原 4 个）。Companion 负责把会话映射到槽位（每槽 固定 / 自动 / 不用，见 Companion 的 README）；槽位到会话的对应关系只在 Companion 里，板子只知道槽位号和短标题。「不用」的槽位 Companion 发 `off`。
- 串口接收：固件的接收缓冲 2048 字节（0.3.6，原 1024），足够 6 帧最长 300 字节的帧；Companion 帧间隔 60 ms，固件每个循环最多处理 8 行，6 帧全量重发处理得完。
- 颜色：槽位 0..5 固定六种鱼色（橙、天蓝、黄绿、粉紫、青绿 #3CDCB4、紫罗兰 #9B7BFF），Companion 的日志窗用同样的颜色名。
- 运行中（`running`/`tool`）的槽位游在前面，其余在后面。

## 4. 心跳和超时

- 板子收到任何校验正确的帧（`hello`、`state`、`ping`）就刷新「最后收到」时间。
- 30 秒（`AQ_CREW_TIMEOUT_MS`）没有任何有效帧：板子标记为「已断开」，清空所有槽位，回到普通鱼缸。再收到 `hello` 或 `state` 时重新连接。
- Companion 每 5 秒一个 `ping`，所以正常不会触发超时；Companion 退出、串口拔掉都会在 30 秒内回到普通鱼缸。

## 5. 「知道了」

- 板子上有未确认的提醒（`waiting` 或 `error`）时：按一下旋钮，或吹出口哨暗号（两声口哨），都清除小鬼标签上当前显示的那一个提醒并发一帧 `ack`（有多个提醒时按几次清几个）。没有提醒时旋钮按下仍是投喂，口哨暗号仍是 Kiro 彩蛋。
- 清除是本地的：该槽位显示为空闲，直到它的 `st` 变成别的值再被 `state` 帧更新。第一版不从鱼缸批准或控制 Agent。

## 6. 隐私

- 帧里不放会话全文，只放状态、截断后的短标题和工具名。
- 板子不保存这些内容到闪存，也不在串口日志里回显标题。

## 7. 开关

- 菜单项「Kiro Crew 互动」（默认关，存档）关闭时：模块不运行，`state`/`ping` 被丢弃，不画任何状态，不改灯光，不影响鱼群、口哨/拍手/吹气、手机 BLE 投喂、Wi-Fi 校时和彩蛋。唯一的例外是对 `hello` 回一帧 `crew:0` 的 `hello_ack`，让 Companion 知道开关没开。
- 菜单第二行显示连接状态：关、等待 Companion、已连接（N 个会话）、已断开。

## 8. 主题包安装（0.4.0）

Companion 把主题包（`.aqtheme`）经同一个串口写进板子的主题槽。控制帧仍是本协议的 JSON 行，数据帧是二进制。固件和 Companion 按同一版本设计，不做新旧兼容。

板 → PC，`hello_ack` 之后和主题变化时发一帧：

| type | payload | 说明 |
|---|---|---|
| `theme_info` | `active`（0 内置、1 槽 A、2 槽 B）、`zh`、`en`（当前主题名）、`tc`（6 个槽位色，`"RRGGBB,…"`）、`max`（一个包的字节上限） | Companion 用 `tc` 给会话槽位上色 |
| `theme_slot` | `slot`（1 槽 A、2 槽 B）、`st`（`empty` 槽头是擦除态、`ok` 头有效、`bad` 有内容但头无效）、`zh`、`en`、`au`（作者）、`tc`（6 色，`ok` 时才有）、`id`（pack_id，8 位十六进制，`ok` 时才有） | 每次 `theme_info` 之后各发一帧（槽 A、槽 B）；Companion 的三张槽位卡片据此显示。预览图固件不报，Companion 用自己写入时缓存的（按 `id`） |

主题槽的文本命令（`docs/crew-link-protocol.md` 之外的串口命令，答复都跟一组 `theme_info` + `theme_slot`）：

| 命令 | 说明 |
|---|---|
| `THEME [0\|1\|2]` | 使用内置 / 槽 A / 槽 B。槽里没有通过检查的包时回到内置（`theme_info.active` 为 0），Companion 据此提示「板子没有切换」 |
| `THEMEDEL <1\|2>` | 删除槽里的主题：只擦该槽的第 0 个扇区（4 KB，包头），槽变为 `empty`。必须过 `aq_themeflash` 的地址守卫，槽号不是 1 或 2 一律拒绝（`#THEME,del,slot=<n>,err=-1`），0x7C9000 以后永远不写。删除正在使用的槽：板子先切回内置并存下选择，再擦；安装进行中拒绝（`err=-2`） |

安装（板子进入安装模式后暂停鱼缸和本协议的 `state`/`ping`，LCD 显示进度）：

| 方向 | type | payload | 说明 |
|---|---|---|---|
| PC → 板 | `theme_begin` | `size`、`crc`（包头里的 data_crc32，8 位十六进制字符串）、`slot`（必填，1 槽 A、2 槽 B） | 写 `slot` 指定的槽，板子不自己选槽；缺 `slot` 或不是 1、2 回 `theme_err {why:"slot"}`。写正在使用的槽：板子先切回内置主题（并存下选择），再擦该槽的第 0 个扇区，装完自动切到该槽；同一个包同一个槽再发一次就是续传 |
| 板 → PC | `theme_ready` | `slot`、`next`（下一帧的偏移）、`max` | |
| PC → 板 | `theme_baud` | `baud`（115200 以上到 3000000） | 想切到更高的速率 |
| 板 → PC | `theme_baud_ok` | `baud` | 板子发完这一帧才切；之后双方在新速率上 |
| PC → 板 | `theme_probe` | `pad`（不超过 120 字符） | 在新速率上必须被原样回显 |
| 板 → PC | `theme_probe_ack` | `baud`、`pad` | |
| PC → 板 | 数据帧 | 二进制：`A5 5A`、偏移 u32、长度 u16（≤1024）、数据、CRC-32 u32（覆盖偏移、长度、数据，小端） | 一次一帧，等回答 |
| 板 → PC | `theme_ack` / `theme_nak` | `next` | 收下 / 没收下（CRC 错、偏移不对、写扇区失败），都带板子要的下一个偏移 |
| PC → 板 | `theme_end` | 无 | 所有帧都送完 |
| 板 → PC | `theme_done` / `theme_err` | `slot` / `why` | 板子读回整包检查通过才发 `theme_done`，并回到 115200 |
| PC → 板 | `theme_abort` | 无 | 放弃，板子回到 115200 |

偏移的顺序是扇区 1 … N-1，最后是扇区 0（含包头）。速率切换失败时两端各自回到 115200：板子在新速率上 2.5 秒没有收到有效帧就自己回去，Companion 探测不通也回去，等 3 秒再发同一个 `theme_begin` 续传。板子 60 秒没有有效帧就退出安装模式，进度留在内存里，同一个 `theme_begin` 可以接着传。

板子的文本命令 `THEME [0|1|2]` 显示或切换当前主题（Companion 的"使用"按钮发的就是它）。

## 9. Wi-Fi 命令（固件 0.4.2，Companion 0.4.1 的 Wi-Fi 页）

Wi-Fi 命令是文本行（不是 JSON 帧），和 `THEME`、`STAT` 走同一条串口，板子的答复以 `#` 开头。Companion 在板子上报固件 ≥ 0.4.2 后才发。固件和 Companion 按同一版本设计，不做新旧兼容：0.4.1 及以前的 `WIFI <ssid> <密码>`（明文空格分隔）和 `#WIFILIST,<n>,<ssid>` 已删除。

**编码。** SSID 和密码在命令行里都是各自字节的十六进制（小写或大写都收，UTF-8，任意字符包括空格、引号、逗号、中文）。密码为空（开放网络）写 `-`。SSID 1 到 32 字节，密码 0 到 63 字节，不能含 0 字节；不合格返回 `rt=-1`。一条命令行最多 383 字节。**密码不出现在任何答复里，也不进板子的日志；** 板子处理完就清空命令缓冲和解码出的副本。

| 命令 | 答复 |
|---|---|
| `WIFIJOIN <ssid hex> [<密码 hex>\|-]` | `#WIFIJOIN,rt=N`：0 已开始，-1 参数不对，-2 板子正忙。随后在工作线程里连接：连上并拿到 IP 才保存，然后问时间服务器，对完断开。进度和结果看 `#WSTAT` |
| `WIFISCAN` | `#WSCAN,start,rt=N`（0 已开始，-1 忙）；扫完（几秒）后依次：`#WSCAN,begin,n=<个数>`，每个网络一行 `#WSCAN,ap,<ssid hex>,<rssi dBm>,<信道>,<加密 0/1>,<已保存 0/1>`，最后 `#WSCAN,end`。只扫 2.4 GHz；同名网络合并，保留最强的；按信号从强到弱，最多 24 个；隐藏 SSID 不列出。扫描用标准的 Wi-Fi 探测帧，期间 BLE 暂停 |
| `WIFI` | 一行 `#WSTAT,link=,busy=,phase=,reason=,ssid=<hex>,rssi=,ip=,saved=,max=,last_sync=,syncs=,fails=,state=` |
| `WIFILIST` | `#WLIST,count=N,max=8`，然后 N 行 `#WLIST,<序号 从 1 起>,<ssid hex>`（最近连上的在前；没有密码） |
| `WIFIDEL <n>` | `#WIFIDEL,<n>,rt=N`（0 成功，-1 没有这一项，-2 正忙） |
| `WIFIFORGET` | `#WIFIFORGET,rt=N` |
| `WIFIOFF` | 立即断开 |

`#WSTAT` 的字段：`link` 现在持有 IP（板子只在对时那几秒连接，所以多数时候是 0）；`busy` 工作线程在用无线电；`phase` 0 空闲、1 扫描、2 连接、3 问时间服务器；`reason` 最近一次失败的原因：0 无、1 密码错、2 找不到网络、3 超时（含没拿到 IP）、4 连上了但联系不上时间服务器（这种情况网络仍然会被保存）；`ssid` 最近一次尝试的网络（hex，没有时为空）；`rssi`、`ip` 只在 `link=1` 时有值；`saved`、`max` 已保存个数和上限；`last_sync` 上次网络对时的 UTC 秒（0 = 没有）；`syncs`、`fails` 本次开机以来对时成功、失败的次数；`state` 菜单信息页用的 `AQ_WIFI_*` 数值。

Companion 的做法：板子在线时每 5 秒发一次 `WIFI` + `WIFILIST`，扫描或连接进行中改为每秒一次；连接最长等 120 秒，扫描最长等 25 秒。Wi-Fi 答复行不进日志页（SSID 列表不是日志内容），日志里只记「扫描开始/结束」「连接 <SSID>（密码 ****）」和结果。发给板子的 `WIFIJOIN` 行在写出后立即清零，发送日志里只有 SSID，没有密码，也没有它的十六进制。


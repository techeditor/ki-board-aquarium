# Aquarium Companion（鱼缸精简版 Companion）

把本机 Kiro Crew 的会话状态通过 USB 串口发给 Ki-board 赛博鱼缸，并接收鱼缸上的“知道了”。对 Kiro Crew 只读：只读会话状态，不发消息、不批准、不改配置。协议见 [`docs/crew-link-protocol.md`](../docs/crew-link-protocol.md)。

**版本配套：Companion 0.4.7 配固件 0.4.10 或更新（当前 0.4.10；第三版主题包，最多 6 个装饰物，第二版的包要用新版工具重新打包；从 0.4.4 起的功能：7 条鱼、装饰物、音乐图标；主题槽管理、Wi-Fi 页、会话槽位色）。**不兼容更旧的固件，也不读 0.3.6 及以前的设置文件格式（读不懂就用默认设置并在日志里记一行）。

## 形式（0.3.2 起是 Tauri 原生应用）

Tauri 2 应用：原生窗口（标题“Ki-board 鱼缸 Companion”）+ 系统托盘 + 单实例。0.3.1 的“127.0.0.1 日志页 + Edge 应用窗口”已去掉，窗口页面（`frontend/`）打进程序里，通过 Tauri 命令和后端通信。

目录和键盘 Companion 对齐，便于以后合并：

```
companion/
  frontend/            窗口页面（纯 HTML/CSS/JS，没有 npm 依赖，不用打包器）
  src-tauri/           Rust 程序（Cargo.toml、build.rs、tauri.conf.json、capabilities/、icons/、src/、tests/）
  scripts/build-windows.sh   在 Linux 开发机上交叉编译 Windows exe 和 NSIS 安装包
  package.json         只有 Tauri CLI
```

`src-tauri/src` 的模块（每个一个职责，见 `lib.rs` 开头）：`crew_api.rs`、`crew_identity.rs`（Crew 只读客户端和网关身份校验，和键盘版同一份代码）、`protocol.rs`、`i18n.rs`（中英文字典，见下）、`watch.rs`、`transport.rs`（串口）、`link.rs`、`log.rs`（脱敏日志）、`settings.rs`、`app.rs`（窗口能发起的操作，参数校验都在这里，没有 GUI 代码，Linux 上能测）、`cli.rs` / `entry.rs`（命令行和 `--headless`）、`gui.rs`（Tauri 窗口、托盘、单实例，只在 Windows 和 macOS 上编译）。

## 使用

1. 鱼缸菜单里打开“Kiro Crew 互动”（默认关），USB 线接电脑。
2. 双击程序（或安装后从开始菜单启动）：自动找板子、连 Kiro Crew、打开窗口。
3. 关闭窗口默认缩到托盘继续转发（第一次关闭会问一次；设置里可改成“关窗即退出”）。托盘图标右键：显示窗口、重连、退出；鼠标悬停显示连接状态。再次启动程序只会唤起已有窗口。

命令行（可选）：

```
aquarium-companion --headless --port COM5 -v   # 不开窗口，终端运行
aquarium-companion --list-ports                # 列出 USB 串口
aquarium-companion --list-sessions             # 列出 Kiro Crew 会话
aquarium-companion -h                          # 用法
```

不带 `--headless` 时窗口照常打开，`--port`、`--watch`、`--no-board-raw`、`--log-file`、`-v` 只对本次运行生效。

共 6 个槽位（0..5：橙、天蓝、黄绿、粉紫、青绿、紫罗兰），每个槽位一条带颜色的小鱼。每个槽位有三种模式，默认 6 个全自动：

- **自动**：按优先级自动绑定会话。候选 = 所有可见会话（本机 + 开启时的远程实例，不含 Bot 派出的 worker）减去已固定在某个槽位的会话；排序 = 出错 > 等你确认 > 运行中/调用工具 > 完成 > 空闲，同级按最近一次对话从新到旧；取前 N 个（N = 自动槽数）为入选集。**稳定分配**：已在自动槽里且仍在入选集的会话保持原槽位（鱼颜色不变），只有掉出入选集的才让位给新入选的；候选不够时多出来的自动槽给板子发 `off`。多个自动槽不会绑到同一个会话。远程实例离线时它的会话不再是候选，对应的自动槽让给别的会话。
- **固定**：绑定指定会话（实例 id + 会话键）。会话找不到（已关闭）显示「找不到」，所在实例离线显示「离线」，板子收到 idle。
- **不用**：给板子发 `off`，这条鱼不出现。

`--watch <会话键>` 可重复（最多 6 个），按给出顺序固定在前几个槽位，其余槽位不用，只对本次运行生效。

## 窗口和设置

实时滚动日志，每行有时间戳和来源：

| 类别 | 内容 |
|---|---|
| crew | 连接、重连、身份校验结果、会话状态变化、鱼缸的“知道了” |
| tx | 发给板子的帧 |
| rx | 板子返回的帧（hello_ack、pong、ack） |
| board | 板子的原始串口日志（`#M`、`#KIROCODE` 等） |
| app | 程序本身（串口打开、错误） |

### 明暗、中英文、说明图标、实例名（0.3.8）

- **明暗和中英文**（0.3.9 起是顶栏最右侧的两个图标按钮）：颜色按钮点一下循环「自动（半明半暗图标，跟随系统，默认）→ 明（太阳）→ 暗（月亮）」，语言按钮（“文A”图标）在中文和 EN 之间切换。图标是内联 SVG（`currentColor`，跟随主题），点击区域 30px；悬停或聚焦显示“当前状态（点击切换为 …）”，同样的文字也是 `aria-label`，Enter / 空格可用。点一下立即生效，保存到 `config.json` 的 `theme`（`system|light|dark`）和 `lang`（`zh|en`），不影响设置页里没保存的改动，也不重连。颜色全部是 CSS 变量（`style.css` 里 `:root` 是暗色，`html[data-theme="light"]` 是亮色），字体仍是系统等宽无衬线栈。
- **一张字典**：`frontend/i18n.json`（`{"zh": {...}, "en": {...}}`）是界面文本的唯一来源。页面通过 `get_settings` 取到它，用 `L(key, 参数…)` 取文本；程序自己产生的文本（托盘菜单和提示、日志里的固定提示、设置校验错误、窗口标题）用 `i18n.rs` 的 `tr`，语言随保存的 `lang`。`cargo test` 检查中英 key 集合一致、占位符 `{0}` 一致、页面里用到的每个 key 都存在。没有的 key 会显示 key 本身。命令行 `--help` 和终端报错仍是中文（不是窗口界面）。
- **说明图标**：页面上的说明文字不再占位置，改成项目标签旁的小 **i** 图标；鼠标移上去或用 Tab 键聚焦都会显示说明（图标用 `aria-describedby` 指向同样的文字，Esc 关闭）。说明框默认出现在图标上方，上方放不下翻到下方，左右不出窗口，不接收鼠标，所以不会挡住输入控件。槽位卡片和顶部三个圆点的提示用同一套说明框。
- **实例名**：不再有写死的“本机”。Kiro Crew 的 `GET /api/instances` 只列远程实例（本机从来不是注册记录），所以本地实例的名字取自 `GET /api/dashboard/branding` 返回的 `instance_label`（在 Kiro Crew 的 Dashboard 设置里的“Instance Label”）；没设置或读不到时退回主机名（取第一段，和网关自己的退路一致）。远程实例用 `GET /api/instances` 里每项的 `name`。本地实例名出现在：状态页的实例列表第一行、槽位行的实例标签、设置页会话列表的分组标题、日志里的一行“本地实例名：…（来源：…）”。身份校验和鉴权方式没有改，这个请求和其他只读请求一样走已校验的网关。

窗口分三个 tab（默认“状态”，记住上次所在的 tab），顶部一行是三个连接小圆点（Kiro Crew、串口、板子）和 tab 切换：

- **状态**：三张连接卡片；6 个会话槽位（与鱼同色的色块、鱼名、模式「自动/固定/不用」、会话标题、状态和持续时间）；发/收/知道了计数和“重连”。
- **日志**：类别过滤、关键字搜索、暂停滚动、清空、复制、导出（写到设置文件旁边的目录并显示路径）；内存里最多 5000 条。
- **设置**：串口；槽位（上面一排 6 张槽位卡片，点卡片在自动和不用之间切换；下面是会话列表，勾选 = 固定到编号最小的自动槽，可输入文字模糊筛选）；记录板子原始日志、写日志文件、关闭窗口时缩到托盘。底部“保存并应用”；有未保存改动时切 tab 会提示。

全界面用系统字体栈（Cascadia Mono、Consolas、SF Mono、Menlo、微软雅黑、苹方、Noto Sans Mono CJK SC、monospace），不内嵌字体，也不会回落到宋体。身份校验每次请求前照常进行，日志里只在结果变化（通过/失败、网关 PID 变化）或重连时记一条；`-vv` 每次都记。设置保存到 `config.json`，不含任何令牌或密钥：

| 系统 | 配置目录 |
|---|---|
| Windows | `%APPDATA%\aquarium-companion` |
| macOS | `~/Library/Application Support/aquarium-companion` |
| Linux | `~/.config/aquarium-companion` |

## 主题页（0.4.0）

「主题」页显示板子在用的主题（名称、6 个会话槽位色）和内置、槽 A、槽 B；「使用」按钮切换。选一个 `.aqtheme` 文件后显示名称、作者、授权、槽位色和预览图（日夜并排），「写入到板子」把它装进不在用的槽：先在 115200 握手，再试 921600、460800（0.4.5 起每档切换前等 250 ms，探测帧最多发 4 次），不通自动回 115200，完成后页面显示实际波特率和没切成的原因（日志里有每一步）；上板自检：先退出窗口，`aquarium-companion.exe --test-baud --slot B --yes`（会擦掉槽 B 的主题）逐档输出结果；进度条显示百分比、速率和波特率；可以取消。写入期间 Companion 不发 Crew 帧，结束后重新打招呼。页面没有文件系统权限：文件由页面读成 base64 交给程序，程序先检查（魔数、版本、CRC、长度、目录）才排进队列。会话槽位卡片的颜色来自板子报告的主题。

## Wi-Fi 页（0.4.1，需要固件 0.4.2）

「Wi-Fi」页：上面是板子的状态（现在是否持有 IP、最近一次尝试的网络、信号、IP、上次网络对时的时间和次数、上次失败的原因），中间「扫描」列出附近 2.4 GHz 网络（信号强弱图标、加密锁、信道、已保存标记），点「连接」输入密码（可显示/隐藏）；「手动输入（隐藏网络）」自己填网络名，也可以标成开放网络。连接过程显示进度条，失败给出原因（密码错、找不到、超时、联系不上时间服务器）。下面是板子里已保存的网络（只有名称），可以删除单个、「全部忘记」（二次确认）；「断开」让板子立即断开。板子只在对时那几秒连接 Wi-Fi，所以“已连接”多数时候是没有的。

密码只在对话框的输入框和这一次 `wifi_join` 调用里存在：程序把它十六进制编码后经串口发给板子，写完立即清零；不写进设置文件、日志页、日志文件或状态，发送日志只记 SSID 和“密码 ****”。协议见 `docs/crew-link-protocol.md` 第 9 节。测试 `the_wifi_page_scans_joins_deletes_and_the_password_never_reaches_the_log_or_the_status` 用带空格、引号、逗号和中文的密码走完整个流程，检查日志、导出、状态和设置里都找不到它（也找不到它的十六进制）。

## 远程实例（0.3.5 起，只读）

Kiro Crew 的 Settings -> Remote Crew 里添加并连接的远程实例，Companion 通过**本机网关**只读显示它们的会话：只调 `GET /api/instances`、`GET /api/instances/{id}/chat-slots`、`GET /api/instances/versions`，不调 connect / refresh-token / embed-token，不连转发端口，不接触远程 token，网关身份校验不变。

- 设置页「槽位」：顶部 6 张卡片（鱼色块 + 鱼名 + 当前设定）；点卡片在「自动」和「不用」之间切换，固定的卡片点一下取消固定变回自动。下面是搜索框 + 固定高度的多选列表（约 8 行，超出滚动），按实例分组（本地实例 + 每个远程实例，显示在线/离线），worker 会话不列出。输入文字做不区分大小写的子序列模糊匹配（「sync」匹配「优化sync-mw」），同时匹配会话名和实例名，连续子串排前，匹配字符高亮；已勾选的会话即使不匹配也留在组内顶部（变暗），搜索框旁提示「已选 N 个，筛掉 M 个」；Esc 或「清空」清除搜索，搜索框按下方向键进入列表，列表里上下键移动、空格勾选。勾选 = 固定到编号最小的自动槽（勾选行显示该槽的鱼色块），可勾上限 = 6 − 「不用」槽数，勾满后其余变灰；取消勾选该槽变回自动。设置文件里是 `slots`：6 项 `{"mode":"auto"|"off"|"fixed","instance":"…","key":"…"}`，不存 token。保存时后端校验必须 6 项、同一会话不能固定两次。前端筛选函数 `frontend/fuzzy.js` 可用 `node frontend/fuzzy.test.js` 单独测试。
- 「包含远程实例」默认开；关闭后完全不请求 instances 接口。「远程会话标题前加实例名」默认开，板子上显示成「实例名：标题」（实例名取自接口给出的名字；全角冒号，总长仍 ≤ 48 字节）。
- 远程没有事件流，只能轮询：槽位里有远程会话的实例每 3 秒读一次，其余实例和实例列表每 30 秒一次，失败后退避（最长 60 秒）。接口返回 403 / 404 或解析失败，当作「没有远程实例」，只在状态变化时记一行日志。
- 远程实例离线：固定在它上面的槽位给板子发 idle，窗口显示「离线」；自动槽里它的会话不再是候选，槽位让给别的会话。本机会话不受影响。远程会话没有「调用工具」「出错」两种状态。

## 安全

- 沿用键盘版的网关身份校验（CP-09，`crew_identity.rs`）：发送 `.local_secret`、每次请求、每次 WebSocket 握手前，都检查 127.0.0.1:端口上的监听进程是当前用户的 Kiro Crew 网关，不通过就什么都不发（有测试）。
- 只连 127.0.0.1，禁用重定向、禁用代理；token 只在内存里；release 版固定读 `~/.kiro/crew`、端口 5476，不接受环境变量改路径。
- 日志不含 `.local_secret`、link token、session token、Cookie（写入时脱敏，导出时再过一遍，有测试）。发给板子的会话标题最多 48 字节（UTF-8，按字符边界截断，固件需 0.3.4 及以上；窗口里显示完整标题），不读会话正文。
- 不再监听任何端口（0.3.1 的日志页和单实例端口都去掉了）。
- Tauri 权限：页面只能调用 `build.rs` 里列出的 9 个命令（`capabilities/main.json` 逐个授权，加事件监听）；没有 shell、fs、http、dialog、notification 插件；CSP 为 `default-src 'self'`，脚本和样式都只允许自带文件，连接只允许 Tauri 的 IPC。命令参数都在后端检查（未知串口、槽位不是 6 项、同一会话固定两次、非法会话键都会被拒，有测试）。

## 构建和测试

开发机（Linux，没有 WebKit）上核心库和 `--headless` 可以直接编译和测试，窗口部分只在 Windows 和 macOS 目标上编译：

```
cd src-tauri
cargo test                      # 单元测试 + 端到端（mock gateway + 伪串口 pty）
```

### Windows（在 Linux 上交叉编译）

```
scripts/build-windows.sh                   # 出 exe + NSIS 安装包，拷到仓库的 build/release/companion/ 并更新 SHA256SUMS
scripts/build-windows.sh --exe-only        # 只出 exe
scripts/build-windows.sh --out <目录>      # 改放到别的目录
```

交付物在 `build/release/companion/`，按版本命名、旧版本不覆盖：`aquarium-companion_<版本>_x64-setup.exe`（安装包）、`aquarium-companion_<版本>_x64.exe`（独立 exe）和 `SHA256SUMS`。

路线：xwin（微软 CRT 和 Windows SDK，运行 xwin 即接受微软许可，仅内部构建用，产物不含其文件）+ LLVM（clang-cl、lld-link）。所有工具装在用户目录缓存（`AQ_BUILD_CACHE`，默认 `~/.cache/aquarium-companion-build`），不用 sudo。NSIS 的 `makensis` 没有时用 micromamba 从 conda-forge 装。运行需要 WebView2（Windows 11 自带，Windows 10 多数已装；没有则从微软官网装 Evergreen Runtime）。

在 Windows 上直接构建：装 Rust（MSVC 工具链）和 Node，在 `companion/` 下 `npm ci && npx tauri build`。

### macOS

代码能在 macOS 上编译（配置目录、串口名 `/dev/cu.*` 都按 macOS 处理），但没有在真机上跑过，也没有出包：

```
xcode-select --install          # 命令行工具
rustup target add aarch64-apple-darwin   # Apple 芯片；Intel 用 x86_64-apple-darwin
cd companion && npm ci
npx tauri build                 # 产物在 src-tauri/target/release/bundle/（.app 和 .dmg）
```

注意：Crew 网关身份校验（`crew_identity.rs`）在 macOS 上和键盘版一致，目前没有实现，一律判定失败，所以 macOS 上连不上 Kiro Crew（这是有意保持一致，不是 bug）。

## 图标

图标 B（小鬼 + 小鱼 + 气泡）。SVG 源和生成脚本在 `src-tauri/icons/src/`：改 SVG 后运行 `python3 make_icons.py`（需要 rsvg-convert 和 Pillow）重新生成 `icons/` 下的 png、`icon.ico`、`icon.icns`。16/24/32 px 用简化版（只留小鬼加底色）。托盘图标用 32x32 简化版。

## 已知限制

- “调用工具”和“出错”两个状态依赖 Kiro Crew 的 `tool_call` 事件和 `chat_message` 的 `error` 角色，已按网关源码核对字段名，还没有在真机上对着真实会话验证。
- `--port auto` 会对每个 USB 串口发一条 `VER` 来找板子。不想这样就在设置里选串口。
- 0.3.2 起的 Windows 窗口、托盘、单实例没有在真实 Windows 上运行过（开发机是 Linux，只做了交叉编译和 PE 检查）。

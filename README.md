# XS Remote

Windows 远程协助工具：一个客户端同时充当主控端和被控端，配套一个信令/中继服务端。
C++20，Win32 + DirectX 11 + Dear ImGui，媒体走 UDP + H.264，输入走 KCP，文件走独立 TCP。

> 仅用于你本人已获授权的设备。被控端首次接受连接必须由本机用户确认，托盘常驻，
> `Ctrl+Alt+Shift+Q` 一键断开。

## 当前状态

- 信令、账号、设备、会话、UDP 中继、TLS 入口、文件传输、输入注入均已实现并有实测记录。
- 视频已从 WIC-JPEG 切到 **H.264**：Media Foundation 硬件编码（NVENC / QSV / AMF）优先，
  软件编码兜底；Win7 上没有 MF 编码器时使用内置 **OpenH264**。
- 带 **FEC**（每组 XOR 冗余）、NACK、按需 IDR 和 **AIMD 拥塞控制**。
- **Win7 兼容模式**：检测到 Windows 7 自动切 GDI 抓屏、DISCARD 交换链和 OpenH264。
- 硬件解码零拷贝尚未实现（见“限制”）。

## 功能

- 账号注册/登录，PBKDF2-HMAC-SHA256 加盐存储，客户端只发送 `SHA-256("RemoteAssist:v1:<user>:<pass>")`
- 设备列表、在线状态、内网/公网地址、UDP/文件端口
- DXGI Desktop Duplication（Win8+）/ GDI BitBlt（Win7）抓屏
- H.264 编码：MF 硬件 MFT → MF 软件 MFT → OpenH264
- UDP 分片、FEC、NACK、组帧超时、按需 IDR
- KCP 输入通道，鼠标/键盘/滚轮注入，多显示器切换
- 独立 TCP 文件通道，64 KiB 分块、`.part` 断点续传、路径穿越校验
- 服务端 UDP 中继，不解析媒体；TLS 1.2+ 信令入口
- 简体中文 ImGui 界面：纯白极简、缓动动画、点击涟漪、深浅主题、无边框标题栏、托盘、开机自启、可选背景图高斯模糊
- IP 白名单、被控确认弹窗、剪贴板文本同步、会话统计（FPS/码率/延迟/RTT/丢包/恢复次数）

## 服务端网页控制台

服务端启动会带一个 **命令行终端**（cmd / Windows Terminal），可以直接敲管理命令；
同时提供内置网页控制台。两边共用同一套命令，网页里执行的命令和输出会同步回显到终端，
无论从哪边操作，看到的是同一个终端。

- 不想要命令行窗口（服务 / 无人值守）：加 `--no-console` 脱离控制台，只写日志文件。
- 重复启动：检测到实例已在运行时会打印提示并停住窗口（按任意键关闭），不会一闪而过。

- **访问令牌**：首次启动会在 `data/admin_token.txt` 生成 48 位令牌（也可以用
  `--admin-token` 指定），日志里会打印一次带令牌的完整地址。页面首次打开要求输入令牌，
  之后记在浏览器本地；顶部“切换令牌”可退出。
- **双击 exe 直接用默认浏览器打开控制台**（带令牌，免输入）。已经在运行时再双击一次，
  只会把页面重新打开，不会起第二个进程。服务/脚本方式启动请加 `--no-open-console`。
- 默认 `http://127.0.0.1:8550/`，只绑本机；`--admin-port 0` 关闭，`--admin-bind` 改地址。
- 页面每 3 秒刷新：PID、运行时长、在线设备、活跃会话、账号数、进程内存、设备表、会话表。
  命令区支持 `status / users / sessions / disable / enable / resetpwd / delete / kick / quit`，
  以及“最近日志”“踢下线”“停止服务端”等一键按钮。
- **停止服务端**：点一下直接优雅停机（`POST /api/shutdown`，等同 `quit`），不再询问账号。
- 接口：`GET /api/status`、`POST /api/command`、`GET /api/logs`、`POST /api/shutdown`；
  `GET /healthz` 返回 `ok`，给监控/负载均衡探活用。
- 安全：令牌校验（`X-Admin-Token` 头或 `?token=`）、认证失败限流
  （同 IP 60 秒内 12 次失败后返回 429）、CSP / X-Frame-Options / no-store 等响应头。

![服务端控制台](docs/server-console.png)

需要原生控制台排查时，加 `--console` 启动即可额外开一个命令行窗口。

### 部署建议

- 控制台默认只监听 `127.0.0.1`：远程管理用 SSH 隧道
  `ssh -L 8550:127.0.0.1:8550 user@server`，本机打开 `http://127.0.0.1:8550/`。
- 要直接暴露到公网，请放在 Nginx/Caddy 后面加 TLS 与 Basic Auth，并把 8550 从防火墙挡掉。
- 以 Windows 服务方式运行时是 session 0，不会弹任何窗口；启动失败只写日志，不会卡住 SCM。

## 界面

客户端 UI 是自绘的 ImGui 组件（`client/src/ui/`），不依赖图标字体或第三方皮肤：
纯白画布、墨色主按钮、1px 发丝线，所有可交互元素都带指数缓动与点击涟漪。

- `UiTheme` — 颜色令牌、四级字体（13 / 16 / 26 / 40，微软雅黑）、ImGui 全局样式。
- `UiKit` — 按钮、输入框、开关、滑杆、分段控件、状态胶囊、进度条、矢量图标、缓动函数、涟漪。
- `ClientScreens` — 登录/注册、设备列表、设置、被控请求、远程会话、文件传输六个页面。

主题默认浅色（纯白），标题栏右侧可一键切换深浅。设置页与被控请求用 ImGui 模态实现，
遮罩、焦点与窗口层级交给 ImGui；被控请求 30 秒倒计时用环形进度表示。

标题栏是无边框自绘的：拖动空白处移动窗口，双击在最大化与还原之间切换，
右侧依次是设置、退出登录、主题、最大化/还原、最小化、关闭。最小化默认进任务栏，
需要在托盘常驻可在“设置 → 通用”里打开“最小化到系统托盘”。

| 登录 | 设备列表 |
|---|---|
| ![登录](docs/ui-login.png) | ![设备](docs/ui-devices.png) |

| 设置 | 远程会话 |
|---|---|
| ![设置](docs/ui-settings.png) | ![会话](docs/ui-session.png) |

## 架构

```text
┌────────────── 客户端 A（主控） ──────────────┐        ┌────────────── 客户端 B（被控） ──────────────┐
│ ImGui/DX11 UI                                │        │ ImGui/DX11 UI                                │
│  ├─ NetworkClient（asio 线程，TLS 代理）      │        │  ├─ NetworkClient                            │
│  ├─ RemoteSession（媒体线程）                 │        │  ├─ RemoteSession                            │
│  │   ├─ H264Decoder → VideoTexture            │        │  │   ├─ DesktopDuplicator（DXGI/GDI）        │
│  │   ├─ KCP 输入发送                          │        │  │   ├─ H264Encoder（MF/OpenH264）          │
│  │   └─ FEC 组帧/NACK/IDR 请求/拥塞控制       │        │  │   └─ KCP 输入接收 → InputInjector        │
│  └─ FileTransferService（TCP）                │        │  └─ FileTransferService（TCP）              │
└───────────────┬──────────────────────────────┘        └───────────────┬──────────────────────────────┘
                │ TCP 8443 (TLS) / UDP 8444                             │
        ┌───────▼───────────────────────────────────────────────────────▼───────┐
        │ XS Remote Server                                                       │
        │  TLS 反向代理 0.0.0.0:8443 → 127.0.0.1:8543                            │
        │  信令服务（asio）：账号/设备/会话/心跳/Control 转发                    │
        │  UDP 中继 0.0.0.0:8444：按 relayToken 学端点并转发完整数据报            │
        │  accounts.json / devices.json（原子写 + 文件锁）                       │
        └────────────────────────────────────────────────────────────────────────┘
```

### 一条视频帧的路径

```text
被控端：DXGI/GDI 抓屏 → BGRA → H.264 编码 → Annex-B AU
        → 按 1100 B 切片 → 24 B 视频头 + 5 B 信封 → FEC 冗余包
        → UDP（直连 + 中继双发）

主控端：UDP 收包 → 按 frameId 组帧 → FEC 本地恢复 → 缺片 NACK
        → 拼成 AU → MF H.264 解码 → NV12→BGRA → D3D11 纹理 → ImGui
```

关键反馈环：

- 丢帧/组帧超时/解码失败 → `Control{1}` 请求 IDR，等 IDR 期间丢 P 帧；
- 接收端每 200 ms 通过 KCP 上报 `ReceiverReport`（丢包千分比 + RTT）；
- 发送端 AIMD 调码率，码率压到下限仍丢包时降帧率；
- 码率变化 >25% 时重建编码器（部分硬件 MFT 不认运行中的 MeanBitRate）。

## 目录

```text
XS Remote/
├─ CMakeLists.txt / CMakePresets.json / vcpkg.json   构建入口
├─ PROJECT_MAP.md                                     文件级项目地图（先读这个）
├─ certs/                                             开发自签证书（生产必须替换）
├─ deploy/                                            公网部署脚本与说明
├─ docs/PROTOCOL.md                                   协议（信令/媒体/文件/安全）
├─ docs/TEST_RESULTS.md                               实测记录（含 H.264 / FEC / Win7）
├─ common/                                            Result、协议、UDP、TLS 代理、平台检测
├─ client/                                            DXGI/GDI 采集、H.264、KCP、输入、文件、ImGui
├─ server/                                            账号、设备、会话、TLS 入口、UDP 中继
├─ tools/                                             Zig 本地构建、冒烟测试、Win7 导入补丁
└─ dist/                                              2026-12-01 的验证构建（旧 JPEG 链路）
```

## 构建

### 正式：VS2022 + vcpkg（x64）

```powershell
git clone https://github.com/microsoft/vcpkg.git C:\dev\vcpkg
C:\dev\vcpkg\bootstrap-vcpkg.bat
$env:VCPKG_ROOT = "C:\dev\vcpkg"
& "$env:VCPKG_ROOT\vcpkg.exe" install --triplet x64-windows

cmake --preset vs2022-x64
cmake --build --preset release
```

产物：`build/vs2022-x64/bin/Release/XS Remote.exe`、`XS Remote Server.exe`。

> 注意：CMake 工程当前没有启用 OpenH264（需要额外的静态库和 include 路径）。
> Win7 构建请用下面的 MinGW 方式。

### 本机：Zig + MinGW

`tools/build_local.ps1` 默认从 `D:\dsh\AITOSX\.deps` 取依赖（imgui/spdlog/asio/json/kcp），
可改 `-DepsRoot` / `-OutputRoot`：

```powershell
py -3 -m pip install ziglang cmake ninja
powershell -ExecutionPolicy Bypass -File .\tools\build_local.ps1
```

### Win7 32 位

- 目标：`x86-windows-gnu`
- 编码：静态链接 OpenH264（`-DRA_ENABLE_OPENH264`，加 OpenH264 头文件/静态库）
- 32 位 exe 构建后运行 `python tools/patch_win7_import.py <exe>`，
  把 `GetSystemTimePreciseAsFileTime` 改成 Win7 有的 `GetSystemTimeAsFileTime`
- 运行环境：Win7 SP1 + KB2999226（UCRT），同目录带 x86 `d3dcompiler_47.dll`
- TLS 需要 32 位 `libssl-3.dll` / `libcrypto-3.dll`；没有就只能在可信内网关闭 TLS

说明见 `docs/TEST_RESULTS.md` 第 16 节。

## 运行

```powershell
# 服务端（TLS 用开发证书，仅本机测试）
.\dist\XS Remote Server.exe --bind 0.0.0.0 --port 8443 `
  --tls-cert .\certs\server.crt --tls-key .\certs\server.key `
  --relay-port 8444 --threads 4

# 客户端
.\dist\XS Remote.exe
```

默认客户端配置：`127.0.0.1:8443`，TLS 关闭。公网在“设置 → 网络”里填域名/端口、
勾选 TLS、指定 CA 文件和证书主机名，保存后重启客户端。

### 端口

| 端口 | 用途 |
|---|---|
| TCP 8443 | TLS 信令入口 |
| TCP 8543 | 内部明文信令（仅 127.0.0.1） |
| UDP 8444 | 媒体中继 |
| UDP 41000–41050 | 客户端媒体端口范围 |
| 动态 TCP | 文件通道（对端登录时上报） |

### 运行数据

`%LOCALAPPDATA%\RemoteAssist\`：

```text
data/accounts.json     账号 + 会话日志
data/devices.json      设备列表
data/client_config.json 客户端配置（含 DPAPI 加密的记住密码）
logs/server.log
logs/client.log
```

## 协议速查

- 信令帧：10 B 头 `RAS1` + type + length，负载 JSON，上限 1 MiB。
- UDP 信封：4 B relayToken + 1 B kind（Video/Kcp/Nack/Probe/ProbeAck/Control）。
- 视频头：24 B（magic/version/flags/frameId/pktIndex/pktCount/quality/reserved/sendTs）。
- FEC：`flags.FEC`，`pktCount` 为数据包数，`reserved[0]` 为冗余包数，
  负载 4 B `maxLen` + XOR。
- 输入：16 B（type/flags/monitor/x/y/data），KCP conv = relayToken。
- 文件：17 B 头 `RAF1` + cmd + offset + len。
- 详细字段见 [docs/PROTOCOL.md](docs/PROTOCOL.md)。

## 测试

```powershell
# 信令冒烟
powershell -ExecutionPolicy Bypass -File .\tools\smoke_test.ps1 `
  -ServerExe .\dist\XS Remote Server.exe -Port 18443
```

结果记录：[docs/TEST_RESULTS.md](docs/TEST_RESULTS.md)。


### 无独显 / 没有 QSV 的机器

Win10 的 MF 软件 H.264 编码器 MFT 并不一定注册（本机实测
`CoCreateInstance(CLSID_CMSH264EncoderMFT)` 返回 `0x80040154`）。
这类机器必须在 exe 同目录放 OpenH264：

```text
XS Remote.exe
openh264-2.5.0-win64.dll   （32 位是 win32.dll）
```

判断方法：看 `%LOCALAPPDATA%\RemoteAssist\logs\client.log` 里的
`H.264 encoder: ...` 一行。如果出现
`no usable H.264 encoder (MF or OpenH264)`，就是 DLL 没放对。
CMake 构建会在 POST_BUILD 自动把 DLL 复制到 exe 旁边；
MinGW 构建脚本也会复制。

连上了但一直“等待远程画面”，按这个顺序查：

1. 被控端日志有没有 `H.264 encoder:`；没有就是编码器没起来；
2. 主控端会话栏的“丢包/码率”是否全 0；全 0 说明 UDP 没到，查防火墙
   （客户端 UDP 41000–41050、服务端 UDP 8444）；
3. 被控端日志有没有 `desktop duplication initialized` 或
   `GDI desktop capture initialized`；没有就是抓屏失败。

## 限制（必读）

1. **TLS 只保护 TCP 信令**；UDP 视频、KCP 输入、文件传输仍是明文。
   公网部署必须加 WireGuard/IPsec 等隧道，或补齐媒体 AEAD。
2. 文件传输是两端直接 TCP，双方都在 NAT 后通常不可达。
3. 硬件解码零拷贝未实现；当前是 MF 软件解码 + CPU NV12→BGRA 上传纹理。
4. FEC 只做每组 1 个 XOR 校验，关键帧约 25% 冗余、P 帧约 10%。
5. 会话只在同一账号的设备之间建立（服务端按用户名隔离设备）。
6. Win7：没有 32 位 OpenSSL 包时 TLS 不可用；GDI 抓屏对硬件 overlay 窗口可能黑块；
   1080p 软编在 i5-6500 上约 20 FPS，建议 720p30。
7. `dist/` 里是 2026-12-01 的旧构建（JPEG 链路），H.264 版本需重新构建。

## 相关文档

- [PROJECT_MAP.md](PROJECT_MAP.md) — 文件级地图、调用链、线程模型、扩展点
- [docs/PROTOCOL.md](docs/PROTOCOL.md) — 信令/媒体/文件/错误模型/安全
- [docs/TEST_RESULTS.md](docs/TEST_RESULTS.md) — 构建、协议、媒体、FEC、Win7 实测
- [deploy/README.md](deploy/README.md) — 公网部署、证书、防火墙、Windows 服务

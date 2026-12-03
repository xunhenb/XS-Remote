# XS Remote

Windows 10/11 x64 远程协助软件：

- **XS Remote.exe**：客户端，同一程序兼具主控端和被控端
- **XS Remote Server.exe**：服务端，负责账号、设备、会话、TLS 公网入口和 UDP 中继

![XS Remote 中文界面](docs/xs-remote-cn.png)

> **构建说明**：客户端与服务端 exe 都已在 2026-12-02 用源码重建（Zig + MinGW）。
> 客户端包含 H.264 视频链路和纯白 ImGui 界面；服务端是无窗口程序，
> 启动后打开 `http://127.0.0.1:8550/` 使用网页控制台（不再弹 cmd），
> 首次启动的访问令牌在 `%LOCALAPPDATA%\\RemoteAssist\\data\\admin_token.txt`。
> 直接双击 exe 会自动用浏览器打开控制台；重复双击只会重开页面，不会起第二个进程。

> **合规声明**：仅允许用于你本人已获得明确授权的设备。被控端首次接受远控必须由本机用户确认；被控端提供托盘图标、被控提示和 `Ctrl+Alt+Shift+Q` 一键断开。禁止用于未授权访问、隐蔽监控或任何违法用途。

## 功能

### 账号与设备

- 注册、登录、用户名/邮箱/昵称/密码校验
- 随机 Token、PBKDF2-HMAC-SHA256 加盐存储
- 客户端只发送 `SHA-256("RemoteAssist:v1:<用户名>:<密码>")`，不发送明文密码
- 记住密码使用 Windows DPAPI 加密
- 10 秒心跳、30 秒离线判定
- 设备列表、在线状态、内网/公网地址、UDP/文件端口
- `accounts.json` / `devices.json` 原子写盘
- 服务端管理命令：用户列表、禁用/启用、重置密码、删除、踢下线、会话日志

### 远程会话

- DXGI Desktop Duplication 采集
- Media Foundation 硬件 H.264 编码（NVENC / QSV / AMF，软件兜底）
- MF H.264 解码 + CPU NV12→BGRA；按需 IDR、丢帧自动请求关键帧
- UDP 分片、组帧超时、NACK 重传、去重
- 视频直连优先，同时发送服务端中继兜底
- 服务端 UDP 中继，不解析媒体
- KCP 输入通道，鼠标/键盘/滚轮注入
- 多显示器切换、画质 1-100、FPS 5/15/30/60/120
- 会话栏显示 FPS、码率、延迟、丢包、分辨率
- 被控确认弹窗 + 30 秒倒计时自动拒绝
- 托盘图标、关闭到托盘、`Ctrl+Alt+Shift+Q` 全局断开
- 剪贴板文本同步
- IP 白名单（`*`、`192.168.*`、CIDR）
- 被控端不在白名单时直接拒绝

### 文件传输

- 独立 TCP `RAF1` 通道
- 多文件和文件夹递归
- 64 KiB 分块、进度/速度显示
- `.part` 断点续传
- 路径穿越/NTFS ADS 校验
- 默认接收目录：`%USERPROFILE%\Downloads\RemoteAssist\<sessionId>\`

### 界面

- Dear ImGui + DirectX 11
- **全局简体中文**，加载 `msyh.ttc` 中文字体
- 无边框自绘标题栏：拖动、最小化到托盘、关闭
- 黑色/白色主题、强调色
- png/jpg 背景图
- 两 Pass 可分离高斯模糊 shader，半径 0-32
- 背景遮罩透明度
- 设置持久化到 `%LOCALAPPDATA%\RemoteAssist\...\client_config.json`
- 开机自启写入 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`

### 公网 TLS

- 服务端内置 TLS 反向代理：`0.0.0.0:8443` → `127.0.0.1:8543`
- 客户端内置本地 TLS 代理：`127.0.0.1:<ephemeral>` → 公网服务端
- TLS 1.2 最低，实测 TLS 1.3 / TLS_AES_256_GCM_SHA384
- 服务器证书 PEM + 私钥 PEM
- 客户端 CA 校验 + 主机名校验 + SNI
- 公网 UDP 中继固定端口 `8444`
- OpenSSL 3 以动态 DLL 方式加载，不要求重新链接

详细部署步骤见 [deploy/README.md](deploy/README.md)。

## 快速运行（本机）

```powershell
# 1. 服务端（自签证书仅用于本机测试）
.\dist\XS Remote Server.exe --bind 0.0.0.0 --port 8443 `
  --tls-cert .\certs\server.crt --tls-key .\certs\server.key `
  --relay-port 8444 --threads 4

# 2. 客户端
.\dist\XS Remote.exe
```

客户端默认配置为 `127.0.0.1:8443`、TLS 关闭。公网客户端在“设置 → 网络”中：

```text
服务器地址：你的公网域名或 IP
服务器端口：8443
启用 TLS 加密：勾选
CA 证书文件：cacert.pem 或服务端证书链
证书主机名：你的域名
跳过证书校验：不要勾选
```

保存后重启客户端生效。

## 正式构建：VS2022 + vcpkg

依赖基线：

```text
vcpkg builtin-baseline: ba33ef1a2fb3c6519e819cd767bb8fd1677f1323
```

| 包 | 版本 | 用途 |
|---|---|---|
| `imgui` | 1.93.0，dx11 + win32 binding | UI |
| `spdlog` | 1.17.0#1 | 日志 |
| `fmt` | 12.2.1 | 格式化 |
| `nlohmann-json` | 3.12.0#2 | JSON |
| `asio` | 1.38.2 + openssl feature | TCP |
| `openssl` | 3.6.5#2 | 预留/部署依赖 |
| `libjpeg-turbo` | 3.2.1#1 | 预留 JPEG 路径 |
| `kcp` | 2.1.1 | 输入通道 |
| `wil` | 1.0.260126.7 | RAII |

```powershell
git clone https://github.com/microsoft/vcpkg.git C:\dev\vcpkg
C:\dev\vcpkg\bootstrap-vcpkg.bat
$env:VCPKG_ROOT = "C:\dev\vcpkg"

Set-Location <XS Remote 根目录>
& "$env:VCPKG_ROOT\vcpkg.exe" install --triplet x64-windows

cmake --preset vs2022-x64
cmake --build --preset release
```

生成：

```text
build/vs2022-x64/XSRemote.sln
build/vs2022-x64/bin/Release/XS Remote.exe
build/vs2022-x64/bin/Release/XS Remote Server.exe
```

要求：VS2022 安装“使用 C++ 的桌面开发”工作负载（MSVC v143 + Windows SDK + CMake）。

## 本机便携构建（无 MSVC）

本机使用 Zig 0.17.1 + MinGW-w64 验证了同一套源码：

```powershell
py -3 -m pip install ziglang cmake ninja
powershell -ExecutionPolicy Bypass -File .\tools\build_local.ps1
```

生成：

```text
.build/local/XS Remote.exe
.build/local/XS Remote Server.exe
```

OpenSSL 3 运行库需要放在 exe 同目录：

```text
libssl-3-x64.dll
libcrypto-3-x64.dll
```

## 目录

```text
XS Remote/
├─ CMakeLists.txt / CMakePresets.json / vcpkg.json
├─ certs/                    开发自签证书（生产请替换）
├─ deploy/                   公网部署脚本与说明
├─ docs/PROTOCOL.md          协议
├─ docs/TEST_RESULTS.md      实际测试记录
├─ common/                   CNG、Config、协议、UDP、TLS 代理
├─ client/                   DXGI/WIC/KCP/输入/文件/UI
├─ server/                   账号、设备、会话、TLS 入口、UDP 中继
├─ tools/build_local.ps1
└─ dist/                     本机构建产物
```


## Windows 7 32 位兼容模式

检测到 Windows 7 时自动启用：

- 抓屏从 DXGI Desktop Duplication 切到 GDI BitBlt（含光标）
- 交换链从 flip-model 切到 DISCARD
- 编码从 MF H.264 切到内置 OpenH264 软件编码（Win7 没有 MF 编码器）
- 解码仍用系统 MF H.264 解码器

构建（MinGW/Zig）：

```bash
TARGET=x86-windows-gnu OUT=out-x86 bash 脚本/build_client.sh
```

Win7 机器需要 SP1 + KB2999226（Universal C Runtime）；x86 的
`d3dcompiler_47.dll` 随包附带。TLS 需要 32 位 `libssl-3.dll` /
`libcrypto-3.dll`，没有就只能在可信内网关闭 TLS 使用。

建议 Win7 上用 720p30；1080p 软编大约 20 FPS。

## 当前限制（必须阅读）

1. **TLS 只保护信令/登录 Channel。UDP 视频、KCP 输入、文件传输目前仍是明文。** 公网生产部署必须再加 WireGuard/IPsec 等加密隧道，或后续给媒体和文件加应用层 AEAD。
2. 文件传输是两端直接 TCP；双方都在 NAT 后时通常不可达，需要端口映射或 VPN。
3. FEC 只有协议位，尚未实现。
4. 视频已切到 H.264 硬编，带 AIMD 拥塞控制（丢包/RTT/降帧率）；没有 BBR 类模型，硬件编码器低码率有下限。
5. 采集整帧复制，未消费 DXGI 脏矩形；1080p30 实测约 30 FPS / 3–8 Mbps（H.264 CBR）。
6. 采集缩放尚未应用到编码前图像。
7. 服务端中继未做每会话带宽令牌桶。
8. MSVC v143 正式构建未在本机执行；已用 Zig/MinGW 完整构建并运行。
9. 数据目录仍使用 `%LOCALAPPDATA%\RemoteAssist`，以保证旧版本配置兼容。
10. 开发证书 `certs/server.key` 只用于本机测试，生产必须更换。

## 测试

```powershell
# 服务端协议
py -3 .buildtest\server_test.py

# TLS 握手 + Ping/Pong
py -3 .buildtest\tls_verify_test.py

# 文件传输
.\.build\test\file_test.exe

# 输入注入
.\.build\test\input_test.exe
```

详细结果见 [docs/TEST_RESULTS.md](docs/TEST_RESULTS.md)。

H.264 改造记录见 `docs/TEST_RESULTS.md` 第 14 节。

# XS Remote 项目地图

这份文档回答三个问题：**代码在哪、谁调谁、要改某件事该动哪几个文件**。
协议字段细节看 [docs/PROTOCOL.md](docs/PROTOCOL.md)，实测数据看 [docs/TEST_RESULTS.md](docs/TEST_RESULTS.md)。

## 1. 先看哪

建议顺序：

1. `common/include/ra/common/Protocol.h` + `MediaProtocol.h` — 所有线上格式
2. `server/src/ServerApp.cpp` — 账号/设备/会话状态机
3. `client/src/session/RemoteSession.cpp` — 媒体主循环
4. `client/src/codec/H264Codec.cpp` — MF 编解码
5. `client/src/ClientApp.cpp` — UI 与所有客户端状态的交汇点
6. `client/src/files/FileTransferService.cpp` — 文件通道

## 2. 目录与文件

### 2.1 common（静态库 `ra_common`）

| 文件 | 作用 | 关键符号 |
|---|---|---|
| `include/ra/common/Result.h` | 轻量 `Result<T>` / `Result<void>`，替代 `std::expected` | `failure()`、`value()`、`error()` |
| `include/ra/common/Protocol.h` + `src/Protocol.cpp` | 10 B 信令头、`SignalType` 1–19、帧编解码 | `encodeSignalFrame`、`decodeSignalHeader` |
| `include/ra/common/MediaProtocol.h` + `src/MediaProtocol.cpp` | 5 B UDP 信封、24 B 视频头、17 B 文件头、FEC 常量 | `kMaxVideoChunkBytes`、`encodeVideoHeader` |
| `include/ra/common/Models.h` | `DeviceInfo` / `UserInfo` / `PeerCandidate` 的 JSON 映射 | `to_json` / `from_json` |
| `include/ra/common/Config.h` + `src/Config.cpp` | `ClientConfig` 读写、DPAPI 记住密码、原子替换 | `loadClientConfig`、`saveClientConfig` |
| `include/ra/common/Crypto.h` + `src/Crypto.cpp` | CNG SHA-256/PBKDF2(120k)/随机数、DPAPI、base64/hex | `deriveClientAuthHash`、`dpapiProtect` |
| `include/ra/common/Logging.h` + `src/Logging.cpp` | spdlog 初始化/轮转 | `initializeLogging` |
| `include/ra/common/Paths.h` + `src/Paths.cpp` | `%LOCALAPPDATA%\RemoteAssist\{data,logs}` | `resolveAppPaths` |
| `include/ra/common/Platform.h` + `src/Platform.cpp` | `RtlGetVersion` 平台检测 | `isWindows7()`、`isWindows8OrGreater()` |
| `include/ra/common/Text.h` + `src/Text.cpp` | UTF-8 ↔ UTF-16 | `toUtf8`、`toWide` |
| `include/ra/common/UdpSocket.h` + `src/UdpSocket.cpp` | 阻塞 UDP + 4 MB 接收缓冲 | `openInRange`、`receive` |
| `include/ra/common/TlsProxy.h` + `src/TlsProxy.cpp` | 动态加载 OpenSSL 3 的 TLS 客户端/服务端字节泵 | `TlsClientProxy`、`TlsServerProxy` |
| `include/ra/common/ComPtr.h` | 兼容 MinGW 的 COM 智能指针 | `ComPtr<T>` |

### 2.2 client（`XS Remote.exe`）

#### 入口与 UI

| 文件 | 作用 |
|---|---|
| `src/main.cpp` | `WinMain`，运行时解析 `SetProcessDpiAwarenessContext`（Win7 回退） |
| `include/ra/client/ClientApp.h` + `src/ClientApp.cpp` | 应用主类：窗口、ImGui、登录/设备/会话/设置/文件窗口、托盘、热键、网络事件分发。约 2000 行，是客户端最大的耦合点 |
| `include/ra/client/Win32Window.h` + `src/Win32Window.cpp` | 无边框 Win32 窗口、消息循环、ImGui 消息钩子 |
| `include/ra/client/Dx11Context.h` + `src/Dx11Context.cpp` | D3D11 设备 + 交换链（Win8+ flip / Win7 DISCARD） |
| `src/ui/BackgroundRenderer.h` / `.cpp` | 背景图 + 两 Pass 高斯模糊（D3DCompile 运行时编译） |
| `src/ui/UiTheme.h` / `.cpp` | 颜色令牌、字体、ImGui 全局样式（深浅两套） |
| `src/ui/UiKit.h` / `.cpp` | 自绘控件、缓动动画、点击涟漪、矢量图标 |
| `src/ui/ClientScreens.cpp` | 六个页面的绘制：登录/设备/设置/请求/会话/文件；模态托管（`drawDialogLayer`） |
| `src/VideoTexture.h` / `.cpp` | BGRA 图像 → D3D11 动态纹理 + SRV |
| `src/input/InputCodec.h` / `.cpp` | 16 B 输入事件编解码 |
| `src/input/InputInjector.h` / `.cpp` | `SendInput` 绝对坐标注入、多显示器映射、扩展键 |

#### 网络与会话

| 文件 | 作用 |
|---|---|
| `include/ra/client/NetworkClient.h` + `src/NetworkClient.cpp` | 独立 asio 线程的 TCP 信令客户端；事件队列交给 UI 线程 |
| `src/session/RemoteSession.h` / `.cpp` | 媒体层：接收线程 + 采集线程；组帧/FEC/NACK/IDR/码率/帧率/统计 |
| `src/net/KcpChannel.h` / `.cpp` | KCP 封装，输出回调加 UDP 信封 |
| `src/net/CongestionControl.h` | AIMD 码率控制 + 丢包时降帧率 |

#### 采集与编解码

| 文件 | 作用 |
|---|---|
| `src/capture/DesktopDuplicator.h` / `.cpp` | 采集抽象：Win8+ DXGI Desktop Duplication；Win7 GDI BitBlt + 光标 |
| `src/codec/IVideoEncoder.h` | 编码器接口 + `EncodedVideoFrame{bytes,keyframe}` |
| `src/codec/H264Codec.h` / `.cpp` | MF H.264：硬件 MFT 枚举 → 软件 MFT；解码器 + BGRA↔NV12 |
| `src/codec/OpenH264Encoder.h` / `.cpp` | Cisco OpenH264 软编（Win7/无 MF 编码器时） |
| `src/codec/VideoEncoderFactory.h` / `.cpp` | 选择 MF 或 OpenH264；`RA_FORCE_OPENH264=1` 可强制 |
| `src/codec/JpegCodec.h` / `.cpp` | 只保留 `decodeImageFile`（背景图），JPEG 视频链路已移除 |

#### 文件

| 文件 | 作用 |
|---|---|
| `src/files/FileTransferService.h` / `.cpp` | 独立 TCP `RAF1` 通道、发送/接收线程、`.part` 续传、路径清洗 |

### 2.3 server（`XS Remote Server.exe`）

| 文件 | 作用 |
|---|---|
| `src/main.cpp` | `WinMain`（无控制台窗口）、命令行解析、日志、TLS 代理、网页控制台启动、`ServerApp::run` |
| `src/ServerApp.cpp` | 核心：accept、登录/注册/设备/会话/Control/Disconnect、心跳清扫、管理员控制台、devices.json |
| `src/Connection.cpp` | 单连接：10 B 头读取、1 MiB 上限、strand 串行化读写 |
| `src/AccountStore.cpp` | `accounts.json` + `.lock`、PBKDF2 校验、会话日志（上限 2 万条） |
| `src/RelayServer.cpp` | UDP 中继：按 relayToken 学两端端点，转发完整数据报 |
| `src/ServerOptions.cpp` | `--bind/--port/--internal-port/--relay-port/--tls-cert/--tls-key/--threads/--admin-bind/--admin-port/--admin-token/--console` |
| `src/AdminHttpServer.cpp` | 内置 HTTP 控制台：`GET /`、`/api/status`、`/api/command`、`/api/logs`、`POST /api/shutdown`、`/healthz`；令牌校验 + 失败限流 + 安全响应头 |
| `include/ra/server/AdminConsoleHtml.h` | 控制台页面（单文件 HTML/CSS/JS，编译进 exe） |

### 2.4 tools / deploy / docs

| 路径 | 作用 |
|---|---|
| `tools/build_local.ps1` | Zig + MinGW 本地构建（依赖路径可传参；默认未启用 OpenH264） |
| `tools/smoke_test.ps1` | 起服务端 + 原始 TCP Ping/Pong 冒烟 |
| `tools/patch_win7_import.py` | 32 位 exe 导入名补丁（Win8+ 时间 API → Win7） |
| `deploy/gen-dev-cert.ps1` | 自签开发证书 |
| `deploy/open-firewall.ps1` | 放行 TCP 8443 / UDP 8444 |
| `deploy/start-server.ps1` | 带证书启动服务端 |
| `docs/PROTOCOL.md` | 协议全文（含 H.264/FEC/拥塞控制） |
| `docs/TEST_RESULTS.md` | 实测记录（第 14–16 节是 2026-12-02 的改造） |
| `certs/` | 开发自签证书，生产必须替换 |

## 3. 调用链

### 3.1 启动与登录

```text
WinMain
 └─ ClientApp::run
     ├─ resolveAppPaths / loadClientConfig
     ├─ Win32Window::create / Dx11Context::initialize
     ├─ ImGui 初始化 + 字体 + 主题
     ├─ UdpSocket::openInRange(41000..41050)
     ├─ FileTransferService::start（动态 TCP 端口）
     ├─ TlsClientProxy::start（可选）
     ├─ NetworkClient::connectTo(127.0.0.1:<tls 本地端口> 或服务器地址)
     └─ ClientApp::mainLoop
         ├─ pumpMessages
         ├─ processNetworkEvents → onNetworkEvent
         ├─ drawUi → drawLoginScreen / drawDeviceScreen / drawSessionOverlay
         └─ ImGui render → Present
```

登录：`submitLogin` → `NetworkClient::send(Login)` → 服务端 `handleLogin` → `AccountStore::authenticate`
→ `LoginResp{token,user,devices,relayPort}`。

### 3.2 建立会话

```text
主控：ConnectReq{targetDeviceId,forceRelay}
服务端：handleConnectReq
  ├─ 查同账号设备在线状态
  ├─ 分配 sessionId + relayToken
  ├─ 给主控回 ConnectResp{state:"ringing"}
  └─ 给被控转发 ConnectReq{sessionId,from,candidates,relay}
被控：弹窗（30 s）→ ConnectResp{accepted}
服务端：handleConnectResp
  ├─ 接受：标记 active，向双方发 ConnectResp{accepted:true,role,peer,relay}
  └─ 拒绝/超时：清理 session、removeToken
双方：startSession → RemoteSession::start
```

### 3.3 视频（被控 → 主控）

```text
captureLoop（被控）
  ├─ DesktopDuplicator::capture（DXGI 或 GDI）
  ├─ H264Encoder::encode（MF/OpenH264）→ AU + keyframe
  ├─ sendVideoFrame
  │   ├─ 1100 B 切片
  │   ├─ 写 24 B 头（frameId/pktIndex/pktCount/quality/reserved）
  │   ├─ XOR FEC 冗余包（关键帧 P≈N/4，P 帧 P≈N/10）
  │   └─ sendEnvelope(Video)（直连 + 中继双发）
  └─ 按 fps/fpsScale 节流

receiveLoop（主控）
  ├─ UdpSocket::receive
  ├─ handleDatagram → handleVideo
  │   ├─ 按 frameId 组帧；FEC 包进 parity 数组
  │   ├─ recoverAssembly：每组缺 1 包时 XOR 还原
  │   └─ 收齐 → deliverFrame
  ├─ serviceAssemblies：60 ms 超时、NACK（10 ms/轮，最多 3 轮，双份）
  ├─ requestKeyframe：Control{1}（双份，150 ms 重试）
  └─ deliverFrame
      ├─ 等 IDR 期间丢 P 帧
      ├─ H264Decoder::decode → NV12→BGRA
      ├─ 按 Control{2} 的尺寸裁掉 16 对齐填充
      └─ 更新 latestFrame + 统计
```

### 3.4 输入（主控 → 被控）

```text
ImGui 会话视图捕获鼠标/键盘
  └─ RemoteSession::sendInput → InputEvent(16 B) → KcpChannel::send
      └─ sendEnvelope(Kcp) → 中继
被控 receiveLoop → drainKcpMessages
  ├─ MonitorSelect → 切换采集/注入显示器
  ├─ VideoConfig → 改 quality/fps
  └─ 其他 → InputInjector::apply → SendInput
```

### 3.5 文件

```text
发送端：FileTransferService::sendPaths
  ├─ 展开目录、统计大小
  ├─ 连接对端 filePort（TCP）
  ├─ HELLO{sessionId,token} ↔ ok
  ├─ 每文件 META{path,size} ↔ ACK{已落盘偏移}
  ├─ DATA 64 KiB 块
  └─ FIN → 接收端 .part 改名

接收端：listenLoop → handleIncoming
  ├─ 校验 sessionId/token
  ├─ sanitizeRelativePath（拒 .. / 绝对路径 / NTFS ADS）
  ├─ 写 <name>.part，按 1 MiB 回 ACK
  └─ FIN 时 MoveFileEx 替换
```

### 3.6 拥塞控制与恢复

```text
主控每 200 ms：ReceiverReport{loss‰, rtt} → KCP → 被控
被控 CongestionControl::onReport
  ├─ 丢包 ≥8% 或 RTT 高 → 码率 ×0.7
  ├─ ≥3% → ×0.85；≥0.8% → ×0.95
  ├─ 干净 → ×1.15（连续 3 次 ×1.3）
  └─ 码率压到上限 1/3 或 1/5 仍丢包 → 帧率 66% / 50%
被控 captureLoop 把 targetBitrate 下发给编码器
  └─ 变化 >25% 时重建编码器（硬件 MFT 不认运行中 MeanBitRate）
```

## 4. 线程模型

### 客户端

| 线程 | 归属 | 说明 |
|---|---|---|
| UI 线程 | `ClientApp::mainLoop` | ImGui、D3D、会话对象生命周期；不直接碰 socket |
| 网络线程 | `NetworkClient` | asio `io_context`；事件入队给 UI |
| 媒体接收线程 | `RemoteSession::receiveLoop` | UDP 收包、组帧、解码、KCP、FEC、统计 |
| 采集线程 | `RemoteSession::captureLoop` | 抓屏、编码、发送 |
| 文件监听/发送线程 | `FileTransferService` | 阻塞 socket |
| TLS 代理线程 | `TlsClientProxy` | 每个本地连接一个线程，单线程 select 泵 |

共享状态与锁：

- `ClientApp::m_eventMutex`：网络事件队列
- `RemoteSession::m_frameMutex`：最新解码帧
- `RemoteSession::m_statsMutex`：统计
- `RemoteSession::m_assemblyMutex`：组帧 + 发送缓存
- `RemoteSession::m_statusMutex`：状态文本

### 服务端

- `io_context` + N 个 worker 线程（`--threads`）。
- 每个 `Connection` 的读写都 post 到自己的 `strand`，写队列串行。
- `m_stateMutex` 保护 `m_authByConnection` / `m_connectionsByDevice` / `m_devices` / `m_sessions`。
- `m_persistMutex` 串行化 `saveDevices`。
- `AccountStore` 内部 `m_mutex` + 跨进程 `.lock`。
- 管理员控制台：200 ms 轮询 `_kbhit()` 的 timer，仅前台控制台有效。

## 5. 改东西去哪

| 想做的事 | 动这里 |
|---|---|
| 换编码器 / 加 H.265 | `IVideoEncoder` + `VideoEncoderFactory` + `H264Codec.cpp` |
| 换抓屏方式（WGC/镜像驱动） | `DesktopDuplicator.h/.cpp`，保持 `capture()` 接口 |
| 调拥塞控制 | `net/CongestionControl.h`；发送侧在 `RemoteSession` 的 report/NACK 分支 |
| 调 FEC 冗余率 | `sendVideoFrame` 的 `parityCount`；接收 `recoverAssembly` |
| 加信令消息 | `SignalType`、`ServerApp::handleFrame`、`ClientApp::onNetworkEvent`、`docs/PROTOCOL.md` |
| 改会话 UI | `client/src/ui/ClientScreens.cpp`（`drawSessionOverlay` / `drawDeviceScreen`） |
| 改配色 / 字号 / 圆角 | `client/src/ui/UiTheme.cpp`（颜色令牌与样式） |
| 加控件或动效 | `client/src/ui/UiKit.h`（新控件 + 涟漪/缓动） |
| 改账号策略 | `AccountStore`（校验、PBKDF2）+ `ServerApp::handleRegister` |
| 加管理命令 | `ServerApp::executeAdminCommand`（返回文本，控制台与网页共用） |
| 改控制台页面 | `server/include/ra/server/AdminConsoleHtml.h` |
| 改状态字段 | `ServerApp::adminSnapshot()` |
| 加配置项 | `ClientConfig`、`Config.cpp` 读写、设置窗口 |
| Win7 兼容 | `Platform`、`DesktopDuplicator`、`Dx11Context`、`main.cpp`、`OpenH264Encoder` |

## 6. 关键常量

| 常量 | 值 | 位置 |
|---|---:|---|
| 信令头 | 10 B | `Protocol.h` |
| 信令负载上限 | 1 MiB | `Protocol.h` |
| UDP 信封 | 5 B | `MediaProtocol.h` |
| 视频头 | 24 B | `MediaProtocol.h` |
| 单包上限 | 1200 B | `MediaProtocol.h` |
| 视频分片 | 1100 B | `kMaxVideoChunkBytes` |
| 文件头 | 17 B | `MediaProtocol.h` |
| 文件块 | 64 KiB | `FileTransferService.cpp` |
| 心跳 | 10 s / 30 s 离线 | `ClientApp.cpp` / `ServerApp.cpp` |
| 会话 ringing 超时 | 30 s | `ServerApp.cpp` |
| 组帧超时 | 60 ms | `RemoteSession.cpp` |
| NACK | 10 ms/轮，最多 3 轮 | `RemoteSession.cpp` |
| IDR 重试 | 150 ms，最多 20 次 | `RemoteSession.cpp` |
| 拥塞上报 | 200 ms | `RemoteSession.cpp` |
| 编码器重建 | >25%，间隔 ≥700 ms | `H264Codec.cpp` |

## 7. 已知耦合与坑

- `ClientApp.cpp` 和 `ServerApp.cpp` 都是“上帝对象”：UI/网络/会话/文件/设置混在一起，
  改一块要读很久。拆分是后续重构的主要工作。
- 客户端 `inputString` 每帧新建 512 B 缓冲再交给 ImGui，IME/光标位置不完美；
  长字符串会被截断。
- `RemoteSession::copyLatestFrame` 每次拷贝整帧 BGRA（1080p 8 MB），
  UI 线程有可见开销；零拷贝解码能同时解决这个和 CPU 转换。
- 窗口尺寸/显示器切换会重建编码器（尺寸变化），产生一次 IDR。
- 服务端只允许同账号设备互控；跨账号协助需要改设备索引和会话授权。
- `dist/` 与源码可能不同步：发布前必须重新构建并更新 `docs/TEST_RESULTS.md`。

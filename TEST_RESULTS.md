# 本机构建与测试结果

日期：2026-11-30  
主机：Windows 10.0.26100 x64，无 VS2022/MSVC 工具链  
验证编译器：Zig 0.17.1（clang + libc++，target `x86_64-windows-gnu`）  
产物：`dist/XS Remote.exe`、`dist/XS Remote Server.exe`

## 1. 构建

```powershell
py -3 -m pip install ziglang cmake ninja
powershell -ExecutionPolicy Bypass -File .\tools\build_local.ps1
```

结果：

| 产物 | 大小 |
|---|---:|
| XS Remote.exe | 2,814,976 B |
| XS Remote Server.exe | 1,997,824 B |

Client 启动 3 秒后仍在运行、窗口标题 `XS Remote`、`Responding=True`。

## 2. 信令 / 账号 / 设备 / 会话

使用 Python 原始 TCP 客户端执行：

- Register `alice`
- 设备 A / B 登录
- DeviceList / DeviceUpdate
- Controller B → Controlled A 发起 ConnectReq
- Controlled 接受 ConnectResp
- 双向 Control（剪贴板）转发
- Disconnect
- Heartbeat / Ping-Pong
- 重登后离线设备列表

结果：`PASS`。

服务端 `accounts.json` 检查：

- 有 `pwdSalt` / `pwdHash`
- 不含 `password123` 明文

## 3. 远程视频

两台 Client 通过服务端 UDP 中继建立会话，实测：

```text
FPS 30
Bitrate 36.92 Mbps
Latency 11.7 ms
Loss 0.0%
Resolution 1920x1080
```

链路：DXGI 采集 → WIC JPEG → 24 B 视频头 → 5 B 传输信封 → UDP 分片 →
服务端中继 → 接收端组帧/解码 → D3D11 纹理 → ImGui。

## 4. 背景图 / 高斯模糊

- 加载 1280x720 PNG
- GPU 两 Pass 可分离高斯模糊，radius=16
- 实测背景出现明显模糊
- 设置持久化到 `client_config.json`

## 5. 文件传输

独立程序直接实例化两个 `FileTransferService`：

- 5 MiB 文件
- 源/目标大小一致：`5242880`
- 接收路径：`%USERPROFILE%\Downloads\XS Remote\test-session\file_payload.bin`
- 进度结束状态 `active=0`
- 支持 `.part` 断点续传

结果：`PASS`。

## 6. 全局断开快捷键

会话进行中注入 `Ctrl+Alt+Shift+Q`：

```text
session ... ended: peer_request
```

结果：`PASS`。

## 7. 无边框自绘标题栏

- `WS_POPUP + WS_THICKFRAME`，移除系统标题栏
- 自绘标题栏：拖动区、最小化、关闭
- 设备页/登录页/会话页统一下移 34 px，标题栏置顶
- 实测窗口内容从 1920×1080 正常布局，无原生标题栏
- 最小化按钮：点击后窗口隐藏（`IsWindowVisible=False`），托盘恢复后可见
- 关闭按钮：`closeToTray=false` 时点击后进程正常退出

## 8. IP 白名单

受控端 A 配置 `allowedIps=10.0.0.1`，主控端 B（源 IP `192.168.0.104`）发起请求：

```text
server: session ... ringing: Laptop-B -> Desktop-A
server: session ... denied
```

结果：`PASS`，白名单不匹配直接拒绝。

## 9. 开机自启

设置 `autoStart=true` 启动后检查：

```text
HKCU\Software\Microsoft\Windows\CurrentVersion\Run
XS Remote = "D:\...\Client.exe" --autostart
```

改回 `false` 后再次启动，值被删除。结果：`PASS`。

## 10. 输入注入

独立 `InputInjector` 测试：16 字节 `MouseMove(32768,32768)` 编码/解码后注入，
DPI 感知进程光标实测 `959,539`（1920×1080 中心）。结果：`PASS`。

会话内实测：主控端移动鼠标后，受控端光标跟随移动（`1500,800` 点击映射到受控端
`1530,717`，受画面缩放/取整影响）。结果：`PASS`。

## 11. 未覆盖或未完成

- MSVC v143 + vcpkg 正式构建未在本机执行
- TLS 1.3、媒体 AEAD、FEC、H.264 硬编
- 公网 NAT 文件中继
- 从 UI 自动化验证文件选择对话框（底层服务已测试）
- 真实公网延迟、抖动、丢包测试
- 长时间稳定性/内存泄漏测试


## 12. TLS 1.3 公网入口

服务端命令：

```powershell
.\dist\XS Remote Server.exe --bind 0.0.0.0 --port 8443 --relay-port 8444 \
  --tls-cert .\certs\server.crt --tls-key .\certs\server.key --threads 2
```

服务端日志：

```text
UDP relay listening on 0.0.0.0:8444
signaling server listening on 127.0.0.1:8543
TLS 公网入口 0.0.0.0:8443 -> 127.0.0.1:8543
```

Python CA 校验 + Ping/Pong：

```text
tls TLSv1.3 TLS_AES_256_GCM_SHA384
resp 0x52415331 18 {"nonce":"tls-verified", ...}
PASS
```

通过局域网地址 `192.168.0.104:8443` 做公网入口回环测试也通过（TLS 1.3）。

两客户端通过 TLS 登录：

```text
user 'alice' device 'Desktop-A' logged in ...
user 'alice' device 'Laptop-B' logged in ...
session ... ringing: Laptop-B -> Desktop-A
session ... active: Laptop-B -> Desktop-A
relay token ... learned endpoint A/B
```

会话实测：27 FPS / 26.09 Mbps / 延迟 8.7 ms / 丢包 0.0% / 1920x1080。

中文界面和 `msyh.ttc` 字体加载日志：

```text
UI font: C:\Windows\Fonts\msyh.ttc
```

## 13. 仍需完成

- UDP 视频/KCP 输入/文件通道的应用层 AEAD
- 公网 NAT 文件传输中继
- FEC、H.264 硬编、DXGI 脏矩形
- MSVC v143 正式构建实际执行

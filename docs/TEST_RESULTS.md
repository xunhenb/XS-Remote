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

## 14. H.264 硬件编码（2026-12-02）

视频链路从 WIC-JPEG 改为 Media Foundation H.264，代码在
`client/src/codec/H264Codec.cpp`。本机 GPU：AMD Radeon RX 6600，枚举到
`AMDh264Encoder` 硬件 MFT。

编码/解码往返（1280x720@30，CBR 4 Mbps，40 帧合成画面）：

```text
encoder = MF-HW AMDh264Encoder
encoded 40 AUs in 207.5 ms (5.19 ms/frame), 651 KB, 4002 kbps, keyframes=2
decoder = MF Microsoft H264 Video Decoder MFT
decoded 39 frames in 225.9 ms (5.65 ms/frame)
PSNR 34.38 dB
首帧 NAL: 9(AUD) 7(SPS) 8(PPS) 5(IDR) 12(filler)
```

双会话端到端（本机回环，DXGI 实采 1920x1080，控制端/被控端各一个
`RemoteSession`）：

```text
frames=40 fps=30.9 mbps=4.07 latency=7.4ms loss=0.0% 1920x1080 keyframes=4
```

关键帧请求：手动向被控端发 3 次 `Control{1}`，控制端共收到 4 个 IDR，
丢帧恢复链路可用。

已知差异：编码器把高度对齐到 16（1080→1088），被控端通过 `Control{2}`
上报真实尺寸，控制端解码后裁回 1080。尚未实现自适应码率、硬件解码和 4:4:4。

## 15. 拥塞控制与丢包恢复（2026-12-02）

测试方法：控制端/被控端各接一个 UDP 代理，双向按 10% 随机丢包；
前 3 s 无丢包，第 3–7 s 开丢包，第 7 s 后恢复。

```text
t= 2s  fps=29.8  mbps=4.54  target=6552 kbps  loss=0    rtt=0 ms
t= 3s  fps=30.9  mbps=4.93  target=965  kbps  loss=142  rtt=0 ms   <- 10% 丢包
t= 5s  fps=3.9   mbps=0.72  target=300  kbps  loss=324  rtt=0 ms
t= 7s  fps=0.0   mbps=0.00  target=2139 kbps  loss=0    rtt=0 ms   <- 丢包关闭
t= 8s  fps=11.9  mbps=0.74  target=6552 kbps  loss=0    rtt=0 ms
t=10s  fps=30.9  mbps=8.17  target=6552 kbps  loss=0    rtt=0 ms
```

- 丢包出现后 1 s 内码率从 6552 kbps 降到 965 kbps，随后压到 300 kbps 下限；
- 丢包期间帧率自动降到 50%，恢复后 3 s 内回到 30 FPS；
- 链路恢复后 1 s 内码率回到上限（连续干净上报的快速爬升）。

码率重建验证（720p，40 帧）：

```text
before: 20 frames avg 21768 bytes -> 5225 kbps
after:  20 frames avg 10171 bytes -> 2441 kbps   (setBitrate 800 + 重建)
```

AMD 编码器对极低码率有下限（目标 800 kbps 实测约 2.4 Mbps），
因此低码率段用降帧率兜底；这是硬件行为，不是控制环失效。

## 16. Win7 兼容模式与 FEC（2026-12-02）

### 16.1 Win7 兼容

- 平台检测：`RtlGetVersion`，`common/src/Platform.cpp`。
- 抓屏：Win7 自动走 GDI `BitBlt` + 光标合成；Win8+ 仍用 DXGI。
  本机用 `RA_FORCE_GDI=1` 强制走 GDI 实测：1920x1080 采集正常。
- 渲染：Win8+ 失败或 Win7 时退回 `IDXGIFactory::CreateSwapChain` + `DISCARD`。
- 编码：Win7 无 MF H.264 编码器，改用静态链接的 OpenH264。
  720p 实测 8.93 ms/帧、2010 kbps、解码 PSNR 33.2 dB。
  `RA_FORCE_GDI=1 RA_FORCE_OPENH264=1` 的 1080p 会话：30.4 FPS / 8.7 ms。
- 32 位构建：`zig c++ -target x86-windows-gnu`，产物 3.69 MB。
- 导入表审计：无 Win8+ 符号；`GetSystemTimePreciseAsFileTime` 已改写为
  `GetSystemTimeAsFileTime`（PE 导入名补丁，`脚本/patch_win7_import.py`）。
- 未在真实 Win7 上跑过（无 VM）；已用 WOW64 + 强制 GDI/OpenH264 验证代码路径。

### 16.2 FEC

双向 10% 随机丢包、1080p、H.264：

```text
无 FEC：丢包期间 fps 4–5，IDR 恢复 17 次
有 FEC：丢包期间 fps 23.6，IDR 恢复 8 次，本地异或恢复 83 个包
```

FEC 把大部分单包丢失变成 0 RTT 本地恢复，明显减少 IDR 风暴。

### 16.3 未完成

- 硬件解码零拷贝：Win7 没有 `IMFDXGIDeviceManager`（Win8+），
  需要单独走 DXVA2；Win10 路径也还没接，留作下一轮。

# XS Remote 通信协议（v0.2 实现版）

> 状态：账号、设备、会话、UDP H.264 视频/KCP 输入、UDP 中继、TCP 文件通道和 TLS 信令入口已实现。视频为 Media Foundation 硬件 H.264（软件兜底），媒体/文件的应用层 AEAD 尚未实现，见第 7 节。
>
> 字节序：除特别注明外，所有整数均为**网络字节序（大端）**。文本均为 UTF-8。

## 1. 连接与端口

| 通道 | 传输 | 默认端口 | 说明 |
|---|---|---:|---|
| 信令 | TCP + TLS 1.3（阶段 2 起） | 8443 | 登录、设备列表、会话协商、心跳 |
| 视频 | UDP | 动态 | 优先 P2P；失败走服务端中继 |
| 输入/控制 | UDP + KCP | 与视频同一五元组 | 用 flags 与控制子类型区分 |
| 文件 | TCP（直连，明文） | 对端动态端口 | 独立文件通道，分块 + 断点续传 |
| 中继 | UDP | 服务端分配 | 纯字节转发，不解码 |

TLS 模式：服务端在 `0.0.0.0:8443` 终止 TLS，再转发到 `127.0.0.1:8543` 的明文信令服务；客户端在 `127.0.0.1` 起本地 TLS 代理。TLS 初始化失败时客户端不得回退到明文。

## 2. TCP 信令帧

### 2.1 定长头（10 字节）

| 偏移 | 长度 | 字段 | 说明 |
|---:|---:|---|---|
| 0 | 4 | `magic` | 固定 `0x52415331`，ASCII `RAS1` |
| 4 | 2 | `type` | `SignalType` |
| 6 | 4 | `length` | JSON 负载字节数，`0 .. 1 MiB` |

头后紧跟 `length` 字节负载。阶段 1/2 的负载为 JSON 对象；后续可对 `ConnectReq` 等消息使用二进制负载，但 `length` 语义不变。

接收端约束：

- 单帧负载超过 1 MiB 立即断开；
- 收到未知 `type` 返回 `Error(code="unsupported_type")`；
- 一个连接同一时刻只允许一个 outstanding read；
- 写方向使用队列串行化，禁止两个协程/线程同时写同一 socket。

### 2.2 消息类型

| 值 | 名称 | 方向 | 阶段 |
|---:|---|---|---:|
| 1 | `Hello` | C→S / S→C | 2 |
| 2 | `Register` | C→S | 2 |
| 3 | `RegisterResp` | S→C | 2 |
| 4 | `Login` | C→S | 2 |
| 5 | `LoginResp` | S→C | 2 |
| 6 | `Heartbeat` | C→S | 2 |
| 7 | `HeartbeatResp` | S→C | 2 |
| 8 | `DeviceList` | S→C | 3 |
| 9 | `DeviceUpdate` | S→C | 3 |
| 10 | `ConnectReq` | C→S | 4/6 |
| 11 | `ConnectResp` | S→C | 4/6 |
| 12 | `IceCandidate` | 双向 | 6 |
| 13 | `RelayAssign` | S→C | 6 |
| 14 | `Disconnect` | 双向 | 4 |
| 15 | `AccountUpdate` | C→S | 2 |
| 16 | `Error` | S→C | 1 |
| 17 | `Ping` | C→S | 1 |
| 18 | `Pong` | S→C | 1 |
| 19 | `Control` | 双向（经服务端转发） | 5 |

### 2.3 通用 JSON 信封

请求/响应建议统一携带：

```json
{
  "requestId": "c8f0d0e2-6a0c-4d1e-9d8b-3f31f0a1b2c3",
  "code": 0,
  "message": "ok"
}
```

- `requestId`：客户端生成，响应原样带回；没有请求语义的消息可省略。
- `code`：0 表示成功；非 0 为错误码。
- 当前实现不发明文密码：客户端发送 `authHash = SHA-256("RemoteAssist:v1:<username>:<password>")`，服务端再 PBKDF2 加盐存储。**TLS 信令已实现；媒体/文件仍为明文，见第 7 节。**

### 2.4 阶段 1：Ping / Pong

`Ping` 负载（可为空）：

```json
{"nonce":"stage1-smoke"}
```

`Pong` 负载：

```json
{"serverTimeMs":1760000000000,"nonce":"stage1-smoke"}
```

服务端对无法解析的 Ping 负载仍返回 Pong（不带 `nonce`），便于最低成本连通性检查。阶段 1 的其他类型返回：

```json
{"code":"not_implemented","message":"Login is not implemented in stage 1"}
```

### 2.5 账号与设备（阶段 2/3 约定）

注册：

```json
{"username":"alice","password":"********","email":"a@b.com"}
```

登录：

```json
{
  "username":"alice",
  "password":"********",
  "device":{
    "deviceId":"stable-machine-guid",
    "name":"DESKTOP-ALICE",
    "os":"Windows 11 23H2",
    "udpPort":41000,
    "lanIps":["192.168.1.23"],
    "capabilities":{"video":"mjpeg","input":"kcp","files":true}
  }
}
```

登录成功：

```json
{
  "token":"base64url(32 random bytes)",
  "expiresIn":86400,
  "user":{"id":"uuid","username":"alice","nickname":"Alice","email":"a@b.com"},
  "devices":[]
}
```

- 服务端只保存 token 的 SHA-256 摘要；客户端只把 token 放内存，退出即丢弃。
- 心跳每 10 s 一次，服务端 30 s 未收到心跳判定离线。
- 同一账号的设备由服务端通过 `DeviceList` / `DeviceUpdate` 广播。

### 2.6 会话协商（阶段 4/6 约定）

`ConnectReq`：

```json
{
  "targetDeviceId":"uuid",
  "wantFileTransfer":false,
  "forceRelay":false
}
```

`ConnectResp`：

```json
{
  "sessionId":"uuid",
  "accepted":true,
  "role":"controller",
  "peer":{"deviceId":"uuid","name":"DESKTOP-BOB"},
  "candidates":[
    {"candidateId":"c1","kind":"host","ip":"192.168.1.44","port":41000,"priority":100},
    {"candidateId":"c2","kind":"srflx","ip":"203.0.113.10","port":51234,"priority":80}
  ],
  "relay":{"ip":"203.0.113.5","port":3478,"token":"one-time-token","bandwidthKbps":8000}
}
```

打洞流程：

1. 服务端把双方候选地址列表互相下发；
2. 双方从自己的 UDP 监听端口向对方所有候选发送 STUN 风格探测包，每 250 ms 一次；
3. 3 s 内未建立双向可达即回退中继；
4. 中继节点只按会话 token 转发字节，不做解码；
5. `ForceRelay=true` 时跳过打洞，直接使用 `RelayAssign`。

## 3. UDP 视频通道

### 3.0 传输信封（当前实现）

每条 UDP 数据报在业务负载前加 5 字节：

| 偏移 | 长度 | 字段 |
|---:|---:|---|
| 0 | 4 | `relayToken`（会话随机 32-bit，网络序） |
| 4 | 1 | `kind`：1=Video, 2=Kcp, 3=Nack, 4=Probe, 5=ProbeAck |

服务端中继按 `relayToken` 学习两端 UDP 端点并转发**完整数据报**；直连端点使用同一 token 校验。视频负载紧随 5 字节信封。

### 3.1 24 字节分片头

| 偏移 | 长度 | 字段 | 说明 |
|---:|---:|---|---|
| 0 | 2 | `magic` | `0x5241`，ASCII `RA` |
| 2 | 1 | `version` | 1 |
| 3 | 1 | `flags` | 见下表 |
| 4 | 4 | `frameId` | 单调递增，回绕后继续使用 |
| 8 | 2 | `pktIndex` | 0 起始 |
| 10 | 2 | `pktCount` | 整帧分片数，> 0 |
| 12 | 1 | `quality` | 产生该帧时的 JPEG 质量 1-100 |
| 13 | 3 | `reserved` | 置 0 |
| 16 | 8 | `sendTsUs` | 发送端单调时钟微秒，仅用于延迟统计 |

flags：

| bit | 名称 | 说明 |
|---:|---|---|
| 0 | `KEYFRAME` | 关键帧/首帧 |
| 1 | `FEC` | 该分片属于 FEC 组 |
| 2 | `CONTROL` | 负载是控制子协议（NACK/KCP） |
| 3 | `RETRANSMIT` | 重传包 |
| 4 | `LAST_FRAGMENT` | 整帧最后一片 |
| 5-7 | `reserved` | 置 0 |

- 单个 UDP 负载（含 24 B 头）≤ 1200 B，数据 ≤ 1176 B，避免 IP 分片。
- 接收端按 `frameId` 组帧；100 ms 未收齐则丢弃整帧，避免队头阻塞。
- 抖动缓冲可配 0-3 帧，默认 1 帧；以 `sendTsUs` 做单调排序。
- 关键帧和首包允许 NACK，最多重传 2 次；重传包置 `RETRANSMIT`。

### 3.2 控制子协议

实际实现使用传输信封 `kind` 区分控制流量，而不是视频 flags：

| kind | 用途 | 5 字节信封后的负载 |
|---:|---|---|
| 2 | KCP | 一个完整 KCP 段 |
| 3 | NACK | 4 B `frameId` + N 个 2 B 丢失索引 |
| 4 | Probe | 空（用于中继学习端点/保活） |
| 5 | ProbeAck | 空 |
| 6 | Control | 1 B 子类型：`1` = 请求 IDR（关键帧） |

NACK 最多 2 轮，接收端每 20 ms 检查缺失分片；发送端缓存最近 4 帧用于重传。

### 3.3 KCP 输入事件

- 与视频共享同一 UDP 五元组，但 KCP 只走服务端中继，避免两条路径造成 conv 重复。
- KCP `conv` 使用会话 `relayToken`。
- MTU 1200。
- 单个输入事件 16 字节：

```
u8  eventType   // 1 MouseMove, 2 MouseButton, 3 Wheel, 4 Key, 5 MonitorSelect, 6 VideoConfig
u8  flags       // bit0 down/up
u16 monitorId
i32 x           // 归一化 0..65535
i32 y
i32 data        // button mask / wheel delta / virtual key / monitor index
```

- `VideoConfig` 用 `x=quality, y=fps`，主控端实时调节时发送。
- KCP 提供可靠有序、低延迟；视频通道本身不重传整帧，只对缺片发 NACK。

### 3.4 H.264 视频编码

- 每个 `frameId` 对应**一个 H.264 访问单元（Annex-B）**，SPS/PPS 在首个 IDR 前内联；
  不再是一帧一张 JPEG。
- `flags.KEYFRAME` 现在有真实含义：置位表示该帧是 IDR，接收端从这里重新对齐。
- 接收端发现丢帧（组帧超时、`frameId` 不连续）或解码失败时，向对端发
  `kind=Control`、负载 `1` 的 IDR 请求；发送端把下一帧强制编码成 IDR。
  在 IDR 到达前，接收端丢弃所有 P 帧，避免花屏扩散。
- 编码器优先枚举 MF 硬件 MFT（NVENC / QSV / AMF），不可用时退回系统软件编码器；
  编码分辨率按 16 对齐（1080p 输出 1088 行，最后 8 行是填充）。
- 画质滑杆 1-100 映射为码率：1080p 下 q50≈2.6 Mbps、q75≈5.6 Mbps、q100≈12 Mbps，
  再按分辨率缩放，并用 `maxBitrateMbps` 封顶。CBR、无 B 帧、无限 GOP、按需 IDR。

### 3.5 拥塞控制与丢包恢复

- 接收端每 200 ms 通过 KCP 发一条 `ReceiverReport`（16 B 输入事件，`type=7`）：
  `x` = 丢包千分比，`y` = 最近 RTT（ms）。
- RTT 用 `Probe/ProbeAck` 测：每秒发一次 8 B 时间戳，对端原样回显。
- 发送端 AIMD：
  - 丢包 ≥ 8% 或 RTT > 3×base+100 ms：码率 ×0.7；
  - 丢包 ≥ 3% 或 RTT > 2×base+50 ms：×0.85；
  - 丢包 ≥ 0.8%：×0.95；
  - 连续干净上报（<0.3%）：每 200 ms ×1.15，连续 3 次后 ×1.3。
- 码率变化超过 25% 时重建编码器（部分硬件 MFT 不认运行中的 MeanBitRate），
  重建间隔 ≥700 ms；小幅变化走 `CODECAPI_AVEncCommonMeanBitRate`。
- 码率压到画质上限的 1/3 仍丢包 → 帧率降到 66%；压到 1/5 → 降到 50%；
  链路恢复后回到 100%。
- 丢包补救：
  - 组帧 60 ms 未齐即判丢，NACK 每 10 ms 一轮、最多 3 轮，NACK 本身发两份；
  - 丢帧/解码失败 → 发 `Control{1}` 请求 IDR（发两份），每 150 ms 重试；
  - 等 IDR 期间丢弃所有 P 帧；硬件编码器自身约 30 帧一个自动 IDR，
    相当于 1 s 的兜底刷新。

### 3.6 前向纠错（FEC）

- 单帧数据分片上限降到 1100 B（`kMaxVideoChunkBytes`），给冗余包留出空间。
- 每帧按 `i % P == group` 分成 P 组，每组发一个 XOR 校验包：
  - 包头 `flags` 置 `FEC`，`pktCount` 仍是数据包数，`reserved[0]` = P；
  - 负载 = 4 B 大端 `maxLen` + `maxLen` 字节 XOR（不足补 0）。
- 关键帧 P≈N/4，P 帧 P≈N/10，上限 32；N<3 不发 FEC。
- 接收端每组缺 1 个包时本地异或还原，不占 RTT；还原后仍缺的才走 NACK。
  还原包尾部可能带 0 填充，对 H.264 Annex-B 是合法的 trailing_zero_8bits。

## 4. 文件通道

独立 TCP 连接，定长头 17 字节：

| 偏移 | 长度 | 字段 |
|---:|---:|---|
| 0 | 4 | `magic` = `0x52414631`（`RAF1`） |
| 4 | 1 | `cmd` |
| 5 | 8 | `offset` |
| 13 | 4 | `len` |

头部后跟 `len` 字节数据。`offset` 为文件绝对偏移。

| cmd | 名称 | 说明 |
|---:|---|---|
| 1 | `HELLO` | 发送端 `{sessionId,token,transferId}`；接收端回复 `{ok:true}` |
| 2 | `META` | `{path,size}`，相对路径 |
| 3 | `DATA` | `offset` 处 64 KiB 文件块 |
| 4 | `ACK` | 8 B 大端偏移（接收端已落盘位置） |
| 5 | `FIN` | 单文件完成 |
| 6 | `CANCEL` | 任一端取消（预留） |

断点续传：接收端保存 `<name>.part`；收到 `META` 后读取已有大小并通过 `ACK` 回传，发送端从该偏移继续。文件夹递归展开，接收端拒绝 `..`、绝对路径、含 `:` 的 NTFS ADS 路径。

当前文件通道是**两端直接 TCP 连接**（对端登录时上报 `filePort`），尚未接入服务端文件中继，因此公网对称 NAT 下可能失败。

## 5. 中继与限速

- 服务端为每个会话分配随机 32-bit `relayToken`。
- 客户端启动时发送 Probe；中继学习双方 UDP 端点后转发完整数据报，不解析视频/输入。
- 视频同时发往直连候选和服务器中继（直连优先，中继兜底）；KCP 只走中继。
- 当前版本**未实现**每会话带宽令牌桶限速。
- 会话结束、连接断开时释放 token 映射。

## 6. 错误模型

| code | 含义 |
|---|---|
| `invalid_request` | JSON 字段缺失/格式错误 |
| `auth_required` | 未登录或 token 无效 |
| `invalid_credentials` | 账号或密码错误 |
| `account_disabled` | 账号被禁用 |
| `device_offline` | 目标设备不在线 |
| `session_denied` | 被控端拒绝 |
| `session_timeout` | 会话协商超时 |
| `relay_unavailable` | 中继容量不足 |
| `rate_limited` | 请求过于频繁 |
| `not_implemented` | 阶段 1 占位 |
| `internal_error` | 服务端内部错误 |

## 7. 安全与留痕

> 当前构建状态：TCP 信令已通过内置 TLS 代理加密（TLS 1.2 最低，实测 TLS 1.3）；UDP 视频/输入和文件通道仍为明文，没有应用层 AEAD。公网生产必须再加 WireGuard/IPsec 等隧道，或补齐媒体/文件 AEAD。

- 密码：客户端先做 SHA-256 派生，服务端 PBKDF2-HMAC-SHA256（随机 16 B 盐、120000 次）存储；原始密码不写日志、不入库。
- 信令：TLS 1.2+；客户端校验证书链和主机名；证书校验失败必须终止，不允许静默降级。
- 目标设计：登录后由服务端下发一次性会话密钥，使用 AES-256-GCM 或 ChaCha20-Poly1305；视频/控制/文件载荷按会话加密。当前未实现。
- 被控端首次接受连接必须本地弹窗确认，倒计时默认 30 s 自动拒绝。
- 服务端会话日志字段至少包含：`sessionId`、发起设备、目标设备、开始/结束时间、时长、是否中继、结束原因。日志不包含密码、token 明文或画面内容。
- 被控端常驻托盘，并显示“正在被远控”提示条；`Ctrl+Alt+Shift+Q` 一键断开。

# XS Remote 公网部署

本目录是 Windows 公网部署的最小可用方案：

```text
公网客户端
   │  TCP 8443  TLS 1.2/1.3
   ▼
XS Remote Server.exe
   ├─ TLS 反向代理 0.0.0.0:8443 → 127.0.0.1:8543
   ├─ 信令服务 127.0.0.1:8543
   └─ UDP 中继 0.0.0.0:8444
```

> 公网部署必须使用受信任 CA 签发的证书。`certs/` 中的自签证书只用于本机验证。

## 1. 服务器准备

1. Windows 10/11 x64 或 Windows Server 2019+
2. 固定公网 IP 或域名，例如 `remote.example.com`
3. 防火墙放行：
   - **TCP 8443**：TLS 信令
   - **UDP 8444**：媒体中继
4. 不需要放行 8543（仅本机回环）。

`dist/` 中必须包含：

```text
XS Remote Server.exe
libssl-3-x64.dll
libcrypto-3-x64.dll
```

## 2. 证书

### 生产：Let's Encrypt / CA 证书

把证书链和私钥转成 PEM：

```text
server.crt  = fullchain.pem
server.key  = privkey.pem
```

客户端 CA 文件使用 `isrgrootx1.pem` 或系统 CA 包；也可以把服务器完整链放到客户端，作为固定信任锚。

### 本机测试：开发自签证书

```powershell
powershell -ExecutionPolicy Bypass -File .\deploy\gen-dev-cert.ps1
```

生成：

```text
certs\server.crt
certs\server.key
```

`server.key` 是开发私钥，**不要用于生产**。

## 3. 启动服务端

```powershell
.\dist\XS Remote Server.exe `
  --bind 0.0.0.0 `
  --port 8443 `
  --tls-cert .\certs\server.crt `
  --tls-key .\certs\server.key `
  --relay-port 8444 `
  --threads 4
```

日志：

```text
%LOCALAPPDATA%\RemoteAssist\logs\server.log
```

看到以下两行即成功：

```text
TLS 公网入口 0.0.0.0:8443 -> 127.0.0.1:8543
UDP relay listening on 0.0.0.0:8444
```

## 4. 客户端设置

在 XS Remote 的“设置 → 网络”中：

| 设置 | 值 |
|---|---|
| 服务器地址 | `remote.example.com` |
| 服务器端口 | `8443` |
| 启用 TLS 加密 | 勾选 |
| CA 证书文件 | `cacert.pem` 或服务器证书链 |
| 证书主机名 | `remote.example.com` |
| 跳过证书校验 | 不勾选 |

保存后重启客户端。连接成功后右上角显示“服务器在线”。

等价 JSON（`%LOCALAPPDATA%\RemoteAssist\profiles\<profile>\data\client_config.json`）：

```json
{
  "serverHost": "remote.example.com",
  "serverPort": 8443,
  "tlsEnabled": true,
  "tlsCaFile": "C:\\XS-Remote\\certs\\cacert.pem",
  "tlsServerName": "remote.example.com",
  "tlsInsecure": false,
  "forceRelay": true
}
```

公网环境建议 `forceRelay=true`，媒体走 UDP 8444 中继，避免双方 NAT 打洞失败。

## 5. 验证

本机回环：

```powershell
py -3 .\.buildtest\tls_verify_test.py
```

期望：

```text
tls TLSv1.3 TLS_AES_256_GCM_SHA384
resp 0x52415331 18
PASS
```

公网可从另一台机器执行：

```powershell
Test-NetConnection remote.example.com -Port 8443
```

真正的 TLS 校验请使用客户端连接，或在 Python 中把 `cafile` 指向生产 CA。

## 6. Windows 服务（可选）

```powershell
sc.exe create "XSRemoteServer" binPath= "\"C:\XS-Remote\dist\XS Remote Server.exe\" --bind 0.0.0.0 --port 8443 --tls-cert C:\XS-Remote\certs\server.crt --tls-key C:\XS-Remote\certs\server.key --relay-port 8444 --threads 4" start= auto
sc.exe start "XSRemoteServer"
```

服务方式运行时没有管理控制台；管理命令需要通过前台启动或远程管理另行实现。

## 7. 安全边界（必读）

当前 TLS **只保护 TCP 信令/登录通道**。以下数据仍是明文：

- 视频 UDP 分片
- KCP 输入 UDP
- 文件传输 TCP

因此公网生产部署必须在应用之外再加一层加密隧道，例如：

- WireGuard：把两台客户端和服务端放进同一虚拟私网
- IPsec / ZeroTier / Tailscale

否则不要在不可信公网上传输敏感画面或文件。

文件传输使用两端直接 TCP，双方都在 NAT 后通常不可达；公网环境建议在 WireGuard 私网内使用文件传输。

## 8. 已测试环境

- Windows 10.0.26100 x64
- Zig 0.17.1 + MinGW-w64
- OpenSSL 3 `libssl-3-x64.dll` / `libcrypto-3-x64.dll`
- TLS 1.3 / `TLS_AES_256_GCM_SHA384`
- 客户端 A/B 经 TLS 登录成功
- 服务端 `0.0.0.0:8443`，UDP 中继 `0.0.0.0:8444`
- VS2022/vcpkg 工程已保留，但本机无 MSVC，未执行正式构建

## 网页控制台（2026-12-02 起）

服务端不再有命令行窗口，管理通过内置网页控制台完成：

1. 首次启动会在 `%LOCALAPPDATA%\RemoteAssist\data\admin_token.txt` 生成访问令牌，
   日志 `logs/server.log` 里会打印一次带令牌的完整地址。
2. 推荐只监听本机，用 SSH 隧道访问：

   ```bash
   ssh -L 8550:127.0.0.1:8550 user@your-server
   # 浏览器打开 http://127.0.0.1:8550/ ，输入令牌
   ```

3. 必须直接暴露时，放在 Nginx/Caddy 后面做 TLS + Basic Auth，并只放行反向代理的源地址。
4. 监控探活：`GET /healthz` 返回 `ok`（不需要令牌）。
5. 轮换令牌：删掉 `admin_token.txt` 后重启服务端，或在启动参数里用 `--admin-token` 固定。
6. 双击 exe 会自动用默认浏览器打开控制台；用脚本/服务启动时加 `--no-open-console`，
   避免在无人值守环境里拉起浏览器（服务在 session 0 时本身也不会打开）。
7. 服务/无人值守请加 `--no-console`（不弹命令行窗口，只写日志）；手工调试时直接双击即可，
   窗口里可以敲管理命令，网页端执行的命令也会同步显示在这里。
8. 以 Windows 服务运行（`sc.exe create ... binPath= "...exe" --bind ... --admin-port 8550`）
   时进程在 session 0，不会弹任何窗口；启动失败只写日志，不阻塞服务控制管理器。

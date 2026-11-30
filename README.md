# 开发证书

本目录的 `server.crt` / `server.key` 只用于本机 TLS 回环测试：

- 自签 CA，SAN 为 `localhost` 和 `xs-remote.local`
- 有效期 3 年
- 私钥 `server.key` 是开发密钥，**严禁用于公网生产**

生产部署请使用受信任 CA 签发的证书链和私钥：

```text
server.crt = fullchain.pem
server.key = privkey.pem
```

生成开发证书：

```powershell
powershell -ExecutionPolicy Bypass -File ..\deploy\gen-dev-cert.ps1
```

客户端测试时把 `tlsCaFile` 指向本目录的 `server.crt`，或把 CA 安装到系统信任存储。

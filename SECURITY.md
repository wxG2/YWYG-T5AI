# Security and privacy · 安全与隐私

**Use the [standalone workshop](README.md#try-it-without-a-board) for a local trial.** It binds to IPv4 loopback on an ephemeral port and does not serve character bundles. Images you select for a pattern are processed in the browser.

The full prototype is for an isolated development network with test data only.

| Boundary | Exposure and precautions |
| --- | --- |
| HTTP on 8080 | The receiver binds all interfaces. Browser UI checks are local, but device routes lack comprehensive authentication. Keep it off public Wi-Fi and block Internet ingress. Uploads can incur cloud costs. |
| TCP on 8081 | Chat traffic is plaintext. Only voice context and commit use the voice token. Isolate the network even when the token is configured. |
| Device and USB | Private headers, firmware and serial diagnostics can expose credentials. Disable debug credential export, rebuild and reflash before the board changes hands. |
| Cloud | Images, profile text, recent history and speech can leave the device or host. Some SDK paths allow missing or optional peer verification. Never use production credentials or sensitive media. |
| Local storage | Photos, receipts, generated bundles, histories and logs can persist after exit. Review and remove private copies, backups and board data before sharing. The context limit does not limit retention. |

**Reporting** · Use GitHub private vulnerability reporting if enabled, or contact the repository owner privately. Share version, impact and a minimal synthetic example. Never post tokens, logs, recordings or device identifiers in public issues. Revoke exposed credentials immediately. Deleting a file does not remove earlier Git objects.

**中文** · 试用请运行独立工坊。完整接收端和聊天服务监听所有网卡，只应在隔离实验网络使用测试数据。语音令牌只保护部分请求，部分云连接可能缺少严格的证书验证。生图可能计费。照片、语音、角色设定和近期对话可能离开本机。退出不会自动清空历史。调试后关闭串口导出并重新烧录。发现泄露请立即撤销凭据，通过私密渠道联系维护者，勿在公开 Issue 附上原始日志。

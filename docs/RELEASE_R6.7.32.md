# R6.7.32：HTTPS 公网预览与密码验证

## 配置

1. 停止外显，填写公网 IP / 域名，不含协议和端口。按用户提供的配置，填写 `203.0.113.25`，端口 `8767`；现有路由器映射仍指向 `192.168.0.10:8767`。实际 WAN 链路尚未验收。
2. 设置至少 12 位密码，推荐“生成并复制密码”，妥善记录后点击“保存访问密码”。程序不会预置所有用户通用的密码。
3. 勾选“允许公网访问（HTTPS + 密码验证）”，开启外显。此端口切换到 HTTPS，包括本机和局域网连接，不再使用 HTTP。
4. 点击“导出 HTTPS 公钥证书”，安全传给远端，按下面方法核对、信任。
5. 浏览器打开 `https://203.0.113.25:8767/`，输入密码。OBS 使用同一地址作为“浏览器来源”，在来源的“交互”窗口登录，退出交互窗口后继续显示。

本机可用 `https://127.0.0.1:8767/` 测试。如果本机打不开公网地址，但手机流量可访问，可能是路由器不支持 NAT 回环。公网 IP 改变时需重新填写，证书会更新，远端需重新核对。局域网 HTTP 模式仍保留，但不要将其无验证状态映射到公网。

## 信任本机证书，无需安装额外软件

程序生成独立的 RSA-2048 / SHA-256 自签名证书，并未替用户申请公网 CA 证书。首次访问会出现不受信任提示。请不要关闭证书校验，而是从自己的观测电脑导出 `.cer` 公钥文件，在远端运行 Windows 自带命令核对指纹：

```powershell
certutil -hashfile "C:\你的路径\PlanetCapture-preview.cer" SHA256
```

结果必须与观测电脑窗口的 SHA-256 一致（显示分两行，忽略冒号/空白）。确认文件确实来自自己的观测电脑后，在远端导入当前用户的信任库，再重启浏览器 / OBS：

```powershell
certutil -user -addstore Root "C:\你的路径\PlanetCapture-preview.cer"
```

请勿导入陌生人的证书。导出的文件不含私钥或密码，证书标记为 TLS 服务器叶证书（CA:FALSE）；但加入系统信任库仍是安全敏感操作，只应信任自己生成且核对过的证书，并保护好观测电脑。证书有效一年，临近到期会更新；换电脑、换 Windows 用户、地址变化或续期后需重新核对。不再使用时，在 `certmgr.msc` 当前用户的“受信任的根证书颁发机构”内核对并删除这一张 PlanetCapture Preview 证书，不要删除其他证书。

## 公网防火墙

旧规则的 `RemoteAddress LocalSubnet` 会阻止普通公网来源。本包没有自动修改防火墙或路由器。在确认已启用本版 HTTPS 公网模式后，在观测电脑的管理员 PowerShell 添加规则，将示例 EXE 路径改成实际本版程序路径；有固定查看端 IP 时，优先将 `Any` 替换为它。

```powershell
New-NetFirewallRule -DisplayName "PlanetCapture HTTPS Preview 8767" -Direction Inbound -Action Allow -Protocol TCP -LocalPort 8767 -Profile Private -RemoteAddress Any -Program "D:\PC\bin\planetcapture.exe"
```

仅适用于可信观测/家庭网络的“专用网络”配置。不要关闭整台电脑防火墙，不要为旧版匿名服务放行任意来源。撤销本条规则：

```powershell
Get-NetFirewallRule -DisplayName "PlanetCapture HTTPS Preview 8767" | Remove-NetFirewallRule
```

依据：[微软防火墙规则说明](https://learn.microsoft.com/en-us/powershell/module/netsecurity/new-netfirewallrule?view=windowsdefender)。

## 验证与边界

公网模式默认关闭，缺少有效密码、地址、TLS 后端或私钥保护时拒绝启动，不降级为匿名 HTTP。匿名用户只能看登录页，预览、MJPEG 与单帧 JPEG 全部验证登录；不支持把密码放入 URL。只输出图像，不开放设备控制。

本地保存随机盐与 600000 次 PBKDF2-HMAC-SHA256 校验值，不保存明文密码。私钥由当前 Windows 用户的 DPAPI 保护，不随发布包分发，也不导出给查看端。随机会话 Cookie 使用 Secure / HttpOnly / SameSite=Strict，绑定来源地址，有效 8 小时，仅存于内存。退出登录踢掉对应视频流；停止/重启服务及保存新密码撤销所有登录。

每个来源每分钟最多 5 次密码校验，全局每分钟 20 次，最多 2 个后台校验任务。握手/请求大小、连接数与观看数有上限，慢接收端计入加密队列积压并跳帧。内置服务不能代替专业网关抵御大规模攻击，应仅向可信查看者共享，并尽量限制防火墙来源。

包内携带 OpenSSL 3.5.7，不需要额外安装客户端；HTTPS 不使用 Qt 6.8.3 受 [CVE-2025-6338](https://www.qt.io/blog/security-advisory-recently-reported-incomplete-cleanup-issue-in-qts-schannel-handling-can-impact-qt) 影响的 Schannel 服务器后端。

隔离测试覆盖证书验证握手、DPAPI 私钥恢复、密码不明文保存、匿名/错误密码拒绝、HTTPS 视频流与截图、退出踢流、密码变更及重启撤销旧登录、限流、重复长度头和跨站登录拒绝，以及已有外显渲染/设置功能。DPAPI 在受限沙盒内失败时测试不会绕过保护，需在正常用户上下文运行。未操作真实设备，实际公网映射与远端 OBS 尚未验收。

本轮 11 项回归全部通过。新发布包自身的 `--preview-access-smoke 输出目录` 在隔离设置下验证 OpenSSL 后端、证书校验、匿名流拒绝及登录后 MJPEG 成功；两次独立启动的设置恢复以及主控台布局检查通过。测试入口只生成绿色模拟图像，要求设置 `PLANETCAPTURE_TEST_SETTINGS_DIRECTORY`，在设备界面构建前运行，不会连接真实设备。

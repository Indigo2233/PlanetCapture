# 本机远程 API

界面底部的“本机远程控制”默认关闭。启动后只绑定 `127.0.0.1`，默认端口为 `8624`。

## 端点

```text
GET  /api/v1/status
POST /api/v1/capture/start
POST /api/v1/capture/stop
```

示例：

```powershell
Invoke-RestMethod http://127.0.0.1:8624/api/v1/status
Invoke-RestMethod http://127.0.0.1:8624/api/v1/capture/start -Method Post
Invoke-RestMethod http://127.0.0.1:8624/api/v1/capture/stop -Method Post
```

开始录像前需要相机已经处于预览状态，且界面中的输出路径通过磁盘预检。API 会返回 JSON 和相应的 HTTP 状态码。

状态响应包含设备状态、接收/记录帧数、驱动/SDK/录像队列丢帧、录像队列深度，以及可用时的亮度范围、对比度、质量、饱和率和质心。字段只表示当前本机进程状态，不是长期遥测。

这是 PlanetCapture 自有的本机控制接口，不应标记为 ASCOM Alpaca 或 INDI 兼容接口。若未来允许非本机连接，必须先增加身份验证、TLS、来源限制和显式用户确认。

## 快速启动器的自动化接口

由配套 `planetcapture_quickstart.exe` 启动 PlanetCapture 时，会设置当前启动器专用的 `PLANETCAPTURE_AUTOMATION_TOKEN` 环境变量，并传入 `--automation-port <端口>`。这时本机 API 自动启动。自动化端点只监听回环地址，必须携带 `X-PlanetCapture-Token`；拒绝浏览器 Origin/Fetch 请求。仅在原界面手动开启 API，不会启用这些扩展动作。

```text
GET  /api/v1/automation/catalog   # 设备预设、可执行动作、字段类型/范围/选项
POST /api/v1/automation/run       # JSON {"action":"动作ID","parameters":{...}}
GET  /api/v1/automation/job       # 当前/最近任务 {id, action, phase, message}
```

`run` 返回接受的任务及唯一 ID。启动器持续轮询同一 ID 的 `phase`，只有 `completed` 才执行下一步；`failed` 暂停。设备状态机、移动结束、录像缓存关闭和调焦/调谐复测结果参与完成判断，HTTP 请求被接受不代表动作已经完成。正在执行的动作会拒绝另一个 `run`。

`profile/connect` 的参数为 `{"profile":"设备预设名称"}`。其余动作与参数从 catalog 读取，避免把不存在的设备按钮或未知硬件方法提交给驱动。`sun/slew` 需要 `solarSafetyConfirmed: true`；启动器在每次流程结束后清除此确认。`sun/center` 明确返回尚未实现。

完整操作说明见 [快速启动与处理中心](QUICKSTART.md)。

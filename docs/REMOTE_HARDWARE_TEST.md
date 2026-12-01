# 远程硬件电脑测试与日志回传

更新日期：2026-09-05

本流程用于开发电脑没有天文设备、设备位于另一台 Windows 电脑的情况。发布 ZIP 是自包含目录；不要只复制 EXE，应把解压后的完整目录复制到设备电脑。

## 1. 准备

1. 解压 `PlanetCapture-0.3.9-win64.zip` 到一个新的目录，保留 `bin`、`tools`、`plugins`、`translations`、`licenses` 和 `docs` 的相对位置。
2. 从 `bin\planetcapture.exe` 启动。若系统报告缺少 VC++ 运行库，运行包内 `bin\vc_redist.x64.exe` 后重试。
3. 第一次连接前先用内置 `PlanetCapture Simulator` 预览 30 秒并录制 300 帧，确认目标磁盘可写。
4. 关闭其他正在占用同一相机的采集软件；记录相机型号、USB 控制器、集线器/延长线和目标磁盘类型。

## 2. 最小实机矩阵

对每台相机依次执行：

- 枚举、连接、断开、连续重复 10 次；
- 最大分辨率，以及常用的 640×480、320×240 ROI；
- RAW8、RAW16、Mono8/16（以相机实际能力为准）；
- 曝光、增益、Binning 设置后断开重连，检查驱动接受值；
- 5 分钟预览和 5 分钟 SER 录像，记录接收 FPS、录像帧数、SDK/驱动/录像队列丢帧；
- 将 RAM 缓存设为 512 MiB，再选择明显较慢的目标盘，确认队列可以先增长、空闲后回落；
- 开启 1 秒回溯预录，等待 3 秒后按帧数录制 60 帧，检查生成 SER 为精确 60 帧；
- 录像中主动拔线一次，确认错误可见、文件清单不是伪成功状态，重新插入后能够重新枚举和连接。

不要在唯一一次、不可重复的观测窗口中首次执行拔线或慢盘测试。

## 3. ASCOM 外设

先在 Windows 中安装 ASCOM Platform 和设备厂商的 ASCOM 驱动，再逐类检查赤道仪、滤镜轮、电调焦、旋转器、开关电源、平场板、气象、圆顶和安全监视器：

- 打开“设备”下对应二级页；下拉列表的 **ASCOM** 分组应显示该类别所有已注册驱动，并在悬停时显示 ProgID。
- 安装或卸载驱动后点击圆形刷新按钮，列表应立即更新且不需要重启 PlanetCapture。
- 选择驱动后点击齿轮，确认厂商/ASCOM 驱动自己的设置窗口可以打开和保存。
- 点击“连接”，确认状态变为“ASCOM 设备已连接”；断开后再重复连接 10 次。
- 在设备页操作面板读取状态并执行一个安全、可逆动作；再回到主控台打开同类设备操作面板，确认两处显示的是同一连接和同一最新状态。圆顶、赤道仪、电源及平场光源首次测试只读取状态，不执行移动、开关或发光动作。
- 同类增加两个实例并连接不同设备，确认一个实例的设置、断开或移除不会影响另一个实例。
- 若失败，先不要换驱动反复尝试；立即导出诊断。日志中的 `ascom.discovery`、`ascom.setup`、`ascom.connection`、`ascom.operation` 会包含类别、实例、ProgID、操作成员、结果和 COM 错误；成功的周期性只读轮询会被省略，避免淹没关键操作。

64 位 PlanetCapture 若无法创建仅提供 32 位进程内 DLL 的旧驱动，可用 ASCOM Platform 7 的 JustAHub/Remote 进行位数隔离；请把原始错误和采取的桥接方式一并回传。

## 4. 多相机和导星

- 在“设备 → 多相机与分屏预览”中分别添加每台物理相机，使用“平铺”同时观察；同一物理设备不会被重复打开。
- 分别修改各相机曝光、增益、ROI 和格式，确认一个画面的设置不影响另一个画面。
- 每个附加相机窗格可以独立选择 SER、FITS 序列或 AVI 及目录；“同步开始录制”会为全部已连接窗格建立独立 writer，停止后生成启动偏差、逐帧时间差、文件和丢帧诊断。软件同步阈值不等同于硬件触发同步。
- 赤道仪通用 ASCOM 连接已接入；导星控制器接入真实 `PulseGuide` 输出仍必须校验方向、反转、比例和最大脉冲。

工作区也应在设备电脑上做一次交互检查：把任一面板浮动后拖到另一面板中央，确认出现上、右、下、左、中五个图标；依次尝试一个方向分割和中部选项卡合并。把分隔线拖到两侧极限，确认内容不会因为固有最小尺寸阻止继续缩小。主控台必须始终留在主程序一级导航内，关闭面板后可由顶部同名按钮重新打开。

## 5. 日志与诊断回传

复现问题后不要继续反复改动参数：

1. 在“诊断与恢复”窗口点击“导出诊断报告”。
2. 点击“打开日志目录”，保留 `planetcapture.log` 以及存在的 `.1`、`.2`、`.3` 轮转文件。
3. 一并保留相关 SER 的同名 `.ser.json` 会话清单；运行过脚本时还应保留 `PlanetCapture_script_run_*.json`；大体积 SER 只在确有必要时传输。
4. 回传诊断 JSON、会话清单、相关时间段日志，以及相机型号/驱动版本/USB 拓扑/复现步骤。

日志每行含 UTC 时间、级别、组件和线程号；每个文件默认最多 4 MiB，保留 3 个旧文件。诊断 JSON 包含最近日志尾部、系统/Qt/应用版本、相机接受参数、队列深度与各来源丢帧。为减少隐私暴露，软件只记录录像和诊断文件名，不记录完整目录，也不把相机序列号写入日志。发送前仍应人工检查内容。

## 6. 命令行自检

交接包提供的 `scripts/device_machine_smoke.ps1` 会串行执行安全软件自检并等待每个 GUI 进程结束，优先使用该脚本。以下命令用于单项复查，均从解压目录执行并使用新的、不存在的输出文件名：

```powershell
.\bin\planetcapture.exe --diagnostics-smoke .\diagnostics-smoke.json
.\bin\planetcapture.exe --formats-smoke .\formats-smoke
.\bin\planetcapture.exe --multicamera-smoke .\multicamera-smoke.json
.\bin\planetcapture.exe --prerecord-smoke .\prerecord-smoke.ser
.\bin\planetcapture.exe --quality-gate-smoke .\quality-gate-smoke.ser
.\bin\planetcapture.exe --guiding-smoke
.\bin\planetcapture.exe --autoexposure-smoke
.\bin\planetcapture.exe --frame-limit-smoke .\frame-limit-smoke.ser
.\bin\planetcapture.exe --script-smoke .\script-smoke
.\bin\planetcapture.exe --reset-layout --workspace-smoke .\workspace-smoke.json
.\bin\planetcapture.exe --ascom-smoke FilterWheel ASCOM.Simulator.FilterWheel .\ascom-smoke.json
.\bin\planetcapture.exe --ascom-readonly Focuser ASCOM.AOFocuser.Focuser1 .\focuser-readonly.json
.\bin\planetcapture.exe --phd2-readonly .\phd2-readonly.json
```

关闭 ASICap、NINA、FireCapture 等可能占用相机的程序并得到设备操作者确认后，可运行受保护的 ZWO 实机短测：

```powershell
.\tools\planetcapture_zwo_smoke.exe --confirm-hardware .\zwo-short-smoke
```

该工具逐台执行枚举、连接、640×480 八位 64 帧短录、SER 内部校验、原设置恢复和再次连接，并把 JSON 报告及短 SER 写入新目录。它不会执行制冷、长曝光、固件更新、USB 拔线或 30 分钟压力测试，也不能代替第 2 节的完整实机矩阵。

得到同样确认后，可继续运行受保护的 ZWO 格式、分辨率和重连矩阵：

```powershell
.\tools\planetcapture_zwo_matrix.exe --confirm-matrix .\zwo-matrix
```

矩阵工具按相机能力测试所有 Binning，以及完整分辨率、640×480、320×240 下的 RAW/Mono 8/16 位格式；每个组合采集 8 帧，每台相机断开重连 10 次，并保存一份 16 位短 SER 供第三方软件复核。RGB24 只记录为驱动能力，不属于本轮天文 RAW/Mono 矩阵。工具会恢复原设置，但仍不会执行长时间压力、USB 拔线、制冷、长曝光或固件操作。

长时间、长曝光和制冷被放在另一个带显式确认的工具中。只有现场操作员确认相机散热、供电、存储空间和测试数据可删除后才可逐项执行，绝不能加入普通自检或无人值守首次运行：

```powershell
.\tools\planetcapture_zwo_endurance.exe --confirm-endurance .\zwo-endurance.json 30
.\tools\planetcapture_zwo_endurance.exe --confirm-long-exposure .\zwo-long-exposure.json 5
.\tools\planetcapture_zwo_endurance.exe --confirm-cooling .\zwo-cooling.json -10 20 CONFIRM-COOLING-CHANGE
```

第一项连续采集 640×480 八位数据并每 10 秒记录吞吐、丢帧和温度；第二项采集三帧指定秒数的长曝光；第三项会实际改变制冷目标并采样温度/功率。工具会尽力恢复原相机设置、连接和制冷状态，但操作员仍必须在结束后人工核对。主动 USB 拔线没有自动化，必须按第 2 节现场执行。

倒数第二条命令中的 ProgID 应替换为设备电脑实际安装的安全模拟驱动；不要用它自动连接真实圆顶、电源或赤道仪。退出码 0 表示对应软件闭环通过；它不能代替真实硬件矩阵。程序布局异常时可点击主控台右上角“全部归位”，也可用 `--reset-layout` 启动一次。

`--ascom-readonly` 只连接指定 ASCOM 设备、按类型读取标准状态并断开，不发送移动、开关、发光、开盖或脉冲命令。对 Switch 还会逐通道读取名称、说明、写权限、范围、步进和当前值，但不会写回。输出 JSON 会逐项记录成功值和不支持的属性；仍应使用新的输出文件名，并在设备操作者确认后运行。

`--phd2-readonly` 连接本机 `127.0.0.1:4400`，发送只读 `get_app_state`，解析初始事件和 JSON-RPC 返回后断开。它不会启动导星、抖动或连接 PHD2 设备。

真实绝对式调焦器可以使用带显式确认字样的最小动作闭环：

```powershell
.\bin\planetcapture.exe --ascom-focuser-motion ASCOM.EAF.Focuser .\focuser-motion.json CONFIRM-FOCUSER-MOTION
```

该模式仅在驱动已注册、当前位置/最大位置可读、设备为绝对式且初始未移动时运行。它移动 10 步，等待到位后自动回到原位置；两个阶段均有超时检查，回位失败时会发送 `Halt`，并把完整结果写入 JSON。

## 7. 回传结果模板

```text
PlanetCapture 版本：
Windows 版本：
相机型号及固件/SDK：
USB 控制器、集线器、线材：
目标磁盘：
复现时间（本地时间及 UTC，如可用）：
操作步骤：
预期结果：
实际结果：
接收/录像 FPS：
驱动、SDK、录像队列丢帧：
附件：diagnostics.json、planetcapture.log*、capture.ser.json、PlanetCapture_script_run_*.json
```

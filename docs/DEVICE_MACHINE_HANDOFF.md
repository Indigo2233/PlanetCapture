# PlanetCapture 设备电脑交接说明

交接日期：2026-09-05  
交接基线：PlanetCapture 0.3.9 Windows x64 预览版

## 1. 交接目标

本交接包用于把项目转移到安装了天文设备、厂商驱动、ASCOM Platform 和 PHD2 的 Windows x64 电脑。软件闭环、模拟录像、发布包、三台 ZWO 相机安全矩阵、三台调焦器最小往返及多类 ASCOM 只读状态已经验证；长时间吞吐、拔线、制冷、未连接的滤镜轮、危险物理动作和夜间星场仍需现场验收，不能把“能够枚举或连接”当作全部硬件功能已经完成。

## 2. 包内内容

- `release/PlanetCapture-0.3.9-win64.zip`：自包含运行包，正常测试优先使用它。
- `release/PlanetCapture-0.3.9-win64.zip.sha256`：内层运行包的 SHA-256。
- `source/`：0.3.9 对应源码、CMake 配置、测试、文档和最小 ZWO SDK 编译文件；不包含约 4 GiB 的 Qt/构建缓存。
- `scripts/device_machine_smoke.ps1`：只使用模拟设备的串行软件自检，不会连接或移动真实设备。
- `tools/planetcapture_zwo_smoke.exe`、`planetcapture_zwo_matrix.exe`、`planetcapture_zwo_endurance.exe`：分别用于短录、能力矩阵和受保护的长时间/长曝光/制冷实机验收；后者必须使用显式确认参数。
- `templates/HARDWARE_RESULT_TEMPLATE.md`：每次实机测试的记录模板。
- `evidence/`：开发电脑的软件闭环 JSON 和会话清单，不包含大体积 SER。
- `SHA256SUMS.txt`、`CONTENTS.json`：交接包内文件校验和与目录清单。

## 3. 到达设备电脑后的第一步

1. 把整个交接 ZIP 复制到设备电脑后先计算外层 ZIP 的 SHA-256，与同名 `.sha256` 比较。
2. 解压外层包，再校验内层运行包：

   ```powershell
   Get-FileHash .\release\PlanetCapture-0.3.9-win64.zip -Algorithm SHA256
   Get-Content .\release\PlanetCapture-0.3.9-win64.zip.sha256
   ```

3. 把内层运行包解压到新的纯英文目录，例如 `D:\PlanetCapture-0.3.9`。不要只复制 `planetcapture.exe`；`bin`、`plugins`、`translations`、`licenses` 和 `docs` 必须保持相对位置。
4. 在尚未连接真实设备时运行安全自检：

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\device_machine_smoke.ps1 `
     -ApplicationRoot D:\PlanetCapture-0.3.9\PlanetCapture-0.3.9-win64 `
     -OutputDirectory D:\PlanetCapture-handoff-results\software-smoke
   ```

5. 确认脚本退出码为 0，且 `software-smoke-summary.json` 中所有项目为 `passed`。失败时先保留整个输出目录，不要立即反复修改驱动。

运行程序只需要内层发布包。若提示缺少 VC++ 运行库，可人工运行 `bin\vc_redist.x64.exe`。设备电脑无需另装 Qt 或 ZWO SDK；ZWO 相机仍需安装厂商 USB 驱动。

## 4. 设备和软件准备

- Windows x64，关闭睡眠、USB 选择性暂停和会中断录像的自动更新时段。
- ASCOM Platform 及各设备厂商的 ASCOM 驱动。PlanetCapture 是 64 位程序；旧的仅 32 位进程内驱动可能需要 ASCOM Remote/JustAHub 隔离。
- PHD2；需要测试时在 PHD2 中启用本机服务，默认地址为 `127.0.0.1:4400`。
- ZWO 相机的当前 USB 驱动；不要同时让 FireCapture、NINA 等程序占用同一台相机。
- 一块允许产生大量临时数据的目标盘。先检查剩余容量，不要把首次压力测试写到唯一的观测数据盘。
- 记录相机型号、固件、USB 控制器、集线器/线材、目标盘型号和驱动版本。

## 5. 实机验收顺序

### 阶段 A：只读发现

1. 启动 PlanetCapture，确认版本为 0.3.9。
2. 在每类设备页刷新一次，记录显示出的驱动友好名称和 ProgID。
3. 只打开驱动设置窗口并取消，不执行圆顶、赤道仪、电源、平场板或调焦动作。
4. 导出第一次诊断报告，作为环境基线。

### 阶段 B：相机安全矩阵

1. 每台相机单独执行枚举、连接、预览、断开，重复 10 次。
2. 测试最大分辨率、640×480、320×240，以及设备常用 ROI；核对 SDK 回读后的尺寸和偏移。
3. 按设备能力测试 RAW8、RAW16、Mono8/16、Binning、曝光、增益和目标 FPS。
4. 先录制 300 帧短片，再做 5 分钟预览和 5 分钟 SER；记录相机、接收、录像 FPS 和三类丢帧。
5. 选定可丢弃的数据后再做慢盘、30 分钟高速录像和主动拔线恢复测试。
6. 用 AutoStakkert、PIPP、Siril 中至少两种打开同一组 SER，核对帧数、尺寸、位深、Bayer 和时间信息。

### 阶段 C：ASCOM 连接与只读状态

1. 依次测试滤镜轮、调焦器、旋转器、赤道仪、导星器、Switch、平场板、气象、圆顶和安全监视器。
2. 每类先连接/断开 10 次，只读取状态；验证设备页和主控台共享同一会话。
3. 同类多设备至少建立两个实例，确认设置和断开互不影响。
4. Switch 通道数必须等于驱动 `MaxSwitch`，并逐路记录名称、说明、写权限、范围、步进和值。

### 阶段 D：受控物理动作

只有在人员确认机械空间、供电和安全条件后才执行：滤镜换位、调焦移动、赤道仪脉冲/跟踪率、平场板开合/发光、Switch 写入和圆顶动作。每次先用最小、可逆动作，核对方向后再扩大范围。圆顶、赤道仪、电源和平场板禁止由无人值守脚本完成首次动作。

## 6. 当前必须知道的边界

- `DITHER` 会解析 PHD2 JSON-RPC 返回及 `Settling/SettleDone` 事件；只有稳定成功才继续，失败或 45 秒客户端超时会按脚本重试规则处理。
- 多相机页面支持每路独立预览与 SER/FITS/AVI writer，并可软件同步开始/停止、统计偏差；它不等同于相机硬件触发同步。
- 帧时间元数据包含时间源、同步状态和不确定度，但默认仍是应用收到帧时的系统 UTC，不是经过标定的曝光开始硬件时间。掩星等高精度计时任务暂不应使用。
- Alpaca/INDI 已有网络地址安全和重连退避基础层，但标准发现与传输尚未接入；QHYCCD 和 ToupTek/图谱已接入原生 SDK，并在本机枚举到 QHY533M/AE676C。AE676C 已完成 RAW8/RAW16/RGB24、三档读取速度和自动白平衡的短时实机验收；QHY 视频流、图谱长时间吞吐及遮光黑平衡仍待完成。Player One 及 SVBony 原生适配仍待 SDK/硬件。
- 脚本可从 schema v2 清单的完整安全步骤恢复并支持条件等待；SafetyMonitor/天气统一进入锁存式联锁。第一次驻停、关盖和关电联锁动作仍必须有人在场验收。
- ZWO 滤镜轮当前没有连接，任何滤镜槽位或换位结果都必须标记为未执行。
- 当前项目尚未选择 PlanetCapture 自身的公开发行许可证；面向第三方公开分发前还需完成 Qt 许可义务、代码签名和恶意软件扫描。

## 7. 出现问题时立即保存

- “诊断与恢复”窗口导出的 `PlanetCapture_diagnostics_*.json`。
- `planetcapture.log` 和 `.1`、`.2`、`.3` 轮转日志。
- 对应录像的 `.ser.json`，以及自动脚本的 `PlanetCapture_script_run_*.json`。
- `templates/HARDWARE_RESULT_TEMPLATE.md` 的一份完整副本。
- 必要时附一小段可复现 SER；不要默认传输数十 GiB 原始录像。

问题记录必须包含本地时间与 UTC、预期与实际结果、可重复步骤、设备和驱动版本。发生故障后先导出资料，再重新连接或改设置，否则关键现场可能被后续日志覆盖。

## 8. 继续开发的环境

源码目录已经保留 Git 元数据；设备转接初始基线为提交 `97d3fea`、标签 `v0.3.9-handoff`。本轮继续开发的改动在交付前保持为可检查的工作区差异，未擅自提交。分发包仍应以 ZIP 的 SHA-256 和 `CONTENTS.json` 为准。

需要在设备电脑编译时安装 Visual Studio 2022 Build Tools（Desktop development with C++）、CMake、Ninja，以及 Qt 6.8.3 MSVC 2022 64-bit。源码包保留了最小 ZWO ASI SDK 1.41 文件，但不包含完整 Qt SDK。

将 Qt 解压或安装到 `source/.tools/Qt/6.8.3/msvc2022_64` 后，在 Developer PowerShell 中执行：

```powershell
cd .\source
cmake --preset msvc-release
cmake --build --preset msvc-release
ctest --preset msvc-release --output-on-failure
cmake --build --preset msvc-release --target package
```

若 Qt 位于别处，可在配置时显式传入 `-DCMAKE_PREFIX_PATH=<Qt根目录>`。不要把真实硬件自动测试加入普通 `ctest`；所有会造成移动、开关或发光的测试必须单独标记并要求人工确认。

## 9. 推荐接手顺序

1. 由现场操作员运行 ZWO 30 分钟耐久、长曝光、制冷恢复和主动 USB 拔线，并在实际观测 SSD 上对账丢帧。
2. 接上滤镜轮后完成槽位映射和最小换位；再逐项验收赤道仪、圆顶、平场板、电源的首次可逆动作与安全联锁。
3. 在真实导星设备和星场下验收 PHD2 的 Guiding/LostLock/Paused/Settling 事件、抖动稳定闭环和方向。
4. 用 AutoStakkert 和 PIPP 补齐 Mono8/16、RAW8/16 与修复文件兼容矩阵；Siril 项已经通过。
5. 在相机空闲时完成 QHY533M 视频流，以及图谱 AE676C 的 ROI、长时间吞吐、遮光黑平衡、长曝光和断线恢复实机矩阵；取得其他厂商 SDK/硬件或网络服务端后，再实现 Player One、SVBony、Alpaca 和 INDI 传输适配。

更详细的功能优先级见 `docs/NEXT_DEVELOPMENT_PLAN.md`，逐项实机矩阵见 `docs/HARDWARE_VALIDATION.md` 和 `docs/REMOTE_HARDWARE_TEST.md`。

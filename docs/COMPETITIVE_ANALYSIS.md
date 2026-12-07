# 竞品分析

更新日期：2026-12-08

## 结论

PlanetCapture 不应机械复制完整的 SharpCap。产品应以 FireCapture 的日月行星高速采集闭环为核心，吸收 SharpCap 的易用性、实时分析和设备抽象，以及 N.I.N.A. 的设备页和可定制工作台，并将中文体验、写盘可靠性、故障恢复和现代界面作为差异化方向。

建议定位：

> 一款专注太阳、月球和行星幸运成像的高速采集软件，让用户快速完成找目标、调曝光、对焦、设置 ROI、判断视宁度、录制和管理素材。

## SharpCap

SharpCap 是综合天文影像平台，覆盖日月行星、深空和 EAA。主要能力包括：

- AVI、SER、ADV 视频及 FITS、TIFF、PNG、JPEG 静态图像。
- 高速幸运成像、深空长曝光和实时叠加。
- 暗场、平场、热坏点、背景与条带实时校正。
- 行星、太阳和月球实时叠加、锐化与增强。
- 直方图、显示拉伸、对焦评价和视宁度监测。
- ADC 调整、行星稳定和表面特征跟踪。
- 自动对焦、极轴校准、板解析和目标回中。
- 太阳系序列、深空序列和日月马赛克规划。
- ASCOM、ASCOM Remote、Indigo 与 Python 脚本。

值得借鉴的设计原则：

- 根据设备能力动态呈现参数，而不是为所有相机显示同一套控件。
- 预览增强和原始数据保存严格分离。
- 每次采集自动保存完整参数。
- 将直方图、过曝、对焦等判断工具放进采集主流程。
- 同时提供新手入口和高级自动化入口。

资料：[SharpCap 官方功能页](https://www.sharpcap.co.uk/)、[SharpCap 4.1 用户手册](https://docs.sharpcap.co.uk/4.1/)。

## FireCapture

FireCapture 的产品重心是日月行星高速采集，工作流比 SharpCap 更集中。主要能力包括：

- 按目标保存曝光、增益、ROI 等配置。
- AVI、SER、FITS、PNG 和 FITS Cube 等输出。
- 按帧数、时间或大小限制采集。
- 相机控制、硬件 ROI、RAM 缓冲和丢帧防护。
- 实时直方图、自动直方图、ADC 辅助和行星居中。
- 望远镜控制、行星导星及日月表面导星。
- 电动滤镜轮、调焦器和 RGB/LRGB 滤镜序列。
- Autorun、延时拍摄、星历、焦距计算和会话日志。
- 可访问图像流的插件系统。

PlanetCapture 应优先复现其核心闭环：

```text
选择目标配置 -> 调曝光/增益 -> 设置硬件 ROI -> 检查直方图/ADC
             -> 对焦 -> 保持目标居中 -> 录像 -> 保存参数和会话
```

资料：[FireCapture 官方网站](https://firecapture.de/)、[FireCapture 2.7 发布说明](https://firecapture.de/ReleaseNotes.pdf)。

## 其他产品

### ASICap / ASIStudio

优势是界面简单并与 ZWO 设备紧密集成。它说明先把单一厂商的连接和拍摄体验做好，已经可以形成有价值的首版产品。ZWO 提供相机、调焦器和滤镜轮开发 SDK。

资料：[ZWO 软件页面](https://www.zwoastro.com/software_v1/)、[ZWO 产品 SDK](https://www.zwoastro.com/software/product-sdk/)。

### AstroDMx Capture

其突出特点是跨平台和运行可靠性：动态相机控件、8/16 位 RAW/MONO/RGB、ROI、温控、实时校准、多种天文格式，以及设备断连后的自动初始化和继续采集。连接监控值得进入 PlanetCapture 的基础架构，而不是作为后期附加功能。

资料：[AstroDMx 功能说明](https://www.astrodmx-capture.org.uk/documentation-main-functionality/)。

### oaCapture

开源 C/C++ 与 Qt 实现，具有多厂商驱动、硬件 ROI、预览 Debayer、SER/FITS 元数据、配置档案和自动序列。它验证了“Qt 界面 + 独立采集核心 + 驱动适配层”的技术路线。

资料：[oaCapture 官网](https://www.openastroproject.org/oacapture/)、[oaCapture 用户手册](https://www.openastroproject.org/documentation/oacapture-1-5-0-user-manual/)。

### Genika Astro

Genika 偏专业和科学观测，提供高精度时间戳、外部触发、PSF/FWHM/FFT 分析、太阳视宁度触发、采样率评估、星历和有效焦比估算。这些功能适合作为后续专业模式。

资料：[Genika Astro 用户手册](https://www.airylab.com/Drivers/EN%20documentation%20Genika%202.9.pdf)。

### 邻接软件

- PIPP、AutoStakkert、RegiStax 和 Siril 位于采集后的预处理、选帧、叠加和锐化阶段。
- PlanetCapture 首先保证文件格式、Bayer 信息和元数据兼容这些工具，不在首版重写完整后期处理链。

### N.I.N.A.

N.I.N.A. 的核心是深空设备编排和高级序列，不是 PlanetCapture 的直接采集竞品，但它的工作台组织方式很适合多设备场景：

- 设备连接和参数按相机、赤道仪、滤镜轮、调焦器等分类；
- 成像工作台用可配置面板同时显示图像、历史曲线、设备状态和操作入口；
- 高级序列将条件、触发器和指令组合为可恢复的自动化流程；
- 插件体系允许设备与工作流扩展，而不把所有功能写进核心程序。

PlanetCapture 已采用 NINA 式固定一级侧栏、设备二级侧栏、主控台面板按钮及可恢复停靠布局；深空序列、子午线翻转和完整安全自动化仍不是 0.3 的完成项。

资料：[N.I.N.A. 官方高级序列文档](https://nighttime-imaging.eu/docs/master/site/advanced/advanced.html)、[N.I.N.A. 官方手册 PDF](https://nighttime-imaging.eu/docs/master/site/pdf/Manual.pdf)。

### NINA-PL（行星版 NINA）

2026 年 12 月 8 日审阅公开仓库 main 的提交 `ac73049`（2026-04-10）。其 C#/.NET 9 WPF 工程与本项目的 C++20/Qt 架构不同，采用 MPL 2.0 许可。以下比较依据源码及 README，未把声明的每项功能视为经过实机验证。[项目源码](https://github.com/Indigo2233/NINA-PL)

| 值得参考的功能 | PlanetCapture 的处理 |
| --- | --- |
| 传感器 ROI 小地图 | R6.7.48 实现，在主相机与附加相机参数中显示当前硬件 ROI，支持拖动重新定位。 |
| Brenner 梯度、傅里叶频域指标 | R6.7.48 实现，手动和自动对焦共用指标选择；保留现有 FWHM、清晰度和自适应拟合。 |
| 局部纹理模板跟踪 | R6.7.48 实现，固定初始纹理、亚像素位置、相关峰唯一性判断，避免每帧重新选择最强边缘。 |
| 相位相关实时配准、分层锐化 | 值得继续研究。现有软件有实时叠加、质量筛选、锐化以及日月面配准。 |
| 东西/南北导星校准脉冲 | 可参考测量两轴响应的思想。现有马赛克已实现类似的方向和比例标定；一般导星仍依赖当前北向与脉冲比例。 |
| PlayerOne、ASCOM Alpaca、其他工业相机后端 | 可后续按原生 SDK 和实际设备需求独立实现；本次未合并驱动。 |
| 高级序列触发器和插件 | 已有拖拽序列、条件/触发器及插件 ABI。部分 NINA-PL 指令只是占位实现，需要逐个验证再补。 |

本次参考模块为 NINA.PL.WPF 的 CaptureView、NINA.PL.Image 的 ImageStatistics、NINA.PL.Guider 的 SurfaceFeatureTracker。新增实现按本项目架构独立编写，未复制第三方实现文件。

## 产品机会

现有工具普遍强大，但仍存在可建立差异化的位置：

- 中文优先且术语解释清楚的新手体验。
- 明确展示从相机到内存再到磁盘的每一级吞吐和丢帧。
- 断线重连、异常录像恢复和一键诊断包。
- 现代化但保持高信息密度的界面。
- 同一套配置同时包含目标、光学系统、相机和滤镜信息。
- 用模拟相机完成无硬件开发、演示与自动测试。

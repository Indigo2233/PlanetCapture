# PlanetCapture 技术架构

状态：实现基线 0.3.9  
更新日期：2026-09-04

## 1. 架构目标

- 高帧率下保持采集、预览、分析和写盘互不阻塞。
- 厂商 SDK 可以独立升级、替换和诊断。
- 没有真实相机时也能开发并测试大部分系统。
- 原始数据和预览数据具有可追踪、明确的处理边界。
- 发生掉线、磁盘不足或写盘异常时可预测地停止或恢复。

## 2. 建议技术栈

- C++20：核心、驱动适配器、帧管线和录像器。
- Qt 6：桌面界面、事件循环、设置与国际化。
- CMake：构建系统和依赖组织。
- MSVC 2022：Windows x64 首发工具链。
- 当前分析核心使用无外部依赖的 C++20 实现，未来可选 OpenCV 加速非关键热路径。
- 当前使用轻量自包含测试执行器，保持离线构建；后续可迁移到 Catch2 或 GoogleTest。

不得在核心录像路径中依赖 OpenCV 的隐式复制或颜色转换。

## 3. 逻辑组件

```text
┌──────────────────────────── UI / Application ────────────────────────────┐
│ Device Panel  Preview  Histogram  Capture Panel  Session  Diagnostics   │
└────────────────────────────────┬──────────────────────────────────────────┘
                                 │ commands / snapshots
┌──────────────────────── Application Services ────────────────────────────┐
│ DeviceService  CaptureService  ProfileService  SessionService           │
│ AutomationService  DiagnosticsService                                   │
└───────────────┬───────────────────────────────┬───────────────────────────┘
                │                               │
┌──────────── Driver Layer ────────────┐  ┌──── Frame Pipeline ────────────┐
│ ICameraDriver                       │  │ FramePool / RingBuffer          │
│  ├─ SimulatorCameraDriver           │  │  ├─ RecorderConsumer           │
│  ├─ ZwoAsiCameraDriver              │  │  ├─ PreviewConsumer            │
│  └─ future: QHY/PlayerOne/...       │  │  ├─ AnalysisConsumer           │
│ IAccessoryDriver                    │  │  └─ TrackingConsumer           │
│  ├─ Windows ASCOM COM adapter       │  └────────────────────────────────┘
│  └─ future: INDI/Alpaca             │
└─────────────────────────────────────┘
```

## 4. 工程目录建议

```text
PlanetCapture/
  CMakeLists.txt
  cmake/
  app/                    # 程序入口、组合根、Qt 资源
  core/
    include/planetcapture/
    src/
  drivers/
    simulator/
    zwo/
  recording/
    ser/
    fits/
  automation/             # 外设接口、模拟设备、序列引擎与脚本
  processing/             # 校准、叠加和马赛克规划
  ui/
  tests/
    unit/
    integration/
    compatibility/
  third_party/
  docs/
```

驱动模块不得直接依赖具体 UI 类。UI 只能通过应用服务和只读状态快照访问设备。

非相机 ASCOM 设备由 `AscomDeviceSession` 持有唯一连接对象。设备配置页的完整操作面板与主控台的紧凑停靠面板共享该会话，因此不会为同一实例重复创建 COM 连接；写属性和方法调用进入 `ascom.operation` 轮转日志，周期性成功读取不刷屏。

## 5. 核心接口

接口名称仅表达职责，最终代码可根据验证结果调整。

```cpp
struct CameraDescriptor;
struct CameraCapabilities;
struct CameraSettings;
struct FrameDescriptor;
class FrameBuffer;

class ICameraDriver {
public:
    virtual ~ICameraDriver() = default;
    virtual std::vector<CameraDescriptor> enumerate() = 0;
    virtual void connect(const CameraId&) = 0;
    virtual void disconnect() noexcept = 0;
    virtual CameraCapabilities capabilities() const = 0;
    virtual CameraSettings readSettings() const = 0;
    virtual ApplyResult applySettings(const SettingsPatch&) = 0;
    virtual void startStreaming(FrameSink&) = 0;
    virtual void stopStreaming() noexcept = 0;
};
```

约束：

- 能力对象描述范围、步长、单位、默认值、是否自动和是否只读。
- `SettingsPatch` 只修改指定字段，避免一次设置无关参数。
- 驱动返回 SDK 实际接受的值，处理对齐和取整。
- SDK 错误转换为项目错误类型，同时保留厂商错误码。
- 相机回调中只完成最少量工作：取得帧、时间和缓冲区所有权，然后立即返回。

## 6. 帧模型

每个帧至少包含：

- 单调递增序号。
- 相机或 SDK 时间戳（如存在）。
- 应用接收的单调时钟时间。
- UTC 墙上时钟时间。
- 宽、高、步长、ROI 原点和 Binning。
- 像素格式、有效位深和 Bayer 排列。
- 曝光、增益等必要参数的版本号或快照引用。
- 帧数据缓冲区的共享所有权。

不能把“收到帧的时间”误写成“曝光开始时间”。时间语义必须在字段名和日志中明确。

## 7. 帧管线与背压

### 帧池

- 按格式和 ROI 计算固定帧数上限，帧缓冲在压力出现时按需分配并循环复用，绝不越过用户配置的 RAM 预算。
- ROI 或像素格式改变时停止流并安全重建帧池。
- 禁止在每帧热路径中进行大块堆内存分配。

### 消费者策略

| 消费者 | 是否允许跳帧 | 满载策略 |
|---|---:|---|
| SER 录像器 | 否，除非资源已经耗尽 | 使用有界队列，预警后明确记录丢帧 |
| 预览 | 是 | 始终保留最新帧 |
| 直方图/分析 | 是 | 固定频率抽样 |
| 光谱/点源/轮廓/ADC 派生分析 | 是 | 与通用分析共用最新帧队列，按功能开关执行 |
| 自动跟踪 | 是 | 使用最新且未过期的帧 |

### 吞吐指标

系统应独立统计：

- SDK 报告或估算的相机输出 FPS。
- 应用收到 FPS。
- 录像器完成 FPS。
- 输入与写盘 MB/s。
- 当前和峰值队列深度。
- 按原因分类的丢帧数。

1920×1080 Mono8 在 100 FPS 时约产生 207 MB/s 数据；任何默认缓冲容量都需要转换为“在当前吞吐下还能支撑多少秒”显示给用户。

## 8. 录像器

### SER

- 自行实现小而可测试的 SER writer，避免将 UI 或图像库引入热路径。
- 文件创建后先写占位头，持续顺序写入帧数据和时间戳。
- 正常结束时刷新数据、写时间戳尾部并回填最终帧数。
- 同步生成临时会话清单，异常退出后用于检测和修复未完成文件。
- 文件名分配使用原子式“不覆盖”策略。

### FITS、AVI 与多相机

- FITS 序列和未压缩 AVI 使用与 SER 分离的 writer；选择其他格式不能改变 SER 原始帧路径。
- 每台相机拥有独立采集会话、录像队列、writer、目标目录、错误和丢帧计数。
- 软件同步录像记录统一 run ID、各路启动 UTC、帧 UTC 和结束统计；以启动偏差和逐帧偏差描述同步质量，不宣称硬件触发精度。
- 停止录像时先关闭生产端，再排空已进入录像队列的帧，最后关闭 writer 和生成统计。

### 元数据

旁车日志建议使用版本化 JSON，同时可提供便于阅读的文本摘要。至少记录：

- 应用、驱动和 SDK 版本。
- 相机型号与必要标识。
- 光学系统、目标和滤镜。
- 开始/结束时间及时间来源。
- 相机设置和 ROI。
- 收到、写入、丢弃帧数。
- 平均/峰值 FPS、写盘速率和缓冲占用。
- 质量样本分布、趋势、平均饱和率、会话备注，以及带帧号/相对时间/UTC 的现场标记。
- 结束原因和错误信息。

预览防抖位于 UI 绘制分支：分析线程提供质心或局部特征坐标，平滑器计算有上限的反向显示偏移；录像 writer、帧时间戳和设备控制分支均不接收该偏移。

### 科学测量派生分支

光谱提取、点源检测、目标几何反推和 ADC 模型属于分析派生结果：

- `extractSpectrum` 将原始帧按指定色散轴和谱迹孔径压缩为一维强度，背景来自孔径两侧独立条带；平滑和连续平均只更新派生光谱。
- 波长坐标使用用户提供的两个像素/波长点做线性映射；参考谱线是绘图辅助，不参与自动改变相机或光谱仪设备。
- 点源检测返回加权质心、峰值、积分亮度、FWHM 和 SNR；UI 在主目标轮廓周围过滤候选源，避免将亮行星表面结构解释为背景星。
- 目标几何计算以实测轮廓直径和用户输入的角直径、像元、口径为输入；ADC 模型以高度和环境参数估算红蓝差分折射，并与彩色分析已有的 R-G/B-G 偏移对照。
- UI 只持有结果快照，CSV、诊断 JSON 和会话清单保存派生数值；SER/FITS/AVI writer 继续接收未经这些步骤处理的原始帧。

## 9. 设备状态机

```text
Disconnected -> Connecting -> Idle -> Streaming -> Recording
      ^              |          ^        |             |
      |              v          |        v             v
      +------------ Error <---- Recovering <-----------+
```

- 只有 Streaming 状态可以进入 Recording。
- 修改需要重启视频流的设置时，应用服务负责停止、应用、重建缓冲并恢复预览。
- Recording 期间不允许静默修改会改变帧布局的参数。
- 掉线时先结束录像事务，再尝试重新连接；恢复后不得未经用户设置自动覆盖旧文件。

## 10. 线程模型

建议至少划分：

- Qt UI 主线程。
- 每个相机一个 SDK/采集控制线程。
- 一个或多个录像 I/O 工作线程。
- 可限制并发度的分析线程池。

所有跨线程状态通过消息、命令队列或不可变快照传递。禁止 UI 保存裸 SDK 句柄。

## 11. 配置持久化

- 应用设置、设备配置、目标配置和会话记录分开存储。
- 所有配置文件带 `schemaVersion`。
- 写配置使用临时文件加替换，降低断电损坏风险。
- 相机配置以稳定设备身份和型号关联，但导出时可移除序列号。
- 新 SDK 改变范围后，加载旧设置必须重新验证和取整。

## 12. 测试策略

### 模拟相机

模拟器应支持：

- 不同尺寸、位深、Bayer 和帧率。
- 可控噪声、热像素、渐变和移动行星图案。
- ROI 对齐约束和参数取整。
- 注入超时、掉线、乱序、慢帧和 SDK 错误。

### 自动测试

- SER 头、帧布局、时间戳及异常恢复的字节级测试。
- 生产者快于消费者时的有界内存和背压测试。
- 参数范围、单位、步长和设置回读测试。
- 状态机非法转换测试。
- 不同 Bayer/ROI 组合的方向和颜色兼容测试。

### 硬件测试

每个正式支持的相机型号至少建立：

- 最大分辨率与常用 ROI 测试。
- RAW8、RAW16、Mono8/16 测试。
- 长时间采集和断连恢复测试。
- 实际 FPS、USB 带宽和温控测试。
- 主流叠加软件兼容性测试素材。

## 13. 主要风险

- 各厂商 SDK 的线程、回调、ROI 对齐和重连语义不同。
- SDK 的分发授权需要在打包前逐一确认。
- 防病毒软件、文件系统和磁盘缓存会造成突发写盘停顿。
- Bayer 排列可能因 ROI 偏移、翻转或厂商报告错误而变化。
- 普通幸运成像时间戳不能自动宣称满足科学掩星精度。
- 一开始抽象过多厂商能力会拖慢首个可用版本，因此先用 ZWO 和模拟器验证接口。

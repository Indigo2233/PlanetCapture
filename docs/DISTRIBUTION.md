# Windows 发布检查表

当前 CPack ZIP 是可安装性与功能验证用的工程候选包。公开分发前，应逐项完成以下检查。

## 二进制与功能

- 从全新目录解压，直接启动 `bin/planetcapture.exe`。
- 在没有 Visual C++ 运行库的干净虚拟机上，确认用户可通过包内 `bin/vc_redist.x64.exe` 显式安装依赖；应用不得静默提权或安装。
- 运行模拟相机录像、帧数上限、Autorun、本机远程控制、回溯预录、质量门控、导星、自动曝光和双相机冒烟测试。
- 在目标 Windows 版本上确认无需开发机的 Qt、Visual C++ 或 ZWO SDK 安装。
- 对发布文件做签名、恶意软件扫描，并记录文件哈希。

## 第三方许可

- PlanetCapture 自有代码使用 MIT 许可证，随源码和发布包附上根目录的 LICENSE。外部依赖与数据的许可和来源见 THIRD_PARTY_NOTICES.md。
- ZWO SDK 许可原文随包放在 `licenses/ZWO-ASI-SDK-LICENSE.txt`。
- Qt 运行库采用 DLL 动态链接；QtBase/QtSvg 的构建 SBOM 随包放在 `licenses/Qt`。
- 发布者必须选择有效的 Qt 商业许可，或完整履行 LGPLv3 等适用开源条款。仅链接到 Qt 官方网站不能替代发布者控制下的对应源码或合规书面要约。
- 发布前由负责人复核包内实际 DLL 与对应许可，保存复核记录。

Qt 官方说明：[Qt licensing](https://doc.qt.io/qt-6/licensing.html)、[LGPL obligations](https://www.qt.io/development/open-source-lgpl-obligations)。

## 尚需真实设备的发布门槛

真实 ZWO 彩色/单色相机、ASCOM/Alpaca/INDI 外设以及 AutoStakkert、PIPP、Siril 兼容性不能由模拟器替代；所需矩阵见 [硬件验证清单](HARDWARE_VALIDATION.md)，另一台设备电脑的执行方法见 [远程硬件测试](REMOTE_HARDWARE_TEST.md)。在这些项目完成前，版本应标记为预览版，不应宣称生产硬件已全面验证。

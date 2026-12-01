# Windows 便携版快速启动

## 正确解压缩

Windows 资源管理器可以把 ZIP 显示得像普通文件夹，但在这个窗口内直接启动
`planetcapture.exe` 时，Windows 可能只临时提取部分文件，Qt 插件和 DLL 路径也会变得很长。

1. 在 ZIP 文件上点右键。
2. 选择“全部解压缩”。
3. 使用短路径，推荐 `D:\PC` 或 `C:\PC`。
4. 运行 `PC\bin\planetcapture.exe`。

## `0xC0000106` 错误

该 Windows 状态码表示文件或目录的完整路径过长。把整个 `PC` 目录移到盘符根目录即可。
不要只单独复制 EXE；`bin`、`plugins`、`translations` 和其他配套目录必须保持相对位置。

## 运行库

便携包将 Qt、ZWO SDK 和 Release 版 Visual C++ 运行库随程序部署，无需为了运行
PlanetCapture 安装 Visual Studio。

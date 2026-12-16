# OANS ZOOM 安装器

Windows 使用 ZoomInstaller.exe，macOS 使用 ZoomInstaller.app，无需安装 Python。

1. 关闭 X-Plane，双击安装器。Windows 也可以把机模文件夹拖到 EXE 上。
2. 选择直接包含 .acf 的机模目录。
3. 点击「安装 ZOOM」或「恢复原版」，等完成提示后再启动 X-Plane。

工具只处理模型 OBJ。原件保存在同一位置，文件名追加 .oans_backup。还原后保留备份。安装后如有其他插件改动了相同文件，工具会停止覆盖。请先保存已有改动，再对比备份。

支持已适配版本的 ToLiss A320、A321、A330-900、A340-600、LR A330-300 和 Calibra A330-200。需要已安装支持 ZOOM 的 OANS 插件。

开发环境使用带 tkinter 和 PyInstaller 的 Python，Windows 运行 build.ps1，macOS 运行 build-macos.sh 生成独立程序。

首次运行时 Windows 跟随系统界面语言，macOS 默认英文。点击右上角的 English 或简体中文即可切换，程序会记住选择。

## English

Run ZoomInstaller.exe on Windows or ZoomInstaller.app on macOS. No Python installation is required. Use the button at the top right to switch between English and Simplified Chinese. The app remembers your choice.

1. Close X-Plane and open ZoomInstaller. On Windows, you can also drop the aircraft folder onto the EXE.
2. Select the folder containing the aircraft .acf file.
3. Choose Install ZOOM or Restore original. Wait for confirmation, then restart X-Plane.

Each original OBJ is backed up beside it with the suffix .oans_backup. Keep these files for restoration. If the aircraft files have changed since installation, the tool stops to avoid overwriting changes.

Supported versions include ToLiss A320, A321, A330-900 and A340-600, LR A330-300 and Calibra A330-200. A ZOOM-compatible OANS plugin must already be installed.

To build the executable, run build.ps1 on Windows or build-macos.sh on macOS with Python, tkinter and PyInstaller available.

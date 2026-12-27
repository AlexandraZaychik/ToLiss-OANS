# ToLiss-OANS

**简体中文** | [English](./README_EN.md)

<img src="range_selector.png" width="70%">
<img src="nd.png" width="70%">

oans 支持:\
~ ToLiss 全系列\
~ Laminar Research A330（含 Calibra）\
~ Zibo B737\
~ MK B787\
~ Falcon 8X（通过 CVS/EVS 切换，官方预计在 v2.0 正式支持）

原始代码来自 [A350-BTV][1]\
以及 [X-RAAS2-xp12][2]（尚未引入）\
由于 A350 的部分设计思路借鉴了采用 GPLv3 许可的 FBW A380，本项目也采用 GPLv3 许可。

支持以下功能:\
~ 在机场地图上显示滑行中线或滑行路线\
~ 显示地面交通\
~ 标记地图对象\
~ 接近跑道提示\
~ 显示当前位置（可选）\
~ 自动滑行（附加功能）\

本项目仅供娱乐，未精确模拟真实 A320 的 OANS。

macOS 用户还需将下方的 "xxx" 替换为实际插件目录，并在终端运行以下命令。\
[xattr -d com.apple.quarantine "xxx/64/mac.xpl]

对于 ToLiss Calibra，支持真实的ZOOM旋钮\
但需额外通过 ZoomInstaller 安装ZOOM旋钮

------------

Q: 如何安装？\
A: 解压 ZIP 文件，将 "00_ToLissOANS" 文件夹放入 "X-Plane 12\Aircraft\ToLissA320\plugins"。文件夹名前的 "00_" 用于确保插件先于 FBW 初始化。

Q: ND 上不显示 OANS 怎么办？\
A: 尝试删除 "config/toliss/a320.json"（实际文件名可能不同），然后重启 X-Plane。如果问题仍然存在，请按下方的求助步骤收集日志。

Q: MCDU2 为什么会自己操作？\
A: 插件会通过 MCDU2 获取当前使用的跑道、起飞机场、着陆机场和备降机场。可以关闭「auto get info from mcdu2」，或在 MCDU2 输入栏中保留文字。

Q: ND 无法显示 OANS 或遇到其他严重问题时，如何求助？\
A: \
1~ 安装调试版插件。\
2~ 选择机型。\
3~ 地景加载完成后，将量程旋钮调至 5 或 10 NM，等待 3 秒，然后退出 X-Plane。\
4~ 运行 "CollectLog.exe" 生成 ZIP 压缩包。\
5~ 将压缩包、"a320.acf" 和 "cockpit_inner.obj" 一起发给我（后两个文件的实际名称可能不同）。

致谢:\
CHOXON 2 CHOXOFF、heart4sck、KILO_333167、ricardo404、...



[1]: https://forums.x-plane.org/files/file/102021-project-xwb-formerly-a350btv-a350-systems-for-the-flightfactor-a350
[2]: https://github.com/olivierbutler/X-RAAS2-xp12
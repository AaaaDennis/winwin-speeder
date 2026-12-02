# WinWin Speeder 1.3

把 Windows 临时切到「轻负载模式」：开游戏/开工前应用，玩完点一下恢复。C++ 原生重写（Win32 + GDI+ + MinGW），无 .NET、无运行时依赖，产物是单个 exe。

![主页](docs/screenshots/ui-home.png)

- 图形界面：`WinWinSpeeder.exe`
- 命令行：`seedter-cli.exe`
- 预设数据：`presets.json`（65 条动作 / 3 套预设）
- 支持：Windows 10 19041+ / Windows 11（21H2–24H2），x64

---

## 1. 它做什么

| 层面 | 做法 |
| --- | --- |
| 后台进程 | 保留清单模型：除保护名单外，当前会话里的进程全部结束（有没有窗口都清） |
| 服务 | 改启动类型（不删服务），改组策略/驱动/音频/网络/RPC/WMI 一律不动 |
| 计划任务 | 只禁用与遥测/兼容性检查相关的，系统维护类保留 |
| 注册表 | 关闭游戏栏录制、后台节流、鼠标加速一类的外围项，全部可读回原值 |
| 电源 | 切到高性能计划，笔记本在电池供电时不切 |

每次应用前先写快照（服务/任务/注册表/电源计划的原值），`停止加速` 按快照逐项写回。

---

## 2. 界面

**首页**：双击 exe 只到这里，不会自动执行任何东西。960×560，全自绘（GDI+ 圆角、渐变、自绘滚动条），不依赖系统控件。

- 顶部实时统计：`应用 / 后台进程 / Windows 进程` 三个数，CPU / GPU / 内存三条进度条，每秒刷新（GPU 走性能计数器 `GPU Engine`，读不到显示「—」）
- 三张卡片：`游戏加速`（53 项）、`项目加速`（58 项）、`自定义`（64 项），每张右侧一个齿轮按钮
- 点卡片 → 用当前勾选直接执行（二次确认 → 自动快照 → 执行 → 写日志）
- 点齿轮 → 只进这一套预设的配置页，改不到别的预设
- `Bug 反馈` → 生成一份带系统/显卡/驱动/占用/进程统计的报告到 `C:\ProgramData\WinWinSeedter\logs\bug-report-时间戳.txt`，同时复制到剪贴板，可直接粘到 Issue
- `停止加速` → 按上一次快照把系统还原（原「恢复上次」，改名是为了让客户一眼看懂）
- 底部只留一句：`被结束的程序，重启后会自动恢复。`

**配置页**：深色数据表（勾选框 + 动作 + 风险 + 当前值 + 目标值），点行选中、点方框勾选、滚轮滚动，每屏 8 行。

![配置页](docs/screenshots/ui-game-default.png)

- `保存配置` 只保存勾选（`C:\ProgramData\WinWinSeedter\profiles.json`，按预设分开存），不动系统
- `默认配置` 恢复这套预设自带的勾选
- `日志` 打开最近一次执行日志

**默认勾选语义**：`游戏加速` / `项目加速` 进来全勾（= 全部禁用），玩家取消掉不想禁用的；`自定义` 进来全不勾，自己挑。笔记本例外：中/高风险项默认不勾。

---

## 3. 三套预设

| 预设 | 面向 | 动作数 | 保留什么 |
| --- | --- | --- | --- |
| 游戏加速（game） | 瓦洛兰特、三角洲等 | 53 | 反作弊、显卡/声卡/网卡驱动、系统组件、仅 Windows 原生输入法 |
| 项目加速（dev） | 编译、容器、IDE | 58 | 同上，另加编译链（cl/gcc/clang/msbuild/CMake/ninja/node/python/java/docker/wsl/git/cargo/go/dotnet） |
| 自定义（geek） | 自己挑 | 64 | 全量列表，默认全不勾 |

进程动作只有两条，都是 `type: process`、目标 `*`：

| 动作 | 预设 | 说明 |
| --- | --- | --- |
| `proc_sweep` | game, geek | 结束当前会话里除保留清单外的全部进程 |
| `proc_sweep_dev` | dev | 同上，额外保留编译环境（`keep` 字段） |

**保留清单是白名单，不是黑名单**：夸克、各类没预设过的下载器/助手/托盘工具同样会被清掉，因为它不在保留名单里。唯一软保护是执行瞬间的前台窗口进程。

保留内容：

- 系统：会话 0 服务、`explorer`（桌面/任务栏/文件夹）、`dwm`、`sihost`、`StartMenuExperienceHost`、`ShellExperienceHost`、`SearchHost`、`TextInputHost`、`RuntimeBroker`、`taskhostw`、`ctfmon`、`audiodg`、`LockApp`、安全中心、`conhost` 等
- **Windows 11 专有**：`ShellHost`（Win11 任务栏/开始菜单的关键进程）、`WidgetService`、`SecurityHealthAgent`
- 驱动与面板：`nvidia*`、`amd*`、`radeon*`、`igfx*`、`realtek*`、`intel*`（显卡/声卡/网卡不会被当成「后台」清掉）
- 反作弊：`vgc`、`vgk`、`EasyAntiCheat`、`BEService`、`ACE-*`、`AntiCheatExpert`、`SGuard`、`nProtect`、`XignCode`
- 输入法：**只留 Windows 原生**（微软拼音 / ctfmon / 触摸键盘 tabtip），第三方输入法（搜狗、QQ、百度、讯飞）不保留
- 终端与本工具自身：`cmd`、`powershell`、`pwsh`、`WindowsTerminal`、`WinWinSpeeder.exe`

> 豆包、ToDesk、向日葵、TeamViewer、AnyDesk、RustDesk 都不在保留名单里，会被一起清掉。
> 早期版本有过一条 `proc_shell` 会杀 explorer，导致点完加速桌面和任务栏全消失；该动作已删除，且清扫逻辑里 explorer 是硬白名单，双保险。

核对命令（只读，不真清）：

```powershell
.\seedter-cli.exe --proclist proc_sweep
```

---

## 4. 命令行

```powershell
.\seedter-cli.exe --profile                    # 机型 / 显卡 / 供电 / 反作弊进程
.\seedter-cli.exe --monitor                    # 打印 CPU / GPU / 内存 占用
.\seedter-cli.exe --selftest                   # 环境自检 + 对象存在性
.\seedter-cli.exe --plan game                  # 只读预演整套预设（game / dev / geek）
.\seedter-cli.exe --apply game --dry           # 预演（不写系统）
.\seedter-cli.exe --apply dev --ids reg_transp # 只跑指定几条
.\seedter-cli.exe --proclist proc_sweep        # 打印这条进程动作会命中哪些进程
.\seedter-cli.exe --rollback                   # 恢复最近一次快照
.\seedter-cli.exe --rollback "C:\ProgramData\WinWinSeedter\snapshots\snapshot-xxx.json"
```

退出码：`0` 成功 / `2` 参数或配置错误 / `3` 自检有告警 / `4` 有项目失败。

---

## 5. 数据与安全

- 快照：`C:\ProgramData\WinWinSeedter\snapshots\snapshot-YYYYMMDD-HHMMSS.json`，同时更新 `last.json`
- 日志：`C:\ProgramData\WinWinSeedter\logs\seedter-YYYYMMDD.log`
- 永不禁用：RPC/DCOM/PlugPlay/Power/Schedule/WMI/EventLog/Crypto/GroupPolicy/音频/网络/防火墙/Defender/AppX/反作弊
- 永不修改：GPU 风扇、频率、电压、BIOS、驱动
- 所有改动都是「可读回的原值 + 可写回」，没有不可逆操作
- 需要管理员：默认 `asInvoker`，点应用时才提权，只提权那一次

---

## 6. 构建

```powershell
.\build.ps1
```

工具链：`C:\mingw64`（g++ 16.1.0，`x86_64-w64-mingw32`，windres），静态链接，产物无 DLL 依赖。

依赖库：`comctl32 gdi32 user32 shell32 ole32 oleaut32 uuid dxgi dxguid advapi32 powrprof shlwapi oleacc dwmapi pdh gdiplus`

图标由 `app.ico` 经 `app.rc` 编进 exe（16/24/32/48/64/128/256 七种尺寸）。

---

## 7. 已知边界

1. 只在 Win10 22H2 (19045) 实机验证过；Win11 已按进程名/API 层面适配（补 `ShellHost`、`WidgetService`、系统名称按 build ≥ 22000 纠正），但未在 Win11 实机跑过完整流程。
2. 精简版系统可能缺计划任务/服务（本机缺 `Consolidator`、`UsbCeip`、`WinSAT`），程序按「跳过」处理，不算失败。
3. A 卡温度/功耗要接 ADLX SDK 才能读；N 卡依赖 `nvidia-smi`。
4. 电源额定功率读不到，所谓「按功率智能调节」在软件层不成立。
5. 优化不提升显卡性能上限，省的是后台占用，让帧数更稳。
6. 被结束的进程不会自动拉起，重启系统即全部恢复。

---

## 8. 目录

```
WinWinSeedter/
├─ src/                  # main.cpp（GUI+CLI）、engine.cpp、core.cpp、sysinfo.cpp、json.h、app.h
├─ app.ico / app.rc / app.manifest
├─ build.ps1
├─ presets.json          # 65 条动作
├─ docs/
│  ├─ screenshots/       # 界面截图
│  ├─ design/            # 设计稿
│  └─ brand/             # logo 与图标源文件
├─ WinWinSpeeder.exe
└─ seedter-cli.exe
```

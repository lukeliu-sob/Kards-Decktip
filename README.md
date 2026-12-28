# Kards-Decktip

一款轻量、纯本地运行的 **KARDS** 对局记牌器与复盘工具。

当前版本：**V3.0**

> **公平透明、零篡改**：本程序仅以只读方式读取本机客户端内存，严格遵循信息隔离原则——只展示你在游戏界面上本来就能看到的信息（不窥探对方手牌、牌库顺序、隐蔽单位或开发选项），不修改任何游戏文件或内存，也无需联网。

## 核心功能

### 实时记牌与游戏内悬浮窗
主窗口与多组独立悬浮窗同步显示对局信息，无需切出游戏，按 `Ctrl+Shift+K` 可一键显隐。

| 模块 | 说明 |
| --- | --- |
| **双方牌库** | 我方牌库剩余与置顶顺序；对方牌库已知牌、置顶位置、盟国牌计数（`已见 / 12`）以及复制/开发获取的「牌库情报」 |
| **对方手牌条** | 区分未知牌、明牌/曾公开牌（含被效果修改后的实际花费与攻防）、局内衍生牌及天气系别提示，同步提示对方手牌受到的改费影响 |
| **对方已出牌 & 坟场** | 汇总对方已打出卡牌及来源（套牌 / 局内衍生）；双方坟场按指令与反制、阵亡单位、弃置、移出分类，并置顶提示持续生效的总部指令 |
| **战术辅助小窗** | 双方场攻（达到斩杀线标红）、下一次疲劳伤害、可能的反制（按对方剩余费用过滤，支持本回合已排除提示）、对方隐蔽单位回合计数 |
| **按需专项计数** | 仅在对局相关时自动出现：起义（阵亡波兰单位）、步兵第七十三联队（亡计触发预览）、上一个阵亡单位/陆军、乌拉尔类卡牌衍生池，以及可选开启的炸槽计数 |
| **卡牌详情** | 点击任意卡牌查看中文描述、数值与属性；点击衍生/开发/预报来源卡可展开全部候选并逐层查看 |

### 竞技场评分与选牌记录
- **多方案评分管理**：内置当前竞技场卡池，支持按「选到第几张」分区间打分，或开启「快速评分」单分速录；支持多套评分方案切换、导入与导出（格式见 [docs/ARENA_RATINGS.md](docs/ARENA_RATINGS.md)）。
- **游戏内选牌提示**：在竞技场选牌界面自动于候选卡上方叠加评分标签（支持同时显示多套方案并高亮最高分），选总部轮次显示国家评分。
- **选牌记录**：自动记录每轮竞技场的候选与选择，支持逐轮回看及一键复制最终构筑的卡组代码。

### 对手卡组追踪
- 赛前粘贴对手的卡组代码保存（支持勾选多套备选，以及为同一套卡组添加多个变种）。
- 对局中仅依据公开信息（对手主国、已出盟国牌与已公开开局套牌）自动排除不兼容候选；锁定唯一候选后自动弹出「对手卡组」悬浮窗，列出对手尚未使用的开局套牌与剩余张数。

### 对局记录、战报与数据统计
- **自动复盘**：逐局保存对局事件（记牌器重启或游戏断线重连后自动续记），按完整回合回放调度、出牌、攻击、开发选项、洗入/衍生与血量变化；对局正常结算后保存对方完整开局卡组并支持一键复制卡组代码。
- **筛选与战报**：支持按对局模式（标准 / 经典 / 锦标赛赛事 / 竞技场等）与时间（今天 / 本周 / 本月）组合筛选，支持一键复制或导出纯文本战报。
- **数据统计与排行榜**：自动同步游戏卡组本，统计各模式胜率、套牌胜率与国家对阵；同步记录游戏内打开的军官俱乐部 / 锦标赛排行榜及个人段位结算变化。

---

## 快速上手（玩家）

### 1. 下载与安装
1. 前往 [Releases](https://github.com/lukeliu-sob/Kards-Decktip/releases) 下载最新压缩包 `Kards-Decktip-V<版本>.zip`。
2. 解压到任意目录（例如 `D:\KardsTip`）。
3. 保持 `KardsTip.exe` 与 `assets/` 文件夹在同一目录下，无需安装，也不需要联网。

### 2. 启动与使用
1. 将 KARDS 显示设置改为 **窗口化** 或 **无边框全屏**（Windows 下独占全屏无法显示第三方悬浮窗）。
2. 双击运行 `KardsTip.exe`（先开游戏或先开记牌器均可），进入对局后自动开始记牌。
3. 关闭主窗口即完全退出程序。

### 3. 悬浮窗常用操作

| 操作 | 效果 |
| --- | --- |
| `Ctrl+Shift+K` | 全局一键开启 / 关闭全部悬浮窗 |
| 拖动标题栏 | 自由移动悬浮窗位置（按比例自动保存，换分辨率仍对齐） |
| 拖至画面左右边缘 | 贴边自动隐藏为细条，鼠标移入即弹出 |
| 拖动底边手柄 | 调整列表类悬浮窗（牌库、坟场、反制等）的高度 |
| 点击标题栏 `–` | 最小化为胶囊条，单击还原 |
| 双击标题栏 | 恢复默认位置与高度 |
| 单击任意卡牌 | 弹出卡牌详情窗，不抢占游戏键盘焦点 |

### 4. 更新版本
下载新版压缩包直接解压覆盖原目录即可。个人配置、悬浮窗位置、竞技场评分、对手卡组与对局记录均保存在 `live/` 目录下，覆盖更新不会丢失。

更多面向玩家的详细用法请见 [使用说明.txt](使用说明.txt)，各版本变更见 [CHANGELOG.md](CHANGELOG.md)。

---

## 常见问题

**打开后一直显示「等待游戏」？**  
确认 KARDS 已启动；若仍未连接，可点击主窗口右上角「重新连接」或重启记牌器。

**游戏内看不到悬浮窗？**  
请依次检查：① 游戏是否为窗口化或无边框全屏；② 是否按 `Ctrl+Shift+K` 关闭了叠加层；③ 在主窗口「悬浮窗」页确认对应窗口已开启；④ 悬浮窗仅在游戏处于前台时显示。

**悬浮窗被拖出屏幕找不到了？**  
在主窗口左侧栏进入「悬浮窗」页，点击对应窗口的「复位位置」。

**游戏更新后还能用吗？**  
客户端更新后，程序会自动通过特征码扫描定位引擎地址并校验，绝大多数小更新无需等待即可继续使用；如遇引擎结构大改导致「连接异常」，等待记牌器更新即可。

**为什么对方部分牌只显示「未知卡牌」？**  
记牌器严格遵守信息隔离，仅记录游戏界面上已公开或可由公开规则确定的信息，未公开的手牌与暗抽不会显示具体卡名。

---

## 从源码构建（开发者）

项目使用 **C++17 / MSVC / 静态 CRT / Win32 + GDI+** 构建，产出单个约 3MB 的 `KardsTip.exe`（GUI 子系统）。

### 环境要求
- **Visual Studio 2022 Build Tools 17.14**，需勾选以下组件：
  - MSVC v143 x64/x86 生成工具（`14.44`）
  - Windows 11 SDK（`10.0.26100.0`）
  - 适用于 Windows 的 C++ CMake 工具（含 CMake 与 Ninja）
- 工具链版本统一锁定在 [toolchain.ini](toolchain.ini)（`build.cmd`、CMake 与 CI 共用，用于保证本地与 CI 产物逐字节可重现）。
- **Python 3**（可选）：安装后，修改 `app_cpp/data/*.json` 时构建会自动重新生成 `.inc` 表并运行文档/代码索引检查；未安装时直接使用仓库内已提交的 `.inc`。离线卡图脚本依赖见 [requirements.txt](requirements.txt)。

### 构建与运行命令

统一通过 `app_cpp\build.cmd` 构建（脚本会自动定位锁定的 MSVC 工具链，并在构建期间将仓库临时 `subst` 映射到 `K:\` 配合 `/Brepro` 实现可重现构建；不要在原路径直接执行 `cmake --preset`）：

```cmd
app_cpp\build.cmd            Release 构建 -> app_cpp\bin\KardsTip.exe
app_cpp\build.cmd debug      Debug 构建   -> app_cpp\bin\KardsTip_d.exe（含 .pdb）
app_cpp\build.cmd test       Release 构建并运行 ctest（信息隔离自检、竞技场交互、文档锚点与代码索引检查）
app_cpp\build.cmd package    构建 + 自检 + 打包 -> dist\Kards-Decktip-V<版本>.zip
```

快速预览与常用启动参数：

```cmd
start.cmd                         启动记牌器（若 exe 不存在则自动构建）
start.cmd --demo                  使用合成数据预览主窗口与悬浮窗（无需运行游戏）
app_cpp\bin\KardsTip.exe --no-overlay   启动时关闭游戏内悬浮窗
app_cpp\bin\KardsTip.exe --no-record    不写入对局 / 选牌 / 排行榜记录
```

> **提示**：`KardsTip.exe` 为 GUI 子系统程序，在终端运行命令行参数时需等待其退出以查看输出：
> - PowerShell：`.\app_cpp\bin\KardsTip.exe --filter-selftest | Out-String`
> - CMD：`start /wait /b app_cpp\bin\KardsTip.exe --filter-selftest`

常用开发 / 诊断参数速查（完整参数定义见 `app_cpp/src/cli.hpp`）：

| 参数 | 用途 |
| --- | --- |
| `--filter-selftest` | 运行无游戏自检，验证信息隔离、记牌、衍生归因、悬浮窗汇总与对局记录逻辑 |
| `--arena-test` | 在临时目录内自动测试竞技场评分页的全部交互与导入/导出逻辑 |
| `--overlay-test [out.png]` | 在主显示器上用演示数据实测悬浮窗布局、拖动、贴边与详情弹窗 |
| `--render-png <out.png> [缩放] [页]` | 离屏渲染主窗口指定页面为 PNG（支持 `detail` / `overlay` / `arena` / `history` / `draft` / `oppdeck` / `stats`） |
| `--render-overlay-png <out.png> [宽] [高] [模式]` | 离屏渲染游戏内悬浮窗（支持 `default` / `custom` / `mini` / `oppdeck` / `detail` / `draft`） |
| `--export-report <match.jsonl> [out.txt]` | 将单局对局记录导出为纯文本战报 |
| `--attach-test` / `--diag-poll [秒]` | 连接运行中的游戏输出快照摘要，或按 250ms 节奏诊断连接稳定性 |
| `--diag-scan [游戏exe]` / `--diag-layout` | 扫描客户端特征码定位地址，或核对反射属性偏移与内置常量 |
| `--diag-draft` / `--diag-leaderboard` / `--diag-actions` | 调试竞技场选牌界面、排行榜数据与过滤后的对局动作流 |

### 发版流程与 CI
- 版本号唯一来源为 `CMakeLists.txt` 中的 `project(KardsTip VERSION x.y)`，配置时会校验本文件顶部的「当前版本」。
- 发版步骤：
  ```cmd
  python app_cpp\tools\bump_version.py <新版本>   # 同步更新 CMakeLists / README / CHANGELOG / BACKLOG（可先加 --dry-run）
  app_cpp\build.cmd package                      # 构建、自检并生成发布包
  git commit -am "发版 V<新版本>：..." && git tag v<新版本>
  git push origin main v<新版本>
  ```
- GitHub Actions（`.github/workflows/ci.yml`）会在 push / PR 时运行 `build.cmd test`；推送 `v*` tag 时使用锁定工具链严格构建并创建草稿 Release，核对运行摘要中的 `KardsTip.exe` SHA-256 与本地一致后即可发布。

---

## 项目结构与开发文档

```text
Kards-Decktip/
├── app_cpp/                 # C++ 源码、卡牌数据、卡图资源与离线工具脚本
│   ├── main.cpp             # 程序入口（按顺序 include src/*.hpp，单翻译单元）
│   ├── reader.hpp           # UE5 客户端只读内存引擎、SHA-256 门禁与特征码定位
│   ├── src/                 # 信息隔离、记牌逻辑、对局记录、主窗口、悬浮窗与自检
│   ├── data/                # 卡牌元数据 JSON 与 gen_data_inc.py 生成的 .inc 表
│   ├── assets/              # 卡图（assets/cards/）与内置竞技场评分方案
│   ├── tools/               # 数据提取、发版、代码索引与文档校验脚本
│   └── build.cmd            # 构建入口
├── docs/                    # 架构、数据结构、格式规范、维护手册与需求池
├── sim/                     # 离线对局模拟器研究（B-054）
├── CMakeLists.txt           # CMake 构建、测试与 CPack 打包配置
├── toolchain.ini            # 锁定的 MSVC / Windows SDK 工具链版本
├── start.cmd                # 一键启动器
├── 使用说明.txt             # 随发布包附带的玩家使用说明
└── CHANGELOG.md             # 面向用户的更新日志
```

详细技术文档请从 [docs/README.md](docs/README.md) 开始查阅：

| 文档 | 内容 |
| --- | --- |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | 代码地图、线程与锁、每帧数据流、悬浮窗清单与常见改动落点 |
| [docs/DATA_STRUCTURES.md](docs/DATA_STRUCTURES.md) | `Snapshot` → `TrackerView` → `MatchTracker` / `MatchRecorder` 与 side 约定 |
| [docs/DATA_FORMATS.md](docs/DATA_FORMATS.md) | 数据生成流水线、`data/*.json`、`snapshot.json` 与对局/选牌/排行榜 jsonl 格式 |
| [docs/ARENA_RATINGS.md](docs/ARENA_RATINGS.md) | 竞技场评分文件 JSON 格式与导入/导出规范 |
| [docs/MAINTENANCE.md](docs/MAINTENANCE.md) | 客户端门禁、特征码、UE5 反射偏移、蓝图字节码解析与游戏更新排查 |
| [docs/GLOSSARY.md](docs/GLOSSARY.md) / [docs/CODEMAP.md](docs/CODEMAP.md) | 中文功能名与代码标识符对照表 / 自动生成的源码符号索引 |
| [docs/SIMULATOR.md](docs/SIMULATOR.md) | 离线对局模拟器调研与重放校验路线 |
| [docs/BACKLOG.md](docs/BACKLOG.md) | 需求池与已知问题追踪 |

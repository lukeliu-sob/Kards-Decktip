# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

KARDS（UE5 卡牌游戏）对局记牌器：Windows 单文件 C++ 程序，只读游戏进程内存，显示玩家在界面上本来就能看到的信息。
项目文档、注释和界面均为中文。

## 文档（改代码前按需读）

索引与“改动 → 先读”速查见 `docs/README.md`。文档里给的是符号名和代码分节注释（如 `// ---- tracker filter`），不是行号——用 Grep 定位。
改了结构体、文件格式或分节后同步更新对应文档（ctest `doc_anchors` 会检查文档引用的分节注释是否存在）。

**定位代码先用索引**：`python app_cpp/tools/codemap.py <符号片段或中文功能名>` 给出 `file:line`、行数与说明；
`--file <文件>` 看提纲（大文件先看提纲再按行读），`--long [N]` 列长函数。新功能起了新英文名就在 GLOSSARY.md 加一行；
`docs/CODEMAP.md` 随构建自动重新生成，和源码一起提交（CI 检查）。

| 文档 | 内容 |
| --- | --- |
| `docs/GLOSSARY.md` | 中文功能名 ↔ 标识符（需求是中文、代码是英文缩写，先查这里） |
| `docs/CODEMAP.md` | 生成的代码索引：各文件分节与全部符号 + 说明（不含行号） |
| `docs/ARCHITECTURE.md` | 代码地图：分节与关键符号、线程 / 锁 / 定时器、每帧数据流、主窗口与悬浮窗（各 `OVP_*` 窗清单、新增悬浮窗步骤）、常见改动落点、自检 |
| `docs/DATA_STRUCTURES.md` | `Snapshot` → `TrackerView` → `MatchTracker` / `MatchRecorder` → 界面汇总；**四套 side 下标约定**、牌区编码、卡牌 id 与卡名规则 |
| `docs/DATA_FORMATS.md` | **数据生成流水线**（第 0 节）、`data/*.json`、生成的 `.inc`、`--dump-card-data`、`live/snapshot.json`、`overlay.ini`、对局记录 jsonl |
| `docs/ARENA_RATINGS.md` | 竞技场评分文件格式；改 `arena_parse` / `arena_json` 时同步更新 |
| `docs/MAINTENANCE.md` | 读取层事实：门禁 / 特征码、非标准 FField 布局、偏移、枚举、对局字段语义、蓝图字节码候选池、预备模式 |
| `docs/SIMULATOR.md` | 离线对局模拟器（B-054）：边界、调研结论、路线、重放校验、里程碑 |
| `README.md` | 用户功能说明、命令行诊断参数表、对局记录事件定义；构建、需求与发版流程 |
| `docs/BACKLOG.md` / `CHANGELOG.md` | 需求池（`B-xxx`）/ 更新日志（顶部“未发布”段） |

## 构建与运行

```cmd
app_cpp\build.cmd [debug|test|package]   CMake 预设构建 → app_cpp\bin\KardsTip.exe（Debug 为 KardsTip_d.exe）
                                          test = 构建后 ctest；package = 再 cpack 出 dist\Kards-Decktip-V<版本>.zip
start.cmd [--demo]                        exe 不存在时先构建，再启动
app_cpp\bin\KardsTip.exe --demo           合成数据预览界面，不需要游戏
```

- **只用 `build.cmd` 构建**，不要在原路径直接跑 `cmake --preset`：它用 vswhere 找 vcvars64，并临时把仓库 subst 到 `K:\`
  （MSVC 输出受源码路径影响；Release 加 `/Brepro`，本地与 CI 的 exe SHA-256 相同）。中间文件在 `build/<preset>/`。
- `.cmd` 文件必须纯 ASCII、CRLF 换行（`.gitattributes` 固定）。
- 工具链锁定在 `toolchain.ini`（唯一来源；VS 2022 Build Tools 17.14 / MSVC 14.44 / SDK 10.0.26100.0），`build.cmd`、CMake、CI 都读它。
  **本机 VS 2022 不要单独更新**；升级步骤见 `toolchain.ini` 顶部注释与 README“构建”。改工具链相关代码时不要绕开这个文件另写版本号。
- 编译选项 `/MT /std:c++17 /utf-8 /W4 /WX /bigobj /DUNICODE`：`/WX` 下新代码不能留警告；`/bigobj` 是因为 `main.cpp` 单翻译单元节数超上限。
- CI（`.github/workflows/ci.yml`，windows-2022）：push / PR 跑 `build.cmd test` 并检查 `.inc` 已提交；`v*` tag 按锁定工具链严格构建、建草稿 Release。
  推送前先在本地跑 `build.cmd test`。

## 测试 / 诊断

没有单元测试框架。`build.cmd test` 跑 ctest：`filter_selftest`（信息隔离自检，`--filter-selftest`）、`arena_test`、`doc_anchors`、`codemap`。

```powershell
.\app_cpp\bin\KardsTip.exe --filter-selftest | Out-String
```

exe 是 GUI 子系统，终端不会等它结束——PowerShell 里必须加 `| Out-String`（cmd 用 `start /wait /b`）。
界面改动用 `--render-png` / `--render-overlay-png` 看效果、`--overlay-test` / `--arena-test` 验证交互；其余 `--diag-*` / `--attach-test` 需要游戏运行，参数表见 README“命令行诊断”。
新增命令行参数在 `app_cpp/src/cli.hpp` 里按 `wcscmp(argv[i], L"--xxx")` 加分支（放哪个函数见 ARCHITECTURE.md“加命令行参数”）；自检用例在 `src/selftest.hpp`。

## 数据

卡牌数据：`app_cpp/data/*.json` →（构建时 CMake 自动跑 `gen_data_inc.py`，需要 Python 3）→ `card_titles.inc` / `card_details.inc`。
`.inc` 是生成文件，勿手改，但要和 json 一起提交。各提取脚本的运行顺序、输入输出见 DATA_FORMATS.md 第 0 节；新增被 `gen_data_inc.py`
读取的 json 时同时加进 `CMakeLists.txt` 该自定义命令的 `DEPENDS`。读 `cards.db` 用只读 URI（`file:cards.db?mode=ro`）。

## 架构

- **`app_cpp/reader.hpp` — 读取层**：进程 → EXE 哈希比对 `kProfiles`（未知时特征码定位）→ FName / GObjects → 反射属性偏移 →
  `BP_GameState_Battle_C.AllCardsInBattle` 等，产出原始 `Snapshot`。KARDS 用**非标准 FField 布局**，改偏移前先读 MAINTENANCE.md 第 2 节。
- **`app_cpp/main.cpp` + `app_cpp/src/*.hpp` — 其余全部**（`main.cpp` 按顺序 include `src/*.hpp`，仍是单翻译单元）：卡牌数据查询（`zh_of` / `detail_of` / `gen_of`）→ `DeckWatch` →
  `make_tracker_view`（**信息隔离边界**）→ `MatchTracker`（跨帧记牌；实例 id `< 1000` 为开局套牌，`≥ 1000` 为局内生成，
  `id = 生成回合 × 1000 + 本回合序号`）→ `MatchRecorder`（`g_rec`，对局记录 jsonl）→ 竞技场评分 → `poll_loop`（250ms，经 `g_app` 加锁共享）→
  主窗口（GDI+ 自绘，七页 `g_page`：实时记牌 / 悬浮窗 / 竞技场 / 选牌记录 / 对局记录 / 对手卡组 / 统计）与游戏内悬浮窗（`namespace ov`，`g_ov[OVP_*]`）→ `wndproc` → 自检 / 命令行 → `wmain`。
  文件 ↔ 分节对照、窗口清单与改动落点见 ARCHITECTURE.md。

## 约束

- 只读内存，不调用游戏函数（`kProfiles` 里的 ProcessEvent RVA 等仅为记录）。
- 不得把玩家看不到的信息带出读取层：开发 / 随机 / 多选一得到的牌不泄露具体卡名，从隐藏区置顶的牌只显示“未知卡牌”+ 位置。
- 只有 `DeckWatch` 和 `make_tracker_view` 可以读原始 `Snapshot`；所有输出（窗口、`live/snapshot.json`、控制台、对局记录）都经过 `make_tracker_view`。
  改可见性逻辑要同步更新 `--filter-selftest` 用例。`Snapshot.ally_faction`、`damage` 等过滤后仍留在 `TrackerView.s` 里的字段含隐藏信息，用前先判断可见性。
- 对方完整卡组只在对局结束（`Snapshot.finished`）后由 `make_tracker_view` 给出（`TrackerView.opp_decklist`，来源 `DeckWatch.start_names`）；
  对局进行中不得进入任何输出（`opp_deck` 事件只在结束后写）。
- `LocalPlayerSide == NotAvailable`（不在对局）时不显示任何牌；不要遍历全部 `BaseCardObject`（菜单里有大量残留实例）。
- side 下标有四套编码（ESideEnum 1/2、左右下标 0/1、`local_side`、我 / 对方），`zones[1]` 不一定是对方——用 `v.mine` / `v.opp`。见 DATA_STRUCTURES.md 第 0 节。
- 回合显示一律按**完整回合**（双方各行动一次算一个回合），用 `turn_round(游戏回合)` 换算；`Snapshot.turn`、结构体与记录文件里的 `turn`
  都保持游戏回合，只在显示时换算。窄徽标写“T<回合>”，有空间时写“第 N 回合”。
- 界面文字只讲功能：不写进程号、刷新间隔、文件路径 / 文件名、内部字段名、卡牌 id 编码、判定原理、命令行参数、文档路径等（写进 README / docs）；
  结果不确定时写“推测 / 可能不准”，不解释怎么推的。
- 单翻译单元：`src/*.hpp` 只由 `main.cpp` 按顺序 include；定义只能被后面的代码（同文件靠后或后面的文件）使用，新函数放在第一个使用者之前。
- 计数器 / 悬浮窗解耦：每个新计数器或一类提示单独做成一个悬浮窗（新的 `OVP_*`），不塞进已有窗口；敌我两方的同类计数各一个窗；
  数据汇总函数也按计数器分开。步骤见 ARCHITECTURE.md“新增悬浮窗”。
- 悬浮窗样式只有三种（尺寸见 `namespace ov` 开头）：计数器 `ov_counter`、信息卡 `ov_card_begin`、列表面板 `ov_list_begin`。新窗选其一，不自画外框 / 标题栏。

## 版本号与发版

- 版本号在 `CMakeLists.txt` 的 `project(KardsTip VERSION x.y)` 与 `README.md` 顶部，两处不一致时 CMake 报错。
- 完成面向用户的功能 / 修复后，汇报时提示是否推进版本号并给出建议（如 V2.4 → V2.5）；用户同意后运行
  `python app_cpp/tools/bump_version.py <新版本>`（一起改 CMakeLists / README / CHANGELOG / BACKLOG），不要自行或手改版本号。
- 发版：`bump_version.py` → 本地 `build.cmd package` 并实测 → 提交 → 推送 `v*` tag → CI 建草稿 Release →
  核对 CI 运行摘要里 exe 的 SHA-256 与本地 `app_cpp\bin\KardsTip.exe` 一致（发布说明里不附哈希） → 由用户在 GitHub 上点发布（不要替用户发布）。

## 需求与更新日志

- 新需求 / 问题先在 `docs/BACKLOG.md` 末尾登记（编号顺延，状态“待办”）；开工改“进行中”。说明列只写一两句。
- 做完：BACKLOG 改“已完成”、完成版本填“未发布”，并在 `CHANGELOG.md`“未发布”段按“新增 / 改进 / 修复 / 开发”加一条，与代码改动同一个提交。
  只影响构建 / 文档 / 工具的改动归“开发”。

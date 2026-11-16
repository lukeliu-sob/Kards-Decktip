# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

KARDS（UE5 卡牌游戏）对局记牌器：Windows 单文件 C++ 程序，只读游戏进程内存，显示玩家在界面上本来就能看到的信息。
项目文档、注释和界面均为中文。

## 文档（改代码前按需读）

索引见 `docs/README.md`（按“要做什么”给出该读的文档）。

| 文档 | 内容 |
| --- | --- |
| `docs/ARCHITECTURE.md` | 代码地图：`main.cpp` 各分节与关键符号、线程 / 锁 / 定时器、每帧数据流、常见改动落点（加游戏字段、加命令行参数、改可见性、加输出字段）、自检的组织方式 |
| `docs/DATA_STRUCTURES.md` | `Snapshot` → `TrackerView` → `MatchTracker` / `MatchRecorder` → 界面汇总的字段与不变量；**四套 side 下标约定**、牌区编码、卡牌 id 与卡名规则 |
| `docs/ARENA_RATINGS.md` | 竞技场评分文件格式（导入 / 导出 / 本地保存同一格式）、稀有度张数上限、导入规则；改 `arena_parse` / `arena_json` 时同步更新 |
| `docs/DATA_FORMATS.md` | `data/*.json`、生成的 `.inc`、`--dump-card-data` 导出、`live/snapshot.json`（schema 3）、`overlay.ini`、对局记录 jsonl |
| `docs/MAINTENANCE.md` | 读取层事实：门禁 / 特征码、非标准 FField 布局、偏移、枚举、对局字段语义、蓝图字节码候选池、预备模式 |
| `README.md` | 用户视角的功能说明、命令行诊断参数表、对局记录事件定义；构建、需求与发版流程 |
| `docs/SIMULATOR.md` | 离线对局模拟器（B-054）：边界、调研结论（卡牌 / 核心规则都在蓝图字节码里、对局确定性）、路线、用对局记录做重放校验、里程碑 |
| `docs/BACKLOG.md` | 需求池（编号 `B-xxx`、优先级、状态、完成版本） |
| `CHANGELOG.md` | 更新日志（按版本记录面向用户的变化，顶部“未发布”段） |

文档里给的是符号名和代码分节注释（如 `// ---- tracker filter`），不是行号——用 Grep 定位。改了结构体、文件格式或分节后同步更新对应文档。

## 构建与运行

```cmd
app_cpp\build.cmd [debug|test|package]   CMake 预设构建 → app_cpp\bin\KardsTip.exe（Debug 为 KardsTip_d.exe）
                                          test = 构建后 ctest 跑 --filter-selftest；package = 再 cpack 出 dist\Kards-Decktip-V<版本>.zip
start.cmd [--demo]                        exe 不存在时先构建，再启动
app_cpp\bin\KardsTip.exe --demo       合成数据预览界面，不需要游戏
```

- 构建定义在仓库根 `CMakeLists.txt` / `CMakePresets.json`（Ninja，中间文件在 `build/<preset>/`）。`build.cmd` 只负责用 vswhere
  找 vcvars64 再调 `cmake --preset`；构建期间临时把仓库 subst 到 `K:\`（见下）。
- `.cmd` 文件必须保持纯 ASCII（cmd.exe 按 OEM 代码页解析）。
- 工具链锁定在 `toolchain.ini`（唯一来源，纯 ASCII；VS 2022 Build Tools 17.14.45 / MSVC 14.44 / cl 19.44.35230 / SDK 10.0.26100.0），
  `build.cmd`、CMake、CI 都读它；cl 补丁号不符时 CMake 只警告（`KARDS_STRICT_TOOLCHAIN=1` 时报错）。Release 加 `/Brepro`，且 `build.cmd` 构建时把仓库 `subst` 到 `K:\`
  （MSVC 输出受源码路径长度影响），本地与 CI 的 exe SHA-256 相同。只用 `build.cmd` 构建，不要在原路径直接跑 `cmake --preset`。
- **本机 VS 2022 不要单独更新**（17.14 约两周一个服务更新，cl 补丁号会变）。升级工具链：本地更新 VS 2022 → `build.cmd` 看 CMake 打印的 cl 版本 →
  改 `toolchain.ini` 的 `VS_VERSION` / `VS_BUILD` / `CL_VERSION` / `VS_BOOTSTRAPPER`（固定版本安装程序见微软 VS 2022 发布历史页）→
  手动“发版预演”确认 CI 哈希与本地一致 → 提交。改工具链相关代码时不要绕开这个文件另写版本号。
- CI：`.github/workflows/ci.yml`（windows-2022，带 VS 2022；windows-2025 已是 VS 2026）。push / PR 用镜像工具链跑 `build.cmd test` 并检查 `.inc` 已提交；`v*` tag
  （或手动“发版预演”）按 `toolchain.ini` 装锁定版本 Build Tools，严格模式 `build.cmd package`，tag 时建草稿 Release。
  推送前先在本地跑 `build.cmd test`。
- 编译选项：`/MT /std:c++17 /utf-8 /W4 /WX /bigobj /DUNICODE`，链接 `/subsystem:windows /entry:wmainCRTStartup`。`/WX`：新代码不能留警告。
  `/bigobj`：`main.cpp` 单翻译单元的节数超过 COFF 默认上限（C1128），Debug / Release 都要。
- `.cmd` 用 CRLF（`.gitattributes` 固定）；cmd.exe 在 LF 下解析 `goto` 标签不可靠。

## 测试 / 诊断

没有单元测试框架。唯一不依赖游戏的测试是过滤自检（验证隐藏信息不进入视图），已注册为 ctest 测试：

```powershell
app_cpp\build.cmd test                                     # 构建 + ctest（失败时打印输出）
.\app_cpp\bin\KardsTip.exe --filter-selftest | Out-String   # 直接运行看全部输出
```

exe 是 GUI 子系统，终端不会等它结束——PowerShell 里必须加 `| Out-String`（cmd 用 `start /wait /b`），否则看不到输出。
其余 `--diag-*` / `--attach-test` 需要游戏在运行，参数表见 README“命令行诊断”。新增命令行参数在 `main.cpp` 的 `wmain` 里按 `wcscmp(argv[i], L"--xxx")` 分支添加。

## 数据生成流水线

```
assets/db/cards.db + ../../kards-reverse（仓库外）
   └─ python app_cpp/tools/extract_card_details.py   （一次性，结果已提交）
        → data/card_details.json, data/generators.json（底稿：卡面指定 / 预报 / 规则说明）
游戏运行中：KardsTip.exe --dump-card-data app_cpp/live/card_data.json（卡牌类默认对象 + 蓝图字节码）
   └─ python app_cpp/tools/extract_generators.py     （一次性，结果已提交；在上一步之后运行）
        → data/generators.json（开发 / 随机 / 三选一候选池按游戏字节码规则生成，含预备模式额外候选 rcands，见 MAINTENANCE.md 第 6 节）
          data/reserved.json（reserved 卡名，记牌器据此判断预备模式）
          data/converters.json（调用 ConvertCard 的卡：转换结果 / 落点，转换来的牌归执行转换的卡）
          并用游戏数值校正 data/card_details.json 的费用 / 攻防（底稿来自 cards.db，可能落后于平衡更新）
   └─ python app_cpp/tools/extract_unit_pool.py      （一次性，结果已提交）
        → data/unit_pool.json（单位卡池 + 乌拉尔类来源卡：乌拉尔工厂 / 红色旗帜 / 改装 / 同仇敌忾的目标与候选规则，运行时按目标过滤）
游戏运行中（收藏界面只勾“竞技场卡池”）：KardsTip.exe --dump-draft-pool app_cpp/live/draft_pool_game.json（开发端发版前运行一次）
assets/arena_pool.json（竞技场卡池名单，中文卡名 + 内部名）+ 上面的 card_data.json
   └─ python app_cpp/tools/extract_hq_nations.py      （一次性，结果已提交；在 --dump-card-data 之后）
        → data/hq_nations.json（总部卡 → 国家，竞技场选牌提示的国家评分用）
../kards/data/cards.db（仓库外，kards 卡牌库：card_rotation.game_id → cards.import_id）
   └─ python app_cpp/tools/extract_import_ids.py     （新扩展上线后重跑，结果已提交）
        → data/import_ids.json（游戏内部名 → 2 字符卡组代码标识，对局记录页“复制代码”用；格式见 DATA_FORMATS.md）
   └─ python app_cpp/tools/build_draft_pool.py [--from-game app_cpp/live/draft_pool_game.json]
                                                     （卡池更新时运行，结果已提交；--from-game 先按游戏导出重写 arena_pool.json；对不上时报错不写）
        → data/draft_pool.json（按内部名；游戏里核对用 KardsTip.exe --diag-draft-pool）
data/card_aliases.json（手工维护：游戏现名 → 数据里的旧 id，现名沿用旧 id 的详情）
data/cards.json + 上面两个 json
   └─ python app_cpp/gen_data_inc.py
        → card_titles.inc, card_details.inc   （生成文件，已提交，勿手改）
assets/cards_by_set/*.avif + assets/db/cards.db
   └─ python app_cpp/tools/fill_card_art.py  （一次性，只补缺失）→ assets/cards/*.png
```

构建时 CMake 按依赖自动运行 `gen_data_inc.py`（`data/*.json` 或脚本比 `.inc` 新就重新生成，需要 Python 3）；生成的 `.inc` 要一起提交。
新增被 `gen_data_inc.py` 读取的 json 时，同时加进 `CMakeLists.txt` 里该自定义命令的 `DEPENDS`。
各文件的字段定义见 `docs/DATA_FORMATS.md`。`data/sources.json` 是遗留文件，没有代码读取它。
读 `cards.db` 要用只读 URI（`file:cards.db?mode=ro`），避免生成 WAL 附属文件。

## 架构

两个源文件，分层明确（完整代码地图见 `docs/ARCHITECTURE.md`，结构体字段见 `docs/DATA_STRUCTURES.md`）：

- **`app_cpp/reader.hpp` — 读取层**。进程枚举 → `OpenProcess` → 磁盘 EXE 的 SHA-256 与 `kProfiles` 比对（未知哈希时走 `locate_by_signature()` 特征码定位 GObjects / FNamePool）→ FName / GObjects → 运行时反射属性偏移（常量兜底）→ `BP_Logic_C.GameStateRef` → `BP_GameState_Battle_C.AllCardsInBattle` TMap，产出原始 `Snapshot`。KARDS 用的是**非标准 FField 布局**，偏移改动前先读 MAINTENANCE.md 第 2 节。
- **`app_cpp/main.cpp` — 其余全部**，大致顺序：
  1. 卡牌数据查询（`zh_of` / `detail_of` / `gen_of`，来自 `.inc`；`detail_fuzzy` 做拼写容错）。
  2. `DeckWatch`：逐帧比对牌库 id 数组，识别置顶 / 洗入、牌库顶方向。
  3. `make_tracker_view`：**信息隔离边界**。原始 `Snapshot` 包含隐藏信息（对方手牌、牌库顺序），所有输出（窗口、`live/snapshot.json`、控制台）都必须经过它。改动可见性逻辑时要同步更新 `--filter-selftest` 的用例。
  4. `MatchTracker`：跨帧状态——对方已出牌汇总、来源（套牌 / 衍生）、衍生牌归因（`GenHint`）。核心规则：卡牌实例 id `< 1000` 为开局套牌；`≥ 1000` 为局内生成，`id = 生成回合 × 1000 + 本回合序号`（双方共用计数）。
  5. `poll_loop`：后台线程，250ms 轮询读取并写 `snapshot.json`；与 UI 线程通过全局 `AppState g_app`（带 mutex）共享。
  6. `namespace ui` + `draw` + `wndproc`：GDI+ 自绘的无边框窗口（逻辑坐标 × `g_scale` DPI 缩放、面板滚动、卡牌详情栈）。`opp_deck_summary` / `opp_hand_slots` 是主窗口与叠加层共用的汇总。
  6b. 游戏内悬浮窗（`namespace ov`，`g_ov[OVP_*]`，`OvPanelId`）：多个独立分层窗口（`UpdateLayeredWindow`，预乘 ARGB，`WS_EX_NOACTIVATE` 不抢焦点）。流程：`ov_collect`（加锁拷出 `OvData`）→ `ov_layout`（按游戏客户区算各窗屏幕矩形；位置 `fx/fy` 与牌库窗高度 `fh` 均为客户区比例，<0 = 默认）→ `ov_paint`（各窗自己的 DIB）→ `ov_present`。`overlay_tick(true)` 由主窗口定时器 1（数据刷新）调用，`overlay_tick(false)` 由定时器 2（50ms，只跟随位置）调用。交互在 `overlay_proc`（拖标题移动 / 拖底边调高 / 滚轮 / 拖滚动条 / 双击复位 / 单击卡牌 / 标题栏“–”最小化成胶囊条 `ov_paint_mini`，单击还原），状态存 `live/overlay.ini`（`fx fy fh`，只存前 `OVP_SAVED` 个窗；另有每窗 `<窗>_state` = `OvWin::enabled minimized`）。主窗口侧栏的页面 `g_page`（`PAGE_LIVE` / `PAGE_OVERLAY` / `PAGE_ARENA` / `PAGE_HISTORY`；对局记录页 `draw_history_page` 读 `live/matches/*.jsonl`（`hist_parse` / `hist_scan`，`// ---- 对局记录页`），交互同在 `--arena-test` 里验证；竞技场页 `draw_arena_page` 给竞技场卡池逐张评分，数据在 `// ---- arena ratings`（`g_arena` = 当前评分方案；用户方案 `live/arena/<方案名>.json`，内置只读方案 `assets/arena_ratings/*.json`，当前方案记在 `live/arena.ini`），交互用 `--arena-test` 验证）：悬浮窗页 `draw_overlay_page` 给总开关，以及左侧分类栏（`kOvCats`，当前分类 `g_ov_cat`，按钮 `BTN_OVCAT0`）+ 右侧该类各窗的开关 / 最小化 / 复位；新增悬浮窗要同时加进 `OV_KEY`、窗口标题、`items` 与某个 `kOvCats` 分类，按钮在 `overlay_page_button` 处理。第四个窗 `OVP_DETAIL` 是点击卡牌弹出的详情（`g_ov_detail` 栈，点击区由各窗绘制时写入 `OvWin::clicks`，`ov_click_apply` 处理，内容高度由 `ov_detail_measure` 预先量好）。对方牌库窗顶部只有盟国计数（`opp_ally_info`）；炸槽计数（`OVP_SLOTS`，默认关闭）、场攻（`OVP_ATK_MY/OPP`，`board_threat`）、疲劳（`OVP_FAT_MY/OPP`，`Snapshot.fatigue`）、起义（`OVP_UPRISING`，`uprising_info`）与七十三联队（`OVP_D73_MY/OPP`，`deathrattle_summary`，高度由 `ov_d73_measure` 量）、上一个阵亡（`OVP_LAST_MY/OPP`，`last_dead_info`）、乌拉尔类卡牌（`OVP_UPGRADE`，`upgrade_info`，高度由 `ov_upgrade_measure` 量）、坟场（`OVP_GRAVE_MY/OPP`，`grave_info`，跨帧位置记录在 `MatchTracker::track_grave`；可拖底边调高，`fh` 同牌库窗）、反制提示（`OVP_COUNTER`，`counter_info`：我方回合、对方剩余指挥点够触发的反制，减费按 `opp_hand_mods` / `opp_deck_mods`，本回合按操作排除见 `MatchTracker::track_counter_turn` / `kCmRules`，实验性，次级开关 `g_cm_exclude`）、竞技场选牌提示（`OVP_DRAFT`，`draft_hint`：每张候选卡上方一个标签，每行“方案名：分数”，位置由读取层按相机投影卡牌得到（`DraftOption.cx/cy/w/h`），选总部那一轮给国家评分；只在不在对局、读到选牌界面 `Snapshot.draft` 时显示）（后几个相关时才显示）都是独立小窗，数据都在 `ov_collect` 里算进 `OvData`。1920×1080 设计坐标 × `ov::ZOOM` 等比缩放；卡图用 `card_tile(..., scale=g_ov_k)`。改动后用 `--render-overlay-png`（default / custom）看效果、`--overlay-test` 验证真实窗口与交互。
  5b. `MatchRecorder`（全局 `g_rec`）：逐帧比较已过滤视图，写 `live/matches/*.jsonl`；只在轮询线程持 `g_app.mtx` 时使用。
  7. `wmain`：解析诊断参数，否则启动窗口。`--filter-selftest` 的用例就地写在这个分支里（`check(bool, "描述")`，按 `// ---- 主题 ----` 分段）。

## 约束

- 只读内存，不调用游戏函数（`kProfiles` 里的 ProcessEvent RVA 等仅为记录）。
- 不得把玩家看不到的信息带出读取层：开发 / 随机 / 多选一得到的牌不泄露具体卡名，从隐藏区置顶的牌只显示“未知卡牌”+ 位置。
- 对方完整卡组只在对局结束（`Snapshot.finished`，游戏此时可复制对方卡组）后由 `make_tracker_view` 给出（`TrackerView.opp_decklist`，
  来源 `DeckWatch.start_names`）；对局进行中不得进入任何输出（界面、`snapshot.json`、对局记录——`opp_deck` 事件只在结束后写）。
- 回合显示：界面（主窗口、悬浮窗、对局记录页）上的回合数一律按**完整回合**——双方各行动一次算一个回合，用 `turn_round(游戏回合)`
  换算（游戏回合 1、2 → 第 1 回合）。`Snapshot.turn`、各结构体里的 `turn`、对局记录文件里的 `turn` 都保持游戏回合计数，只在显示时换算；
  新增显示回合的地方不要直接输出游戏回合。窄徽标写“T<回合>”，有空间时写“第 N 回合”。
- 界面文字只讲功能：页面说明、悬停提示、状态与提示信息不写技术实现细节（进程号、刷新间隔、文件路径 / 文件名、内部字段名、
  卡牌 id 编码、判定 / 推断原理、命令行参数、开发文档路径等）；这些写进 README / docs。判断结果不确定时写“推测 / 可能不准”即可，不解释怎么推的。
- `LocalPlayerSide == NotAvailable`（不在对局）时不显示任何牌；不要遍历全部 `BaseCardObject`（菜单里有大量残留实例）。
- 只有 `DeckWatch` 和 `make_tracker_view` 可以读原始 `Snapshot`；`Snapshot.ally_faction`、`damage` 等过滤后仍留在 `TrackerView.s` 里的字段含隐藏信息，用前先判断可见性。
- side 下标有四套编码（ESideEnum 1/2、左右下标 0/1、`local_side`、我 / 对方），`zones[1]` 不一定是对方——用 `v.mine` / `v.opp`。见 `docs/DATA_STRUCTURES.md` 第 0 节。
- 单翻译单元：`main.cpp` 里的定义只能被后面的代码使用，新函数放在第一个使用者之前。
- 计数器 / 悬浮窗解耦：每新增一个计数器或一类提示，都单独做成一个悬浮窗（新的 `OVP_*`），不要塞进已有的悬浮窗或计数器
  （不加第二行、不并进牌库窗 / 场攻窗等）；敌我两方的同类计数也各自一个窗（如 `OVP_ATK_MY` / `OVP_ATK_OPP`）。
  新窗要能单独开关、移动、复位，同时加进 `OV_KEY`、窗口标题、设置页 `items` 和某个 `kOvCats` 分类，并在 `--overlay-test` 里检查默认位置。
  数据汇总函数（如 `uprising_info` / `deathrattle_summary`）也按计数器分开，不共用一个结构体。
- 悬浮窗样式只有三种（尺寸见 `namespace ov` 开头）：计数器（单行数值，`ov_counter`，`COUNTER_W/H`）、信息卡（小标题栏 + 内容，
  `ov_card_begin`，`PANEL_W`）、列表面板（大标题栏 + 可滚动列表 + 底边调高，`ov_list_begin`，`PANEL_W`）。新窗选其一，不自画外框 / 标题栏。

## 版本号

- 当前版本写在两处：`CMakeLists.txt` 的 `project(KardsTip VERSION x.y)`（生成 `app_version.h` → `main.cpp` 的 `APP_VERSION`，侧栏底部显示）
  和 `README.md` 顶部“当前版本”；两处不一致时 CMake 配置直接报错。发布包用 `app_cpp\build.cmd package` 生成 `dist\Kards-Decktip-V2.x.zip`。
- 完成一项面向用户的功能 / 修复后，汇报时提示用户是否推进版本号（如 V2.4 → V2.5），给出建议的新版本号；用户同意后再
  运行 `python app_cpp/tools/bump_version.py <新版本>`（一起改 CMakeLists / README / CHANGELOG / BACKLOG），不要自行改版本号，也不要手改这几处。
- 发版流程：`bump_version.py` → 本地 `build.cmd package` 并实测 → 提交 → 推送 `v*` tag → CI 建草稿 Release →
  核对草稿里的 exe SHA-256 与本地测过的 `app_cpp\bin\KardsTip.exe` 一致 → 由用户在 GitHub 上点发布（不要替用户发布）。

## 需求与更新日志

- 用户提出新需求 / 报告问题时，先在 `docs/BACKLOG.md` 末尾登记一行（编号顺延，状态“待办”）；开工改“进行中”。
- 做完：BACKLOG 该行改“已完成”、完成版本填“未发布”，并在 `CHANGELOG.md`“未发布”段按“新增 / 改进 / 修复 / 开发”加一条；
  与代码改动放在同一个提交里。只影响构建 / 文档 / 工具的改动归“开发”。

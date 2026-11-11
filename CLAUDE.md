# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

KARDS（UE5 卡牌游戏）对局记牌器：Windows 单文件 C++ 程序，只读游戏进程内存，显示玩家在界面上本来就能看到的信息。
项目文档、注释和界面均为中文。功能细节见 `README.md`，读取层的偏移 / 布局 / 特征码等事实见 `docs/MAINTENANCE.md`。

## 构建与运行

```cmd
app_cpp\build.cmd                         MSVC 构建 → app_cpp\bin\KardsReplica.exe（单个翻译单元 main.cpp）
start.cmd [--demo]                        exe 不存在时先构建，再启动
app_cpp\bin\KardsReplica.exe --demo       合成数据预览界面，不需要游戏
```

- `build.cmd` 写死了 vcvars64 路径（VS 18 BuildTools），装在别处要改 `VCVARS`。
- `.cmd` 文件必须保持纯 ASCII（cmd.exe 按 OEM 代码页解析）。
- 编译选项：`/MT /std:c++17 /utf-8 /DUNICODE`，链接 `/subsystem:windows /entry:wmainCRTStartup`。没有 CMake / 工程文件。

## 测试 / 诊断

没有单元测试框架。唯一不依赖游戏的测试是过滤自检（验证隐藏信息不进入视图）：

```powershell
.\app_cpp\bin\KardsReplica.exe --filter-selftest | Out-String
```

exe 是 GUI 子系统，终端不会等它结束——PowerShell 里必须加 `| Out-String`（cmd 用 `start /wait /b`），否则看不到输出。
其余 `--diag-*` / `--attach-test` 需要游戏在运行，参数表见 README“命令行诊断”。新增命令行参数在 `main.cpp` 的 `wmain` 里按 `wcscmp(argv[i], L"--xxx")` 分支添加。

## 数据生成流水线

```
assets/db/cards.db + ../../kards-reverse（仓库外）
   └─ python app_cpp/tools/extract_card_details.py   （一次性，结果已提交）
        → data/card_details.json, data/generators.json（底稿：卡面指定 / 预报 / 规则说明）
游戏运行中：KardsReplica.exe --dump-card-data app_cpp/live/card_data.json（卡牌类默认对象 + 蓝图字节码）
   └─ python app_cpp/tools/extract_generators.py     （一次性，结果已提交；在上一步之后运行）
        → data/generators.json（开发 / 随机 / 三选一候选池按游戏字节码规则生成，含预备模式额外候选 rcands，见 MAINTENANCE.md 第 6 节）
          data/reserved.json（reserved 卡名，记牌器据此判断预备模式）
data/cards.json + 上面两个 json
   └─ python app_cpp/gen_data_inc.py
        → card_titles.inc, card_details.inc   （生成文件，已提交，勿手改）
assets/cards_by_set/*.avif + assets/db/cards.db
   └─ python app_cpp/tools/fill_card_art.py  （一次性，只补缺失）→ assets/cards/*.png
```

`build.cmd` 只在 `.inc` **不存在**时才调用 `gen_data_inc.py`；改了 `data/*.json` 后必须手动重新运行 `python gen_data_inc.py` 再构建。
读 `cards.db` 要用只读 URI（`file:cards.db?mode=ro`），避免生成 WAL 附属文件。

## 架构

两个源文件，分层明确：

- **`app_cpp/reader.hpp` — 读取层**。进程枚举 → `OpenProcess` → 磁盘 EXE 的 SHA-256 与 `kProfiles` 比对（未知哈希时走 `locate_by_signature()` 特征码定位 GObjects / FNamePool）→ FName / GObjects → 运行时反射属性偏移（常量兜底）→ `BP_Logic_C.GameStateRef` → `BP_GameState_Battle_C.AllCardsInBattle` TMap，产出原始 `Snapshot`。KARDS 用的是**非标准 FField 布局**，偏移改动前先读 MAINTENANCE.md 第 2 节。
- **`app_cpp/main.cpp` — 其余全部**，大致顺序：
  1. 卡牌数据查询（`zh_of` / `detail_of` / `gen_of`，来自 `.inc`；`detail_fuzzy` 做拼写容错）。
  2. `DeckWatch`：逐帧比对牌库 id 数组，识别置顶 / 洗入、牌库顶方向。
  3. `make_tracker_view`：**信息隔离边界**。原始 `Snapshot` 包含隐藏信息（对方手牌、牌库顺序），所有输出（窗口、`live/snapshot.json`、控制台）都必须经过它。改动可见性逻辑时要同步更新 `--filter-selftest` 的用例。
  4. `MatchTracker`：跨帧状态——对方已出牌汇总、来源（套牌 / 衍生）、衍生牌归因（`GenHint`）。核心规则：卡牌实例 id `< 1000` 为开局套牌；`≥ 1000` 为局内生成，`id = 生成回合 × 1000 + 本回合序号`（双方共用计数）。
  5. `poll_loop`：后台线程，250ms 轮询读取并写 `snapshot.json`；与 UI 线程通过全局 `AppState g`（带 mutex）共享。
  6. `namespace ui` + `draw` + `wndproc`：GDI+ 自绘的无边框窗口（逻辑坐标 × `g_scale` DPI 缩放、面板滚动、卡牌详情栈）。`opp_deck_summary` / `opp_hand_slots` 是主窗口与叠加层共用的汇总。
  6b. 游戏内悬浮窗（`namespace ov`，`g_ov[OVP_HAND/OVP_MY/OVP_OPP]`）：三个独立分层窗口（`UpdateLayeredWindow`，预乘 ARGB，`WS_EX_NOACTIVATE` 不抢焦点）。流程：`ov_collect`（加锁拷出 `OvData`）→ `ov_layout`（按游戏客户区算各窗屏幕矩形；位置 `fx/fy` 与牌库窗高度 `fh` 均为客户区比例，<0 = 默认）→ `ov_paint`（各窗自己的 DIB）→ `ov_present`。`overlay_tick(true)` 由主窗口定时器 1（数据刷新）调用，`overlay_tick(false)` 由定时器 2（50ms，只跟随位置）调用。交互在 `overlay_proc`（拖标题移动 / 拖底边调高 / 滚轮 / 拖滚动条 / 双击复位 / 单击卡牌 / 标题栏“–”最小化成胶囊条 `ov_paint_mini`，单击还原），状态存 `live/overlay.ini`（`fx fy fh`，只存前 `OVP_SAVED` 个窗；另有每窗 `<窗>_state` = `OvWin::enabled minimized`）。主窗口侧栏的页面 `g_page`（`PAGE_LIVE` / `PAGE_OVERLAY`）：悬浮窗页 `draw_overlay_page` 给总开关与各窗开关 / 最小化 / 复位，按钮在 `overlay_page_button` 处理。第四个窗 `OVP_DETAIL` 是点击卡牌弹出的详情（`g_ov_detail` 栈，点击区由各窗绘制时写入 `OvWin::clicks`，`ov_click_apply` 处理，内容高度由 `ov_detail_measure` 预先量好）。对方牌库窗顶部只有盟国计数（`opp_ally_info`）；炸槽计数（`OVP_SLOTS`，默认关闭）与场攻（`OVP_ATK_MY/OPP`，`board_threat`）是独立小窗，数据都在 `ov_collect` 里算进 `OvData`。1920×1080 设计坐标 × `ov::ZOOM` 等比缩放；卡图用 `card_tile(..., scale=g_ov_k)`。改动后用 `--render-overlay-png`（default / custom）看效果、`--overlay-test` 验证真实窗口与交互。
  7. `wmain`：解析诊断参数，否则启动窗口。

## 约束

- 只读内存，不调用游戏函数（`kProfiles` 里的 ProcessEvent RVA 等仅为记录）。
- 不得把玩家看不到的信息带出读取层：开发 / 随机 / 多选一得到的牌不泄露具体卡名，从隐藏区置顶的牌只显示“未知卡牌”+ 位置。
- `LocalPlayerSide == NotAvailable`（不在对局）时不显示任何牌；不要遍历全部 `BaseCardObject`（菜单里有大量残留实例）。

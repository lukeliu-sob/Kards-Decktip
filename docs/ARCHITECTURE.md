# 代码地图

这份文档面向要改代码的人（包括 agent），说明每个功能写在哪、数据怎么流动、常见改动落在哪里。
读取层的内存事实（偏移、布局、特征码）不在这里，见 [MAINTENANCE.md](MAINTENANCE.md)；
结构体字段见 [DATA_STRUCTURES.md](DATA_STRUCTURES.md)；文件格式见 [DATA_FORMATS.md](DATA_FORMATS.md)。

> 行号会漂移。下文给的是**符号名**和代码里的**分节注释**（形如 `// ---- tracker filter`），用 Grep 定位。
> 要 `file:line`：`python app_cpp/tools/codemap.py <符号或中文功能名>`；全部符号的生成清单见 [CODEMAP.md](CODEMAP.md)，
> 中文功能名 ↔ 标识符见 [GLOSSARY.md](GLOSSARY.md)。

## 1. 文件一览

```
app_cpp/
  reader.hpp            读取层（namespace kards）。只依赖 Win32 + bcrypt，不含任何界面 / 记牌逻辑
  main.cpp              文件头、#include、全局常量；按顺序 include src/*.hpp；init_data_dirs、wmain
  src/                  其余全部，按分节拆成多个文件，由 main.cpp 按下表顺序 include（见下方说明）
  card_titles.inc       生成：kCardTitles[]（内部名 → 中文名），main.cpp 直接 #include
  card_details.inc      生成：kCardDetails[] / kCardKeys[] / kCardGens[] / kReservedCards[] / kPoolUnits[] / kUpgradeSources[]
  gen_data_inc.py       data/*.json → 两个 .inc
  build.cmd             构建入口：vswhere 定位 MSVC → cmake --preset（定义在仓库根 CMakeLists.txt / CMakePresets.json）
  app_version.h.in      版本号模板，CMake 生成 build/<preset>/generated/app_version.h
  tools/                Python 工具（运行顺序见 DATA_FORMATS.md 第 0 节）
    数据提取（一次性，结果已提交，构建不需要）：
    extract_card_details.py   cards.db + kards-reverse → card_details.json / generators.json 底稿
    extract_generators.py     card_data.json（游戏导出）→ 校正 card_details.json 数值、改写 generators.json、写 reserved.json / converters.json
    extract_unit_pool.py      card_data.json → unit_pool.json（单位卡池 + 乌拉尔类来源卡的目标 / 候选规则 + 卡池里的反制）
    extract_hq_nations.py     card_data.json → hq_nations.json（总部卡 → 国家）
    extract_import_ids.py     ../kards/data/cards.db → import_ids.json（卡组代码标识）
    build_draft_pool.py       assets/arena_pool.json + card_data.json → draft_pool.json（竞技场卡池，中文卡名 → 内部名）
    kismet.py                 UE5 蓝图字节码（EExprToken）反汇编
    kismet_pools.py           解释 GetAllActiveStaticCards 循环体，算候选池（PoolFinder / spawn_info）
    fill_card_art.py          网站卡面 AVIF → assets/cards/*.png（只补缺失）
    sim_api_survey.py         模拟器调研（B-054）：卡牌蓝图调用的游戏接口统计
    构建 / 测试 / 发版：
    check_doc_anchors.py      ctest doc_anchors：文档引用的分节注释在源码里存在
    codemap.py                代码索引：查询符号的 file:line / 文件提纲 / 长函数；构建时生成 docs/CODEMAP.md（ctest codemap）
    bump_version.py           推进版本号；release_notes.py（CI 取 CHANGELOG 段落）；cpack_post.cmake + zip_add_guide.py（打包后处理）
    gen_test_ratings.py       测试用竞技场评分方案
  data/                 输入数据（见 DATA_FORMATS.md 第 1 节）
  assets/cards/         运行时卡图 <内部名>.png，128×128
  live/                 运行时输出（snapshot.json、overlay.ini、matches/、card_data.json），不入库
```

**单翻译单元**：`src/*.hpp` 不单独编译，`main.cpp` 按下表顺序 `#include`，整体仍是一个翻译单元。
**后面的文件可以用前面的定义，反之不行**；新加的函数 / 结构体放在第一个使用者所在的文件里（在它之前），或更靠前的文件里，
必要时加前置声明。新增文件时在 `main.cpp` 的 include 列表里按依赖顺序插入，并补进下表。

| 顺序 | 文件 | 分节注释 / 内容 |
| --- | --- | --- |
| 1 | `util.hpp` | `// ---- utilities`：卡牌数据查询、id 规则、字符串编码 |
| 2 | `tracker_view.hpp` | `// ---- tracker filter`：`DeckWatch`、`make_tracker_view`（信息隔离边界） |
| 3 | `match_tracker.hpp` | `// ---- match tracker`：`MatchTracker`（含亡计解析、改费规则、反制时机表） |
| 4 | `snapshot_io.hpp` | `// ---- states`、`// ---- snapshot io`：`g_app`、`write_snapshot` |
| 5 | `deck_book.hpp` | `// ---- deck book`：我方卡组本 `DeckBook` / `g_decks`（全部套牌缓存、按卡牌内容认出套牌，B-078）；`live\decks.json` 的读写在 `poll.hpp` 的 `// ---- deck book io` |
| 6 | `recorder.hpp` | `// ---- match recorder`：`MatchRecorder` / `g_rec` |
| 7 | `demo.hpp` | `fill_demo`（`--demo` 合成数据） |
| 8 | `arena.hpp` | `// ---- arena ratings`：竞技场评分、选牌提示、评分方案 |
| 9 | `draft_record.hpp` | `// ---- draft recorder`：竞技场选牌记录 `DraftRecorder` / `g_draft_rec`、记录解析 `draft_parse`（B-077） |
| 10 | `opp_decks.hpp` | `// ---- opp deck book`：对手卡组 `OppDeck` / `OppDeckBook` / `g_opp`、卡组代码解析 `oppdeck_parse`、`live/opp_decks.json` 读写、对局结束清除 `oppdeck_poll`（B-089） |
| 10 | `board_log.hpp` | `// ---- leaderboard log`：排行榜记录 `LeaderLog` / `g_lb_log`、记录行解析 `board_parse_line`（B-076） |
| 11 | `poll.hpp` | `// ---- poll thread`：`poll_loop` |
| 12 | `ui_base.hpp` | `// ---- rendering`、`// ---- UI 风格`、`// ---- 面板滚动`：绘图原语、卡牌详情层 |
| 13 | `main_view.hpp` | `// ---- 主窗口 / 游戏内叠加层共用的汇总`：共用汇总、主窗口绘制 `draw`、`save_png` |
| 14 | `counters.hpp` | `// ---- 局内计数（悬浮窗用）`：盟国 / 场攻 / 起义 / 七十三联队 / 上一个阵亡 / 隐蔽 / 乌拉尔类 / 反制提示 / 坟场汇总 |
| 15 | `overlay.hpp` | `// ---- 游戏内悬浮窗`：`namespace ov` 与各悬浮窗 |
| 16 | `page_overlay.hpp` | `// ---- 主窗口“悬浮窗”页` |
| 17 | `page_arena.hpp` | `// ---- 主窗口“竞技场”页`；末尾 `// ---- 主窗口命中测试`（`button_at` / `logical`） |
| 18 | `page_history.hpp` | `// ---- 对局记录页（B-039）`（含战报 `hist_report`，B-038） |
| 19 | `page_draft.hpp` | `// ---- 主窗口“选牌记录”页（B-077）` |
| 20 | `page_oppdeck.hpp` | `// ---- 主窗口“对手卡组”页（B-089）` |
| 20 | `page_stats.hpp` | `// ---- 主窗口“统计”页（B-069）`（含排行榜，B-076） |
| 21 | `wndproc.hpp` | `// ---- wndproc` |
| 22 | `selftest.hpp` | `// ---- filter selftest`：`run_filter_selftest` |
| 23 | `cli.hpp` | `// ---- command line`：`run_cli_console` / `run_cli_gdi`（诊断与测试命令行） |

`main.cpp` 里 `init_data_dirs` 位于 `wndproc.hpp` 之后、`selftest.hpp` 之前，再往后是 `wmain`。

## 2. 分层与信息隔离

```
        游戏进程内存
             │  ReadProcessMemory（只读）
             ▼
 reader.hpp  Reader::take_snapshot()  ──►  Snapshot（原始，含隐藏信息：对方手牌卡名、牌库顺序…）
             │
             ├──►  DeckWatch::observe(raw)        只看原始牌库 id 数组，向下游只给“牌库顶方向 + 置顶 / 洗入记录”
             ▼
 main.cpp    make_tracker_view(raw, top, &watch) ══ 信息隔离边界 ══►  TrackerView（已过滤）
             │
             ├──►  MatchTracker::update(view)     跨帧记忆：对方已出牌、已知牌、衍生牌归因、预备模式
             ├──►  MatchRecorder::update(view, tracker)   live/matches/*.jsonl
             ├──►  DraftRecorder::update(view) / LeaderLog::update(view)   live/drafts/*.jsonl / live/leaderboards/*.jsonl
             ├──►  write_snapshot()               live/snapshot.json
             └──►  draw() / ov_collect()          主窗口 / 悬浮窗（经 opp_deck_summary / opp_hand_slots / group_hand）
```

规则：

- **只有** `DeckWatch` 和 `make_tracker_view` 可以读原始 `Snapshot`。其他代码只拿 `TrackerView` 和 `MatchTracker`。
- `TrackerView.s` 也是 `Snapshot` 类型，但已经过滤（对方手牌 / 牌库区被清空，我方牌库排序并抹掉 slot）。
  看到 `v.s.zones[...]` 时它是安全的；看到参数叫 `raw` 的才是原始快照。
- 改动可见性（任何“对方的某张牌现在是否可以显示卡名”）时，必须同步改 `--filter-selftest` 的用例（第 8 节）。
- `Snapshot.ally_faction`、`Snapshot.damage` 等字段含隐藏信息（对方盟国在开局不公开；伤害队列含全部场上牌）。
  `make_tracker_view` 之后仍留在 `v.s` 里的字段，下游使用前要自己判断是否可见（例如对方盟国必须从公开的牌推断）。

## 3. reader.hpp

| 部分 | 关键符号 | 说明 |
| --- | --- | --- |
| 客户端配置 | `ClientProfile`, `kProfiles[]` | 已知构建的 SHA-256 + 基址 |
| 特征码定位 | `Signature`, `kSigGObjects`, `kSigNamePool`, `scan_votes`, `scan_exe_file`, `pe_sections` | 未知构建时扫可执行节投票 |
| 错误消息 | `MSG_NOT_RUNNING`, `MSG_MULTIPLE`, `MSG_UNSUPPORTED` … | `poll_loop` 按消息文本区分状态，**改文字要同步改 `poll_loop`** |
| 兜底偏移常量 | `CARD_*`, `GS_*`, `LOGIC_LOCAL_SIDE` | 反射失败时使用 |
| 数据结构 | `Card`, `ZoneCard`, `Zone`, `DamageEntry`, `DraftOption` / `DraftState`, `Snapshot`, `ZONE_*`, `map_card_zone` | 见 DATA_STRUCTURES.md 第 1 节 |
| `class Reader` 公有 | `attach(pid)`, `detach()`, `take_snapshot()`, `last_read_error()`, `layout_report()`, `diag_*()`, `dump_card_data()` | `attach` 失败抛 `ReaderError` |
| `class Reader` 私有 | `read`/`u64`/`i32`/`u8`, `find_main_module`, `validate_remote_pe`, `gate_remote_hash`, `locate_by_signature`, `fname`, `uobject`, `for_each_object`, `class_of`, `find_class`, `is_instance_of`, `for_each_property`, `find_property`, `Layout`, `resolve_layout`, `resolve_spawner`, `resolve_history` / `read_history` / `history_sources`（战斗日志 → 生成者，整份日志进 `Snapshot.battle_log`）, `resolve_actions` / `read_actions` / `read_kvs`（动作流 → `Snapshot.actions`，按元素增量重读）, `find_logic`, `read_match`, `read_battle_state`, `read_board_damage`, `scan_board_cards`；竞技场选牌 `resolve_draft` / `read_draft` / `draft_collect`（按值类型通用找卡名）/ `obj_card_count` / 相机 `resolve_camera` / `read_pov` / `project` / `draft_geometry`（候选卡在画面上的位置）/ `diag_draft`（公有）；对局结算 `end_fields_` / `Snapshot.rank_end`（`RankEnd`，`find_match_ctrl` / `read_match_info`）；排行榜 `read_leaderboards` / `lb_scan` / `lb_props_of` / `lb_row_layout` / `lb_read_rows` / `ftext_raw` / `diag_leaderboards`（公有，`// ---- leaderboards ----`，MAINTENANCE.md 第 8 节） | 读取管线 |

`attach()`：枚举进程 → `OpenProcess(VM_READ|QUERY)` → 找主模块 → 校验远程 PE → 磁盘 EXE 哈希比对
（未知 → `locate_by_signature`）→ `resolve_layout()`（反射所有属性偏移，失败的保留常量 / -1）→ `find_logic()`。

`take_snapshot()`：每 20 帧或 Logic 失效时重新 `find_logic()` → `read_match()`（读 `AllCardsInBattle` TMap，
连读两次一致才置 `stable`）→ 组装 `Snapshot`（按 `map_card_zone` 分区、读 `DeckCardIDs_*`）→ `read_battle_state()`
（对局字段 / 伤害队列 / HUD 费用）→ `read_draft()`（竞技场选牌界面，实例由 `find_logic` 的扫描顺带找到；不在对局时 `find_logic` 每帧都扫）→ 各区按 slot 排序。

`Layout` 里每个字段 `-1` 表示“未反射到且没有常量”。新字段一律先用 `-1` 默认，读的时候判 `>= 0`。

## 4. 分节与关键符号（按 include 顺序，跨 `src/*.hpp`）

下表是人工挑出的关键符号和要点；完整清单（含每个符号的说明）见生成的 [CODEMAP.md](CODEMAP.md)。

| 分节注释 / 位置 | 关键符号 | 作用 |
| --- | --- | --- |
| 文件头 | `POLL_MS = 250`, `WAITING`, `#include "card_*.inc"` | |
| `// ---- utilities` | `find_by_key`, `find_by_id`, `strip_variant`, `detail_fuzzy`, `detail_of`, `draft_of`, `gen_of`, `GenKind`, `WeatherCat`, `weather_cat`, `weather_options`, `id_generated` / `id_gen_turn` / `id_gen_seq`, `g_reserve_mode`, `is_reserved_card`, `gen_cands`, `gen_reserve_extra`, `gen_certain`, 转换 `conv_of` / `conv_into` / `conv_certain`, `zh_of`, `widen` / `narrow` | 卡牌数据查询（二分查找 `.inc` 里已排序的数组）、id 规则、UTF-8 ↔ UTF-16 |
| `// ---- tracker filter` | `LOC_*`, `LOC_NAMES`, `DeckTop`, `PlacedRec`, `covert_hidden`（对方场上隐蔽中的单位：卡名 / 身材在 `make_tracker_view` 开头的副本里抹掉）, `DeckWatch`（`observe`）, `KnownCard`, `ViewAction`, `TrackerView`, `hide_order`, `deck_revealed`, `opp_hand_shown`, `filter_actions`（动作流过滤）, `make_tracker_view` | 信息隔离边界 |
| `// ---- match tracker` | `Origin`, `DeckEntry`, `PlayedCopy`, `PlayedGroup`, `KnownSection`, `KnownWhy`, `KnownRow`, `GenHow`, `GenHint`, `is_hq_card`, 亡计解析 `own_deathrattle` / `granted_deathrattle` / `kDrGrantCards` / `dr_grant_card` / `is_unit_detail`, 改费规则 `kCostRules` / `kCostSrcRules` / `kBondCards` / `cost_rules_of` / `cost_filter_ok`, `MatchTracker`（`reset`, `track_covert`（对方隐蔽单位首次见到的回合）, `track_deaths`, `track_costs`, `my_cost_fix` / `src_cost`, `attribute`, `forecast_source`, `track_converts`, `track_grave`, `align_by_order`, `resolve_my_sources`, `origin_of`, `update`） | 跨帧记牌（含被消灭单位与授予的亡计） |
| `// ---- states` | `HoverInfo`, `AppState`, 全局 `g_app`, `g_hwnd`, `g_tip` | UI 线程与轮询线程共享的状态 |
| `// ---- snapshot io` | `g_live_dir`, `g_assets_dir`, `unix_ms`, `write_status_snapshot`, `write_snapshot` | `live/snapshot.json` |
| `// ---- match recorder` | `MatchRecorder`（`begin`, `try_resume`（记牌器重启后接着写同一局的文件；游戏重连换了对局对象时按动作流前缀认同一局）, 重新同步回放期 `resync_tick` / `rebase`, `update`, `finish`, `on_disconnect`, `emit`, 费用推算 `kredit_lines` / `slots_for` / `spend_play`, 战斗日志 `log_events` / `log_destroyer`, 动作流 `action_events` / `action_attacks`, 调度汇总 `mulligan_tick`, 回合开始的局面快照 `state_event`（`state_pending` / `STATE_SETTLE` / `STATE_MAX`））, 全局 `g_rec` | 对局记录 JSONL |
| `fill_demo` | | `--demo` 合成数据（逐步喂给 `DeckWatch` → `make_tracker_view` → `tracker.update`） |
| `// ---- arena ratings` | `ArenaRange` / `ArenaRatings` / `g_arena`, `kNationKeys` / `kRarityKeys`, 张数上限 `kRarityMaxCopies` / `arena_max_copies`, `arena_is_flat`（不区分张数）, `g_arena_quick` / `arena_quick_save`（`live/arena.ini`）, `arena_overlap`, `arena_rating_of`（第 n 张的评分，选卡提示用）, 选牌提示 `DraftScore` / `DraftPick` / `DraftHint` / `draft_hint` / `demo_draft`, 国家评分 `arena_is_nation` / `arena_nation_id` / `arena_nation_of_id`（键 `nation:<国家>`，文件里是 `nations` 段）, `draft_hq_nation` / `hq_nation_of`（`kHqNations`）, 启用的评分方案 `DraftSetRef` / `g_draft_sets` / `draft_sets_text` / `draft_sets_parse`（`arena.ini` 的 `draft_sets`）/ `draft_set_ratings`（非当前方案按文件修改时间缓存）/ `draft_hint_enabled`, 最小 JSON 解析 `JVal` / `json_parse` / `json_escape`, `arena_parse` / `arena_json`, 评分方案 `ArenaSet` / `g_arena_sets` / `g_arena_set` / `g_arena_set_builtin` / `g_arena_builtin_dir` / `arena_readonly` / `arena_scan_sets` / `arena_open_set` / `arena_switch` / `arena_create_set` / `arena_rename_set` / `arena_delete_set` / `arena_ini_save`, `arena_load` / `arena_save` / `arena_import` / `arena_import_new` / `arena_export`, `g_arena_persist` / `g_arena_recycle` | 竞技场评分的数据与评分方案（用户方案 `live/arena/*.json`、内置只读方案 `assets/arena_ratings/*.json`，格式与位置见 docs/ARENA_RATINGS.md）；仅 UI 线程 |
| `// ---- draft recorder` | `DraftRecorder`（`update` / `begin` / `try_resume`，防抖 `NEW_RUN_FRAMES`）/ `g_draft_rec`, `DraftRun` / `DraftPickRec` / `draft_parse`, `local_stamp`, `is_hq_name` | 竞技场选牌记录（B-077）：每选一张一行，选满写构筑；轮询线程 |
| `// ---- leaderboard log` | `LeaderLog` / `g_lb_log`, `board_hash` / `board_line` / `board_parse_line`, `fnv_hex` | 排行榜记录（B-076）：内容变化才追加；轮询线程 |
| `// ---- poll thread` | `poll_loop` | 后台读取循环 |
| `// ---- rendering` / `// ---- UI 风格` | `exe_dir`, `namespace ui`（配色常量）, `ButtonId`, `g_buttons`, `g_mouse`, `g_scale`, `g_topmost`, `g_overlay_on`, 绘图原语 `fill_round` / `text` / `pill` / `tag` / `card_tile` / `panel` / `list_row` / `add_button`, 文本工具 `card_label` / `card_tip` / `weather_options_label` | GDI+ 自绘原语，主窗口与悬浮窗共用 |
| `// ---- 面板滚动` | `PanelId`, `ClickInfo`, `g_clicks`, `g_detail`（详情栈）, `PanelScroll`, `g_scroll[]`, `Scroller`, `draw_detail`, `open_detail` | 面板滚动、卡牌详情层 |
| `// ---- 主窗口 / 游戏内叠加层共用的汇总` | `OppDeckSummary` / `opp_deck_summary`, `HandSlot` / `opp_hand_slots`, `HandGroup` / `group_hand` | **主窗口与悬浮窗的共同数据源**，改显示内容优先改这里 |
| `draw` | | 主窗口整帧绘制（持 `g_app.mtx`） |
| `save_png` | | 离屏渲染输出 |
| `// ---- 局内计数（悬浮窗用）` | `opp_ally_info`, `board_threat`, `mine_has` / `opp_played` / `opp_nation`, `UprisingInfo` / `uprising_info`, `active_lr`, `DrSummary` / `deathrattle_summary`, `LastDeadInfo` / `last_dead_info`, `CovertUnit` / `CovertInfo` / `covert_info`, `pool_unit` / `upgrade_source` / `upgrade_pool` / `UpgradeInfo` / `upgrade_info` / `upgrade_title`, `unit_type_zh`, 坟场 `GraveCat` / `hq_grant_card` / `GraveInfo` / `grave_info` | 盟国、场攻、起义、步兵第七十三联队、上一个阵亡、隐蔽、乌拉尔类卡牌候选、坟场的汇总 |
| `// ---- 游戏内悬浮窗` | `namespace ov`（设计尺寸常量）, `OvRow`, `ov_section` / `ov_note` / `ov_top_row`, `OvData` / `ov_collect`, `ov_row`, `OvPanelId`, `OvWin`, `g_ov[]`, `ov_paint_hand`, `ov_paint_side`, `ov_paint_atk` / `ov_paint_fat`（场攻 / 疲劳）, `ov_small_head`, 三种样式 `ov_frame` / `ov_counter`（计数器）/ `ov_card_begin`（信息卡）/ `ov_list_begin`（列表面板）, `ov_paint_uprising`, `ov_paint_d73` / `ov_d73_measure`（七十三联队）, `ov_paint_last`（上一个阵亡）, `ov_paint_covert` / `ov_covert_h`（隐蔽）, `ov_paint_upgrade` / `ov_upgrade_measure`（乌拉尔类卡牌）, `ov_paint_grave` / `ov_grave_h`（坟场）, `ov_paint_counter` / `ov_counter_h`（反制提示）, `ov_paint_draft` / `ov_draft_label_h` / `g_ov_draft_lbl` / `g_ov_draft_def`（竞技场选牌提示：每张候选卡上方一个标签，每个启用的评分方案一行；拖动记相对默认位置的偏移；设置页里在它下面逐个开关方案，按钮 `BTN_DRAFT_SET0`）, `g_opp_intel`（对方牌库窗末尾的牌库情报段，`ov_collect` 里拼进 `opp_rows`；设置页“对方牌库”下方的次级开关 `BTN_OPP_INTEL`）, `kOvCats` / `g_ov_cat` / `draw_overlay_page`（设置页分类栏：卡牌计数 / 牌库、手牌与坟场 / 竞技场 / 卡牌详情，右侧列表 `PNL_OVERLAY` 可滚动）, `OvLayout` / `ov_layout`, `ov_paint`, `ov_present`, `ov_hide`, `ov_save` / `ov_load`, `find_game_window`, `ov_target`, `overlay_tick`, `overlay_proc`, `overlay_create` / `overlay_destroy` / `overlay_toggle` | 各个分层悬浮窗 |
| `// ---- 对局记录页（B-039）` | `HistCard` / `HistEvent`（`HistKind` HE_*）/ `HistMatch`, `hist_parse`（一局 jsonl → 列表信息、双方卡组（有 `opp_deck` 时对方为完整卡组，`opp_full`）、按回合的事件；对方的牌不用之后公开的卡名回填；
动作按序号只整理一次（第一次出现的位置、最后一版内容 `act_final`）；开发 / 预报选项行 `HE_CHOICE`（`pending` 取 `SelectCardToDrawPending`）、
洗入 / 加入行 `HE_EFFECT`（`add_fx` 合并相邻同来源同去处）），模式筛选 `kHistModes` / `hist_mode_zh` / `g_hist_mode` / `hist_shown` / `hist_fix_sel`（按钮 `BTN_HI_MODE0`），时间筛选（B-097）`HistPeriod` / `hist_period_from` / `hist_period_now` / `hist_in_period` / `g_hist_period`（按钮 `BTN_HI_PERIOD0`）, `hist_round`（游戏回合 → 完整回合）, `deck_code` / `copy_to_clipboard`（“复制代码”按钮 `BTN_HI_COPY_MY` / `BTN_HI_COPY_OPP`）, `g_hist` / `g_hist_sel` / `g_hist_scan_on`, `hist_scan`（按文件大小 / 修改时间增量重读，最多每 3 秒一次）, `hist_badge` / `hist_deck_col`, `draw_history_page`, `history_page_button`（`BTN_HI_ROW0` / `BTN_HI_REFRESH` / `BTN_HI_OPEN_DIR`） | 对局记录页：读 `live/matches/*.jsonl`；仅 UI 线程。位置在 `wndproc` 之前 |
| `// ---- opp deck book` | `OppVariant` / `OppDeck` / `OppDeckBook` / `g_opp`（`mtx`；界面线程写卡组，轮询线程只改 `actives` / `live` / `away`；`oppdeck_save` 拼内容和写文件都在锁内）, `oppdeck_parse`（卡组代码 → 国家 + 牌）, `oppdeck_load` / `oppdeck_save` / `oppdeck_add` / `oppdeck_add_variant` / `oppdeck_remove_variant` / `oppdeck_remove` / `oppdeck_set_active` / `oppdeck_add_active` / `oppdeck_toggle_active` / `oppdeck_clear_actives` / `oppdeck_set_keep` / `oppdeck_all`, `oppdeck_poll`（第一次调用时读文件；`keep_after_match` 关闭时对局结束或离开 `OPPDECK_AWAY_FRAMES` 帧后清除备选）, `oppdeck_demo_code` | 对手卡组（B-089 / B-090）：`live/opp_decks.json` |
| `// ---- 对手卡组（B-089）` | `OppImportInfo` / `OppImportRow`, `opp_variant_compatible` / `opp_import_info`（多套备选按公开主国 / 盟国与已公开开局套牌筛至唯一候选后提示；还没用过 = 导入张数 − 已公开开局套牌张数，含弃牌区） | 对手卡组悬浮窗的数据汇总（`counters.hpp`） |
| `// ---- 主窗口“对手卡组”页（B-089）` | `g_od_sel` / `g_od_var` / `g_od_edit` / `g_od_name` / `g_od_code` / `g_od_err`, `oppdeck_page_open`, `oppdeck_char` / `oppdeck_key`, `oppdeck_page_button`（`BTN_OD_*`）, `od_field`, `draw_oppdeck_page` | 对手卡组页：多套备选列表 / 添加与添加变种 / 变种切换与牌表；仅 UI 线程 |
| `// ---- 主窗口“选牌记录”页（B-077）` | `g_drafts` / `g_draft_sel` / `g_draft_round`, `draft_scan`, `draft_nations` / `draft_deck_upto` / `draft_deck_code`, `draft_option_rating`, `draft_import` / `draft_file_dialog`, 演示 `demo_draft_lines` / `demo_draft_run`, `draw_draft_page`, `draft_page_button`（`BTN_DR_*`） | 选牌记录页：读 `live/drafts/*.jsonl`；仅 UI 线程 |
| `// ---- 主窗口“统计”页（B-069）` | `StatRow`, 汇总 `stats_by_mode` / `stats_by_deck` / `stats_matchups`（模式筛选 `g_st_mode` / `st_in_mode`，时间筛选 `g_st_period` / `st_in_period`，按钮 `BTN_ST_PERIOD0`）, 排行榜 `BoardSnap` / `BoardFile` / `g_boards` / `board_scan` / `board_snapshots` / `board_trend`, `rank_history`, `st_row`, `draw_stats_page`, `stats_page_button`（`BTN_ST_*`） | 统计页：对局记录（`g_hist`）+ 排行榜记录；仅 UI 线程 |
| `// ---- 主窗口“竞技场”页` | `ArEdit` / `g_ar_edit`（自绘输入框的焦点与内容）, `g_ar_sel`, 筛选 `g_ar_nation` / `g_ar_rarity` / `g_ar_rated` / `g_ar_search`, `g_ar_list`, `ar_cards`, `ar_field` / `ar_chip`, `draw_arena_page`, `ar_commit` / `ar_begin` / `ar_step`, `arena_char`（`WM_CHAR`）/ `arena_key`（`WM_KEYDOWN`）/ `arena_page_button` | 竞技场页：卡池列表、评分编辑、导入 / 导出 |
| `// ---- wndproc` | `button_at`, `logical`, `wndproc` | 主窗口消息 |
| `// ---- filter selftest` | `run_filter_selftest` | 自检（第 8 节） |
| `// ---- command line` | `run_cli_console`, `run_cli_gdi` | 诊断 / 测试命令行，命中时返回退出码 |
| `wmain`（main.cpp） | `init_data_dirs` | 挂控制台 → `run_cli_console` → 初始化目录 / GDI+ → `run_cli_gdi` → 窗口 + 线程 |

## 5. 线程、锁与定时器

- **轮询线程** `poll_loop`：每 250ms `take_snapshot` → `DeckWatch::observe` → `make_tracker_view`，然后**持 `g_app.mtx`**
  依次写 `g_app.view`、`g_app.tracker.update`、`g_rec.update`、状态文字并递增 `g_app.rev`；解锁后再执行 `deck_book_save()` 与 `write_snapshot()`（`write_snapshot` 先在锁内拼串、解锁后仅内容变化时原子写盘）。
  已连接时 `take_snapshot` 抛 `ReaderError`、游戏进程还在（`Reader::process_alive`）：保留连接、上一帧视图与读取层缓存，
  下一帧重读，连续 `READ_FAIL_GRACE` 帧才按断开处理（实测对局中约每分钟一次单帧出错，多半是游戏回收对象）。
  断开 / 未连接时清空视图、`g_rec.on_disconnect(错误信息)`；退出时 `g_rec.finish("app_exit")`。
- **UI 线程**：`wndproc`。`draw` 和 `ov_collect` 只在开头短时间持 `g_app.mtx` 拷出本帧需要的数据后立即解锁，之后的 GDI+ 绘制不持锁。
- 只在一个线程用的全局（不加锁）：`g_buttons`、`g_clicks`、`g_app.hovers`、`g_app.images`、`g_detail`、`g_scroll`、`g_ov*`、`g_hist` / `g_drafts` / `g_boards`（UI 线程）；
  `g_rec`、`g_draft_rec`、`g_lb_log`（轮询线程，持 `g_app.mtx` 时）。
- 跨线程原子量：`g_app.rev`、`g_app.stop`、`g_app.reconnect`、`g_reserve_mode`（tracker 写、`gen_cands` 读）、`g_decks.ver`。
- `detail_fuzzy` / `gen_of` 有自己的 `static std::mutex` 缓存，两个线程都可调用。
- 主窗口定时器 1（`POLL_MS`）：按 `g_app.rev` / 页面扫描周期按需重绘主窗口 + `overlay_tick(true)`（按 `ov_win_sig` 仅重画内容变化的悬浮窗，循环后统一 `ov_restack`）；
  定时器 2（50ms）：`overlay_tick(false)`（只跟随游戏窗口位置）。`WM_HOTKEY` = Ctrl+Shift+K 切换悬浮窗。
- 关闭窗口：消息循环结束后置 `g_app.stop`，等轮询线程 1.5s，超时直接 `TerminateProcess`（读内存卡住时），否则 `join` 后 `ExitProcess`。

## 6. 界面

- **主窗口**：无边框、逻辑坐标 × `g_scale`（DPI/96）。`draw` 每帧重建 `g_buttons` / `g_clicks` / `g_app.hovers`，
  命中测试用这些表（`button_at`、`WM_LBUTTONDOWN` 查 `g_clicks` → `open_detail`）。面板滚动状态在 `g_scroll[PanelId]`，
  用 `Scroller` 包一段内容（每帧开头清掉所有面板的 `frame` / `track`，只有本帧画出的面板接滚轮）。详情层 `draw_detail` 读 `g_detail` 栈顶。
  侧栏页面 `g_page`：`PAGE_LIVE` / `PAGE_OVERLAY`（`draw_overlay_page`）/ `PAGE_ARENA`（`draw_arena_page`）/ `PAGE_DRAFT`（`draw_draft_page`，面板 `PNL_DRAFT` /
  `PNL_DRAFT_DECK` / `PNL_DRAFT_ROUNDS`）/ `PAGE_HISTORY`（`draw_history_page`，面板 `PNL_HIST` / `PNL_HIST_DECK` / `PNL_HIST_LOG`）/
  `PAGE_OPPDECK`（`draw_oppdeck_page`，面板 `PNL_OD_LIST` / `PNL_OD_DECK`）/ `PAGE_STATS`（`draw_stats_page`，面板 `PNL_ST_MODE` / `PNL_ST_DECK` / `PNL_ST_VS` / `PNL_ST_BOARD`）。侧栏七页间距 `NAV_STEP` = 40、行高 `NAV_ROW_H` = 38（最小窗口高 704 时不压到状态卡）；
  后面文件里的页面绘制函数在 `ui_base.hpp` 里前置声明。加页面：`AppPage` 加一项 → `main_view.hpp` 的布局矩形、背景缓存里的 `panel_chrome`、
  侧栏名字与图标、标题 / 副标题、分派 → `wndproc` 的按钮分派（与切页时的刷新）→ `--render-png` 参数。
  竞技场页的输入框是自绘的：点击时 `ar_begin` 设焦点，`WM_CHAR` → `arena_char`，Enter / Tab / Esc → `arena_key`，
  点任何别处先 `ar_commit`；快速评分的输入框是 `AF_QUICK`（`ar_select` 选中即聚焦，Enter / Tab → `ar_step(1)`）；方案名输入是 `AF_SETNAME`
  （`g_ar_name_op` 新建 / 复制 / 改名，内容另存 `g_ar_name_buf`，`ar_name_apply` 生效）；内置方案只读由 `arena_readonly` 在
  `ar_begin` / `arena_page_button` / `arena_save` / `arena_import` 处拦住；滚动在视图里的按钮用 `ar_clip_last_button` 把命中区裁到可视区。
- **悬浮窗**：`ov_collect`（加锁拷出 `OvData`）→ `ov_layout`（根据游戏客户区算各窗的屏幕矩形，`fx/fy/fh` 为客户区比例，
  `<0` = 默认）→ `ov_paint`（每窗自己的 32 位预乘 DIB，GDI+ 画在 1920×1080 设计坐标 × `g_ov_k`）→ `ov_present`
  （`UpdateLayeredWindow`，预乘 ARGB，`WS_EX_NOACTIVATE` 不抢焦点）。交互在 `overlay_proc`：拖标题移动、拖底边调高、滚轮、拖滚动条、
  双击复位、单击卡牌、标题栏“–”最小化成胶囊条（`ov_paint_mini`，单击还原），结束时 `ov_save`。
  贴边自动隐藏：拖动松手时 `ov_dock_snap` 按离左 / 右边缘的距离设 `OvWin::dock`（拖动一开始就清掉）；每次 `overlay_tick` 先
  `ov_dock_update` 按鼠标位置更新 `tucked`，`ov_layout` 的 `place` 把贴边窗贴到那一侧、收起时宽度换成 `TUCK_W`（高度不变，
  依赖它位置的窗不受影响），`ov_paint` 画 `ov_paint_tuck`；`--overlay-test` 用 `g_ov_cur_fake` 模拟鼠标位置。
  `overlay_tick(true)` 由主窗口定时器 1（数据刷新）调用，`overlay_tick(false)` 由定时器 2（50ms，只跟随位置）调用。
  状态存 `live/overlay.ini`：`fx fy fh`（只存前 `OVP_SAVED` 个窗），每窗另有 `<窗>_state` = `OvWin::enabled minimized dock`。
  1920×1080 设计坐标 × `ov::ZOOM` 等比缩放；卡图用 `card_tile(..., scale=g_ov_k)`。

  各窗（`OvPanelId`，`g_ov[OVP_*]`；数据都在 `ov_collect` 里算进 `OvData`；“相关时才显示”的窗没有内容时隐藏）：

  | 窗 | 数据 / 绘制 | 备注 |
  | --- | --- | --- |
  | 对方手牌、我方 / 对方牌库 | `opp_hand_slots`、`opp_deck_summary`；对方牌库窗顶部只有盟国计数 `opp_ally_info` | 牌库窗可拖底边调高（`fh`）；对方牌库末尾的牌库情报段由次级开关 `g_opp_intel` 控制 |
  | `OVP_DETAIL` 卡牌详情 | `g_ov_detail` 栈；点击区由各窗绘制时写入 `OvWin::clicks`，`ov_click_apply` 处理；高度由 `ov_detail_measure` 预先量 | 点击卡牌弹出，位置不保存 |
  | `OVP_SLOTS` 炸槽计数 | | 默认关闭 |
  | `OVP_ATK_MY/OPP` 场攻 | `board_threat` | |
  | `OVP_FAT_MY/OPP` 疲劳 | `Snapshot.fatigue` | |
  | `OVP_UPRISING` 起义 | `uprising_info` | 相关时才显示 |
  | `OVP_D73_MY/OPP` 七十三联队 | `deathrattle_summary`，高度 `ov_d73_measure` | 相关时才显示 |
  | `OVP_LAST_MY/OPP` 上一个阵亡 | `last_dead_info` | 相关时才显示 |
  | `OVP_UPGRADE` 乌拉尔类卡牌 | `upgrade_info`，高度 `ov_upgrade_measure` | 相关时才显示 |
  | `OVP_GRAVE_MY/OPP` 坟场 | `grave_info`；跨帧位置记录在 `MatchTracker::track_grave` | 可拖底边调高（`fh`） |
  | `OVP_COVERT` 隐蔽 · 对方 | `covert_info`：对方场上隐蔽中的单位（`MatchTracker::covert`），阵线第几个、已结束的对方回合数 | 相关时才显示；不显示卡名 |
  | `OVP_COUNTER` 反制提示 | `counter_info`：我方回合、对方剩余指挥点够触发的反制；减费按 `opp_hand_mods` / `opp_deck_mods`；本回合按操作排除见 `MatchTracker::track_counter_turn` / `kCmRules` | 实验性，次级开关 `g_cm_exclude` |
  | `OVP_OPPDECK` 对手卡组 | `opp_import_info` → `ov_oppdeck_rows`；列表面板，可拖底边调高（`fh`），最高 `OD_MAX` | 相关时才显示：在“对手卡组”页勾选了备选且对局中按公开信息确定唯一候选；默认接在对方那一列隐蔽窗下面 |
| `OVP_DRAFT` 竞技场选牌提示 | `draft_hint`：每张候选卡上方一个标签，每行“方案名：分数”；位置来自读取层的相机投影（`DraftOption.cx/cy/w/h`）；选总部那一轮给国家评分 | 只在不在对局、读到选牌界面（`Snapshot.draft`）时显示 |

  **新增悬浮窗**（约束见 CLAUDE.md“计数器 / 悬浮窗解耦”）：加 `OVP_*` → `OV_KEY`、窗口标题、设置页 `items`、某个 `kOvCats` 分类，
  按钮在 `overlay_page_button` 处理；样式从 `ov_counter` / `ov_card_begin` / `ov_list_begin` 三选一；数据汇总函数单独写；
  在 `--overlay-test` 里检查默认位置，用 `--render-overlay-png`（default / custom）看效果。
- 改界面后的验证：`--render-png out.png [缩放] [detail]`、`--render-overlay-png out.png [宽 高] [default|custom|draft]`、
  `--overlay-test`（真实窗口 + 模拟交互），`--bench-draw` 看耗时。竞技场页：`--render-png out.png 1 arena[-quick][:搜索]`、
  `--arena-test`（隐藏主窗口 + 窗口消息，ctest 里也跑）。

## 7. 常见改动的落点

**加一个游戏字段（例如新的对局状态）**

1. `--diag-find-prop` / `--diag-props` / `--diag-value` 找到类与属性，确认语义（MAINTENANCE.md 记下结论）。
2. `reader.hpp`：`Layout` 加偏移成员（默认 `-1`）→ `resolve_layout()` 里 `take(cls, "类名", "属性名", L.xxx, "IntProperty")`
   → `Snapshot` 加字段（默认 `-1`）→ 在 `take_snapshot` / `read_battle_state` 里读（判 `>= 0`、`try/catch`，失败留 `-1`）。
   卡牌上的字段还要加进 `Card` 和 `ZoneCard`，并在 `take_snapshot` 组装 `ZoneCard` 的那一行补上（初始化列表按位置）。
3. 判断是否隐藏信息。是的话在 `make_tracker_view` 里过滤或改写成可见的形式，并加自检用例。

**改可见性 / 新的“已知牌”来源**：`make_tracker_view`（单帧可见）或 `MatchTracker::update`（跨帧记忆，写 `known` / `known_name`）。
同步改 `--filter-selftest`。

**改主窗口和悬浮窗都显示的内容**：先改 `opp_deck_summary` / `opp_hand_slots` / `group_hand`，再分别改 `draw` 与
`ov_collect` / `ov_paint_*` 的呈现。

**给 `snapshot.json` 加字段**：`write_snapshot`（字符串字段用 `json_quoted` 转义，锁内拼串、解锁后仅内容变化时经 `write_file_atomic` 落盘）。改了结构就提升 `schema` 并更新 DATA_FORMATS.md。

**加对局记录事件**：`MatchRecorder::update`，用 `head(type, turn)` 起头、`emit(line)` 输出；同帧事件的排序规则见 README“对局记录”。
更新 README 的事件说明和自检用例。

**加命令行参数**：`src/cli.hpp` 里按 `wcscmp(argv[i], L"--xxx")` 加分支，返回退出码。不需要 GDI+ / 数据目录的放
`run_cli_console`（在 GDI+ 初始化和 `g_live_dir` / `g_assets_dir` 初始化**之前**运行）；需要这两者的放 `run_cli_gdi`
（参考 `--render-png`、`--overlay-test`）。只影响窗口模式的开关（如 `--demo`、`--no-overlay`）在 `wmain` 末尾解析，并加进 `wmain` 开头
“不挂控制台”的名单。更新 README 参数表。

**改卡牌数据**：改 `data/*.json`（或重跑 tools）→ `build.cmd`（CMake 自动重新生成 `.inc`），连同 `.inc` 一起提交。不要手改 `.inc`。

## 8. 自检 `--filter-selftest`

在 `src/selftest.hpp` 的 `run_filter_selftest()` 里（`run_cli_console` 遇到 `--filter-selftest` 时调用），用 `check(bool, "描述")` 累计失败数，
有失败时退出码为 1。用例按 `// ---- 主题 ----` 注释分段：过滤边界 → 牌库顶方向识别 → MatchTracker 复制 / 来源 / 去向 / 换局 →
起手换牌 → 衍生归因（生成者字段 / 出牌顺序 × id 序号 / spawnCardChosen 时机 / 天气）→ 中途接入 → 卡牌数据（拼写容错、预备模式等）→
对局记录（事件与隔离、攻击 / 总部伤害、费用估算、反击推断、短暂断开；`MatchRecorder` 设 `capture` 收集行、`dir` 为空不写文件）→
不在对局 / 枚举。新用例放进主题相近的段。

写新用例的套路：构造 `Snapshot raw`（`zones[owner][LOC_*]`、`deck_ids_*`、`local_side`、`turn`、`match_key`），
用 `DeckWatch` + `make_tracker_view` + `MatchTracker::update` 逐帧推进，然后断言 `TrackerView` / tracker / 汇总函数的输出
**不含**不该出现的卡名。运行：

```powershell
.\app_cpp\bin\KardsTip.exe --filter-selftest | Out-String
```

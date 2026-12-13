# 术语表：中文功能名 ↔ 标识符

需求和界面用中文说，代码用英文缩写，很多对应关系猜不出来（乌拉尔类 = `upgrade`、七十三联队 = `d73`）。
先在这里查到标识符，再 Grep 或 `python app_cpp/tools/codemap.py <标识符>` 定位；`codemap.py` 查中文关键词时会自动按本表展开。

- 第一列：中文叫法，同义词用“ / ”分隔（查询时关键词与其中任一词互为子串即命中）。
- 第二列：反引号里的标识符或标识符片段（按子串匹配符号名）；ctest `codemap` 检查每个都能在源码里找到。只放有区分度的片段，
  别放 `ov_`、`g_` 这种会命中几百个符号的前缀。
- 第三列：从哪里看起、容易混淆的地方。
- 新功能起了新的英文名，就在这里加一行。

## 悬浮窗与计数器

| 中文 | 标识符 | 入口 / 说明 |
| --- | --- | --- |
| 悬浮窗 / 游戏内叠加层 | `OvPanelId` `OvWin` `ov_collect` `ov_layout` `ov_paint` `overlay_tick` `overlay_proc` | `namespace ov`；数据在 `ov_collect` 拷进 `OvData`，布局 `ov_layout`，绘制 `ov_paint_*` |
| 悬浮窗样式 / 计数器样式 / 信息卡 / 列表面板 | `ov_counter` `ov_card_begin` `ov_list_begin` `ov_frame` | 新窗只能三选一 |
| 悬浮窗设置页 / 悬浮窗页 | `draw_overlay_page` `overlay_page_button` `kOvCats` | 主窗口第二页 |
| 悬浮窗位置 / 布局保存 | `ov_save` `ov_load` `OV_KEY` | 存 `live/overlay.ini` |
| 最小化 / 胶囊条 | `ov_paint_mini` `ov_minimizable` | |
| 贴边 / 贴边自动隐藏 / 收起细条 | `OvWin::dock` `OvWin::tucked` `ov_dockable` `ov_dock_snap` `ov_dock_update` `ov_paint_tuck` | 拖到左 / 右边缘松手贴边，鼠标离开收起 |
| 对方手牌条 / 对方手牌 | `OVP_HAND` `opp_hand_slots` `HandSlot` `ov_paint_hand` | 主窗口与悬浮窗共用 `opp_hand_slots` |
| 牌库窗 / 我方牌库 / 对方牌库 | `OVP_MY` `OVP_OPP` `opp_deck_summary` `ov_paint_side` | |
| 牌库情报 | `track_intel` `g_opp_intel` `ORDER_COPIERS` | 巨人计算机 / 直布罗陀巨岩 / 夜袭等复制对方卡组 |
| 盟国 | `opp_ally_info` `AllyInfo` `ally_faction` | `Snapshot.ally_faction` 是隐藏信息，不能直接用 |
| 炸槽 / 指挥点槽 | `OVP_SLOTS` `slots_lost` `slots6` | 默认关闭 |
| 场攻 | `OVP_ATK` `board_threat` `ov_paint_atk` | |
| 疲劳 | `OVP_FAT` `fatigue` `ov_paint_fat` | |
| 起义 | `uprising` `OVP_UPRISING` | 波兰 |
| 七十三联队 / 步兵第七十三联队 / 亡计 | `d73` `deathrattle` `own_deathrattle` `granted_deathrattle` `kDrGrantCards` `track_deaths` | |
| 上一个阵亡 / 荣誉称号 / 特殊增援 | `last_dead` `kLastDeadCards` `OVP_LAST` | |
| 乌拉尔类 / 乌拉尔工厂 / 红色旗帜 / 改装 / 同仇敌忾 | `upgrade` `pool_unit` `OVP_UPGRADE` | 名字是 upgrade，不是 ural |
| 坟场 / 弃牌 / 移出对局 / 持续效果 | `grave` `GraveCat` `track_grave` `cost_aura_text` `hq_grant_card` | |
| 反制 / 反制提示 / 可能的反制 | `counter_info` `counter_cost` `is_counter_card` `kCmRules` `track_counter_turn` `cm_excluded` `g_cm_exclude` | 实验性；`cm` = 反制 |
| 隐蔽 | `covert` `track_covert` `OVP_COVERT` | 对方隐蔽单位不显示卡名 |
| 卡牌详情 / 详情窗 / 详情层 | `OVP_DETAIL` `g_ov_detail` `ov_paint_detail` `g_detail` `draw_detail` `open_detail` | 主窗口用 `g_detail`，悬浮窗用 `g_ov_detail` |
| 豹式 / 防磁装甲 / 行动次数 | `track_ops` `OpPrev` | |

## 记牌与信息隔离

| 中文 | 标识符 | 入口 / 说明 |
| --- | --- | --- |
| 信息隔离 / 过滤 / 可见性 | `make_tracker_view` `TrackerView` `hide_order` `opp_hand_shown` `filter_actions` | 唯一边界；改了要补 `--filter-selftest` |
| 记牌 / 跨帧记忆 | `MatchTracker` `known_name` | `MatchTracker::update` 是每帧入口 |
| 已知牌 / 公开过的牌 | `KnownRow` `KnownCard` `known_name` `deck_revealed` | |
| 牌库顶 / 牌库顺序 | `DeckWatch` `DeckTop` `deck_top` | 只有 `DeckWatch` 读原始牌库 id |
| 置顶 / 放到牌库顶 | `PlacedRec` `placed` | 隐藏区置顶只显示“未知卡牌” |
| 洗入 / 加入牌库 | `shuffled` `shuffled_in` | |
| 衍生 / 生成 / 局内生成 / 来源归因 | `GenHint` `attribute` `gen_of` `gen_cands` `id_generated` `resolve_my_sources` `align_by_order` | id ≥ 1000 为局内生成 |
| 开发 / 多选一 | `develop` `choice` `spawnCardChosen` | 结果不泄露卡名 |
| 预报 / 天气 | `forecast_source` `weather` `WeatherCat` | |
| 转换 / 变成另一张 | `conv_of` `conv_into` `track_converts` `converted` | |
| 改费 / 费用 / 减费 | `kCostRules` `kCostSrcRules` `track_costs` `track_opp_hand_costs` `my_cost_fix` `OppHandMod` `OppDeckMod` `opp_cost_fix`（对方明牌 / 反制的当前花费） `face_note`（明牌数值与卡面不同的注记） | |
| 指挥点 | `kredits` `kredit_lines` | |
| 预备模式 / 预备牌 | `g_reserve_mode` `is_reserved_card` `gen_reserve_extra` | |
| 起手 / 换牌 / 调度 | `mulligan` `mulligan_tick` | |
| 换局 / 新的一局 | `MatchEdge` `MatchTracker::reset` `match_key` | |
| 中途接入 / 记牌器重启 | `joined_turn` `try_resume` `baseline` | |
| 回合 / 完整回合 | `turn_round` `hist_round` `active_lr` | 显示一律按完整回合 |
| 敌我 / 左右 / side 下标 | `local_side` `v.mine` `v.opp` | 四套编码，见 DATA_STRUCTURES.md 第 0 节 |
| 总部 / 总部血量 | `is_hq_card` `hq_hp` | |
| 国家 / 主国 | `faction_zh` `nation` `main_faction` `hq_nation_of` | |

## 对局记录

| 中文 | 标识符 | 入口 / 说明 |
| --- | --- | --- |
| 对局记录 / 写记录 / jsonl | `MatchRecorder` `g_rec` `emit` `state_event` | `MatchRecorder::update` 每帧入口 |
| 对局记录页 / 记录页 | `hist_parse` `HistMatch` `HistEvent` `draw_history_page` `history_page_button` `hist_scan` | 只读 jsonl |
| 模式 / 对局模式 / 天梯 / 人机 | `match_type` `kHistModes` `hist_mode_zh` | |
| 锦标赛 / 钢铁赛 / 闪击赛 / 淘汰赛 | `knockout` | |
| 时间筛选 / 今天 / 本周 / 本月 | `HistPeriod` `kHistPeriodZh` `hist_period_from` `hist_period_now` `hist_in_period` `g_hist_period` `g_st_period` `st_in_period` | B-097；按 header.start 的日期，本周从周一算 |
| 锦标赛子项 / 赛事筛选 | `hist_is_tour` `hist_tour_sub_zh` `hist_mode_full` `HIST_MODE_TOUR` `st_mode_title` | B-078；`tour_*` 与 `tournament` 都归“锦标赛” |
| 套牌名 / 我方套牌 / 出战卡组 | `my_deck_name` `find_user_deck` `read_user_deck` `MatchRecorder::my_deck_of` `hist_deck_name` `HistMatch::deck_name` | B-078；对局记录 header 的 `my_deck` |
| 卡组本 / 全部套牌缓存 | `DeckBook` `g_decks` `UserDeck` `read_user_decks` `deck_code_cards` `deck_book_load` `deck_book_save` | B-078；`live/decks.json` |
| 竞技场战绩 | `arena_result` | |
| 断线 / 重连 / 回放 | `on_disconnect` `resync` `rebase` `READ_FAIL_GRACE` | |
| 战斗日志 | `battle_log` `log_events` `log_destroyer` | |
| 动作流 / 操作 | `MatchAction` `action_events` `action_attacks` `filter_actions` | |
| 卡组代码 / 复制代码 | `deck_code` `import_id_of` `copy_to_clipboard` | |
| 对方完整卡组 | `opp_decklist` `opp_deck` | 只在对局结束后给出 |
| 战报 / 导出战报 / 复盘文本 | `hist_report` `hist_write_report` `BTN_HI_REPORT_SAVE` | B-038；命令行 `--export-report` |
| 结算段位 / 段位变化 / 星数 / 军官俱乐部名次 | `RankEnd` `rank_end` `rank_result` `hist_rank_text` | B-076；EndDetails，未实测 |
| 统计 / 统计页 / 胜率 / 套牌胜率 / 卡组对阵 | `draw_stats_page` `stats_by_mode` `stats_by_deck` `stats_matchups` `StatRow` | B-069；数据来自 `g_hist` |
| 排行榜 / 天梯排行 / 前 100 / 名次变化 | `LeaderBoard` `read_leaderboards` `LeaderLog` `board_trend` `board_scan` | B-076；读取层按反射通用地找，见 MAINTENANCE.md 第 8 节 |

## 竞技场

| 中文 | 标识符 | 入口 / 说明 |
| --- | --- | --- |
| 竞技场页 / 评分编辑 | `draw_arena_page` `arena_page_button` `arena_char` `arena_key` `ArEdit` | 自绘输入框 |
| 竞技场评分 / 评分 | `ArenaRatings` `arena_rating_of` `arena_parse` `arena_json` | 格式见 ARENA_RATINGS.md |
| 评分方案 / 内置方案 | `ArenaSet` `arena_scan_sets` `arena_switch` `arena_readonly` `g_draft_sets` | |
| 导入 / 导出评分 | `arena_import` `arena_export` | |
| 选牌 / 选牌提示 | `draft_hint` `DraftHint` `OVP_DRAFT` `ov_paint_draft` `read_draft` | |
| 选牌界面位置 / 相机投影 | `draft_geometry` `read_pov` `project` | |
| 选牌记录 / 选牌回放 / 逐轮回看 | `DraftRecorder` `g_draft_rec` `draft_parse` `DraftRun` `draw_draft_page` `draft_page_button` | B-077；`live/drafts/*.jsonl` |
| 对手卡组 / 当前对手 / 导入对手卡组 | `OppDeck` `OppDeckBook` `g_opp` `oppdeck_parse` `oppdeck_add` `oppdeck_set_active` `oppdeck_poll` `draw_oppdeck_page` | B-089；`live/opp_decks.json` |
| 对手卡组提示（还没出现的牌） | `OppImportInfo` `opp_import_info` `ov_oppdeck_rows` `OVP_OPPDECK` | B-089 |
| 张数上限 / 稀有度 | `kRarityMaxCopies` `arena_max_copies` `arena_is_flat` | |

## 读取层、主窗口与工具

| 中文 | 标识符 | 入口 / 说明 |
| --- | --- | --- |
| 读取层 / 读内存 | `Reader` `take_snapshot` `read_match` `read_battle_state` | reader.hpp |
| 连接游戏 / 附加 / 门禁 | `attach` `gate_remote_hash` `kProfiles` `locate_by_signature` | |
| 反射 / 偏移 | `resolve_layout` `Layout` `find_property` | 非标准 FField 布局，见 MAINTENANCE.md |
| 快照 / 原始快照 | `Snapshot` `ZoneCard` `map_card_zone` | |
| 快照文件 | `write_snapshot` `write_status_snapshot` | `live/snapshot.json` |
| 轮询 / 后台线程 | `poll_loop` `POLL_MS` | |
| 共享状态 / 加锁 | `AppState` `g_app` | |
| 主窗口 / 实时记牌页 | `draw` `g_page` `PAGE_LIVE` `wndproc` | |
| 按钮 / 命中测试 | `ButtonId` `g_buttons` `button_at` | |
| 面板滚动 | `Scroller` `PanelScroll` `g_scroll` | |
| 配色 / 绘图原语 | `fill_round` `card_tile` `panel` `list_row` | `namespace ui` 是配色 |
| 缩放 / DPI | `g_scale` `g_ov_k` | |
| 卡牌数据 / 卡名 / 中文名 | `detail_of` `zh_of` `CardDetail` `kCardTitles` `strip_variant` | |
| 演示数据 | `fill_demo` `demo_draft` | `--demo` |
| 自检 | `run_filter_selftest` | 用例按 `// ---- 主题 ----` 分段 |
| 命令行 / 诊断参数 | `run_cli_console` `run_cli_gdi` | |
| 截图渲染 | `save_png` | `--render-png` |
| 模拟器研究记录 / 随机流种子 | `read_card_rng` `diag-sim-trace` | B-054；含隐藏信息，只写 `live/simtrace`，不进任何输出 |
| 模拟器导出 / 离线模拟器数据 | `dump_sim_data` | B-054；命令行 `--dump-sim-data`，格式见 DATA_FORMATS.md 第 3 节，结论见 SIMULATOR.md |
| 静态卡库顺序（模拟器候选池顺序） | `read_static_order` `static_order` `save_static_order` | B-084；全局卡库数据，对局记录 header 写哈希、内容在 `live/static_order`，见 SIMULATOR.md 3.4 |
| 我方手牌位置号（模拟器校正手牌顺序） | `hand_slot` `state_event` | B-085；模拟器侧 `RecordReplayer._fix_my_hand_slots`；对局记录 `state.me.hand[].slot`，见 SIMULATOR.md 3.5 |

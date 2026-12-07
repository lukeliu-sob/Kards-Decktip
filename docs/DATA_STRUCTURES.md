# 核心数据结构

按数据流顺序：读取层 `Snapshot` → 隔离层 `TrackerView` → 跨帧 `MatchTracker` / `MatchRecorder` → 界面汇总。
字段注释以代码为准，这里写**不变量、约定和容易踩的坑**。代码位置见 [ARCHITECTURE.md](ARCHITECTURE.md)。

## 0. 约定（先读这一节）

### side / 归属方下标——四套编码，别混

| 编码 | 取值 | 出现在 |
| --- | --- | --- |
| 游戏 `ESideEnum` | 0 NotAvailable · 1 left · 2 right | `Card.side`、`Snapshot.winner_side` / `starting_side`、`MatchRecorder.winner` |
| 左右下标 | 0 left · 1 right | `Snapshot.zones[owner]`、`deck_ids_left/right`、`main_faction[]` / `hq_damaged_turn[]` / `fatigue[]` / `destroyed[]` / `slots_lost[]`、`DeckWatch.placed[]`、`MatchRecorder.prev_hq[]` 等 |
| 本地方 | `Snapshot.local_side`：0 left · 1 right · -1 不在对局 | 由 reader 把 `LocalPlayerSide`（1/2）换算而来 |
| 我 / 对方 | `TrackerView.mine` / `.opp`：**左右下标**，用于索引 `v.s.zones[...]`；`MatchRecorder::St.side`：0 我方 · 1 对方 | 记牌与记录逻辑 |

换算：`左右下标 = ESideEnum - 1`；`v.mine = (local_side == 1) ? 1 : 0`，`v.opp = 1 - v.mine`；
`MatchRecorder.mine_lr` 保存我方的左右下标。`v.s.zones[v.opp][LOC_HAND]` 这种写法是对的，`zones[1]` 不一定是对方。

### 牌区

`reader.hpp` 的 `ZONE_*` 与 `src/tracker_view.hpp` 的 `LOC_*` 是同一组值：

```
0 HAND 手牌   1 DECK 牌库   2 HQ 总部区（含支援线上的单位）   3 GRAVE 弃牌   4 FRONT 前线
LOC_NAMES = {"hand","deck","hq","discard","frontline"}
```

`map_card_zone(side, location, owner, zone)` 把 `ECardLocationEnum` 映射到 (左右下标, ZONE_*)；前线双方共用，按 `side` 定归属；
无法映射时返回 false（该卡不进 `zones`）。`Snapshot.zones` 声明为 `[2][8]`，只用 0~4；自检用 `zones[0][5]` 验证未知区会被丢弃。

公开区 = HQ / FRONT / GRAVE（`MatchRecorder::is_public`）；隐藏区 = HAND / DECK。

### 卡牌实例 id

- `< 1000`：开局套牌（含总部卡）。
- `>= 1000`：局内生成，`id = 生成回合 × 1000 + 本回合序号`，双方共用计数（`id_generated` / `id_gen_turn` / `id_gen_seq`）。
  生成回合 ≠ 打出回合：早先生成、之后才打出的牌按打出时的回合算。
- 回合：本文档、代码与记录文件里的 `turn` 都是**游戏回合计数**（每方行动一次加 1）；界面显示一律换算成完整回合 `turn_round(turn)`
  （游戏回合 1、2 → 第 1 回合，0 = 开局前），见 CLAUDE.md“约束”。
- id 本身不含卡名，所以对方隐藏区的 id 可以向下游传递（用于跨帧识别）；**卡名**才是需要隔离的信息。

### 卡名

- 内部名形如 `card_<类型>_<stem>[_变体]`，例如 `card_unit_panzer_iii_f`、`card_event_overcast_bal`。
  总部卡以 `card_location_` 开头（`is_hq_card`），不计入“出牌”。
- 变体后缀 `_(bal\d*|cam\d*|tut|test\d*|skirm|inv|new\d*|eg|brawl.*)$` 由 `strip_variant` 去掉（与 `gen_data_inc.py` 同一正则）。
- 中文名查询：`zh_of(id)` 先取 `detail_of(id)->title`（更准，含拼写容错），没有再查 `kCardTitles`
  （旧表里有错位的垃圾值：≤2 字节、以 `card_` 开头或含 `_` 的都当作没有）；返回空串时界面显示内部名。
- 空字符串 `""` 在所有结构里都表示“卡名未知 / 不可见”。

## 1. 读取层（reader.hpp）

### `Card`（Reader 内部，每帧从 `AllCardsInBattle` 读出）

`ptr`、`card_id`、`name`（`BaseCardObject.Name` 的 FName 文本）、`side`（ESideEnum）、`location`（ECardLocationEnum）、
`slot`（`locationNumber`）、`seen`（`cardSeen`）、`revealed`（`isRevealed`）、`spawner`（生成者 id，-1 = 无 / 不支持；
当前客户端没有生成者字段，由战斗日志 `history_sources` 给局内生成的牌补上，见 MAINTENANCE.md“战斗日志”）、
`spawn_sig`（`spawnCardChosen` 的哈希，只用来检测时机，不保留文字）、战斗数值 `max_attack` / `max_defense` / `attack_count` / `target`、
费用 `cost` / `cost_buff`、`eff_cost`（由 `buffsFromCards` 的 `kredit_SetValue` / `kredit_permBuff` / `kredit_tempBuffGive` 还原的手牌/牌库实际花费，仅对我方与对方已揭示明牌计算；未反射到或未揭示对方牌为 -1）、`op_count`（`customJson` 里的 `operationCount`，豹式防磁的本局行动次数；没有这个键为 -1，`ZoneCard` 同名字段）、
`covert`（`hasCovert`：1 / 0，-1 = 未反射到；隐蔽中 = `covert == 1` 且未 `revealed`，见 `covert_hidden`）。所有“仅反射”的字段默认 -1。

### `ZoneCard` / `Zone`

`Card` 的精简拷贝，放进 `Snapshot`：`{id, name, slot, seen, revealed, spawner, spawn_sig, max_attack, max_defense, attack_count, target, cost, cost_buff, op_count, covert, eff_cost}`。
**聚合初始化按位置**：`{id, name, slot, seen}` 是常见的简写（自检、`fill_demo` 里大量使用），加字段时只能往后加并给默认值。
`Zone = std::vector<ZoneCard>`。

### `DamageEntry`

`BP_BoardCard_C` 伤害队列里的一条：`id`（受伤的牌）、`amount`、`heal`（bPositive，不可靠）、`new_value`（结算后血量）、
`attacker`、`kind`（"damage" / "gain" / "set"）、`shock`、`time`（同一条的唯一键）。约 5 秒后从游戏里清空。

### `BattleLogEntry`

战斗日志（`BP_History_C`）的一条：`idx`（条目序号，从 1 起）、`type`（`EntryType`）、`inst`（发起者 id）、
`owner`（`OwnedByME`：1 我方 0 对方 -1 未读到）、`turn`（第一次读到时的回合，接入时已有的为 -1）、`affected`（受影响的牌 id）。
只有 id：条目里的卡牌快照对象不读（对方被抽到 / 被开发的牌的快照是隐藏信息）。`make_tracker_view` 原样保留 id
（与 `opp_hand_ids` / `opp_spawner` 同级），不在对局时清空；卡名一律由下游按可见性另取。

### `DraftOption` / `DraftState`

竞技场选牌界面（`Reader::read_draft`，MAINTENANCE.md 第 7 节“选牌过程”）：`supported`（选牌界面类已加载）、`found`（有界面实例）、
`can_pick` / `total`（`CanPick` / `TotalCardCount`，-1 = 未读到）、`options`（本轮候选 `DraftOption{name, index, copies, cx, cy, w, h}`，按界面位置；`name` 空 = 读不出卡名；`copies` = 选它得到几张；
`cx / cy / w / h` = 卡牌在画面上的中心与大小，占视口的比例，按相机投影得到，`cx < 0` = 未知）、
`picked`（已选的牌：内部卡名 → 张数，取 `PickedCards` 值对象的 `CardCount`）/ `picked_total` / `picked_supported`、`source`（候选取自 `CurrentCards` 还是 `BP_DraftingCard_C` 对象，诊断用）。

### `Snapshot`

| 字段 | 说明 |
| --- | --- |
| `client`, `pid` | `"official"` / `"steam"` / `"?"` |
| `local_side` | 0 / 1 / -1（见第 0 节）。-1 时下游不得显示任何牌 |
| `turn`, `finished` | `CurrentTurnNumberInBattle`、`MatchFinished` |
| `deck_left`, `deck_right` | 牌库张数 |
| `deck_ids_left/right` | 权威牌库顺序（`DeckCardIDs_*`），元素 slot = 数组下标，**是隐藏信息** |
| `zones[2][8]` | [左右下标][ZONE_*]，按 slot 排序 |
| `match_key` | GameState 对象地址，换局即变（`MatchTracker` / `DeckWatch` / `MatchRecorder` 都用它判断换局） |
| `stable` | 连读两次一致；`false` 时下游仍会收到这一帧（`MatchRecorder` 会跳过不稳定帧） |
| `revealed_supported`, `covert_supported`, `spawner_prop`, `spawn_chosen_supported`, `destroyed_supported`, `damage_supported` | 功能可用性（反射是否成功） |
| `winner_side`, `pregame_state`, `local_turn`, `starting_side` | 对局状态，-1 = 不支持 |
| `main_faction[2]`, `ally_faction[2]` | EFactionEnum。**对方盟国是隐藏信息**，不要直接显示 |
| `hq_damaged_turn[2]`, `fatigue[2]`, `destroyed[2]`, `op_kredits_spent`, `slots_lost[2]` | 战斗 / 费用字段 |
| `ui_kredits_mine`, `ui_kredits_enemy` | HUD 显示的费用（真值，但有 2~4 秒动画延迟） |
| `damage` | 当前伤害队列（全部场上牌） |
| `battle_log`, `battle_log_supported` | 本局战斗日志（`BattleLogEntry`，按序号升序）；`supported` = 找到当前局的 `BP_History_C` 且布局反射成功 |
| `actions`, `actions_supported` | 本局动作流（`MatchAction{idx, action_id, type, player, data, subs}`，`data` / `subs[].values` 是 `ActionKV{name, value, text}`，子动作 `MatchSubAction{name, values}`），原值，**含隐藏信息**（动作参数里的两位卡牌代码、子动作里对方隐藏牌的 `cardType`）；`make_tracker_view` 过滤成 `TrackerView.actions` 后清空。`supported` = 找到当前局的 `BP_OnlineMatch_C` 且布局反射成功 |
| `exe_digest` | 游戏 EXE 的 SHA-256（游戏版本标识；对局记录 header 的 `game_build` 取前 16 位） |
| `game_mode`, `mode_raw` | 主菜单选中的对局模式 `WBP_NUI_Playbar_C.SelectedGameMode`（`E_GameMode`：1 训练 2 对战 3 竞技场 4 战役 6 战斗代码 8 锦标赛，-1 未读到）；模式候选字段的原值（每局读一次，MAINTENANCE.md“预备模式”）。都进对局记录 header 的 `mode` |
| `draft` | 竞技场选牌界面（`DraftState`，见下）。不在对局时也读；选牌界面上本来就看得到的信息，`make_tracker_view` 原样保留；`DraftRecorder` 据此写选牌记录（B-077） |
| `boards` / `boards_supported` | 读到的排行榜（`LeaderBoard{kind, source, score_field, rows: LeaderRow{rank, name, score, wins}}`，B-076）。游戏里打开过的排行榜，公开信息，与对局无关，`make_tracker_view` 原样保留；对局中沿用对局前读到的 |
| `rank_end` | 上一局的结算段位（`RankEnd`：`old_/new_rank`、`old_/new_stars`、`old_/new_club_rank`、`old_/new_club_elo`、`season_wins`，-1 = 没有；`valid()` / `sig()`）。`MatchRecorder` 开局记下、footer 后变化时写 `rank_result` |
| `error` | 非空 = 本帧失败（`poll_loop` 在 `ReaderError` 时也会写这里） |

## 2. 隔离层（`src/tracker_view.hpp`，`// ---- tracker filter`）

### `DeckWatch`（别名 `DeckOrientation`）

吃原始 `Snapshot`，跨帧保存双方牌库 id 序列。对外只暴露：

- `top`：`TOP_UNKNOWN` / `TOP_FRONT` / `TOP_BACK`，`DeckCardIDs` 哪一端是牌库顶。观察到两次“恰好少一张、其余顺序不变”后确定，跨局保留（引擎常量）。
- `placed[左右下标]`：`id → PlacedRec{id, name, end, turn, name_ok, from_pub, atk, def}`，效果放到牌库端部的牌。`name` 只在玩家本来就知道时非空；
  `name_ok` = 玩家知道是哪张（那一帧卡牌表里还没有卡名时，之后几帧补上）；`from_pub` = 从公开区或对方手牌明牌放回牌库。
- `shuffled[左右下标]`：洗入（新出现在中段）或洗牌后失去位置的置顶牌；入库时若身材已知（流星复制 / 公开区增益单位洗回）会定格在 `atk / def`，被暗抽进手牌也不会因身材消失而泄露抽牌时机。
- `start_names[左右下标]`：开局套牌（id < 1000，不含总部）id → 首次读到的卡名，逐帧累积（被转换掉的原卡之后读不到也留着）。
  含隐藏信息，只给 `make_tracker_view` 在对局结束后汇总 `opp_decklist`。
- 内部：`prev[]`（上一帧序列）、`ever`、`pub_prev` / `seen_hand_prev`（上一帧公开区 / 对方手牌明牌 id）、`top_stat_buff[]`（是否发生过按牌库顶顺序增益身材的效果）、`original`（开局已存在的 id，起手换牌不算洗入）、
  `first_seen` / `off_deck`（id 首次出现的帧 / 在牌库以外出现过）：新生成的牌可能比 `DeckCardIDs` 早一两帧出现在卡牌表的牌库区，
  只在牌库区出现过、3 帧内才出现的 id 仍算新牌（卡名可见）。

### `KnownCard`

`{id, name, pos, cost, atk, def, cost_exact}`，`pos` = 距牌库顶第几张（1 = 顶），-1 = 位置未知。
`cost` / `atk` / `def`（当前费用、卡面攻防）只有游戏明牌的牌才带出（`isRevealed` / `cardSeen`；B-095）：`cost_exact` 为真表示读取层已由 `buffsFromCards` 算出精确花费；
置顶 / 洗入 / 曾公开记忆的牌不是明牌，一律 -1，即使读取层读到了数值。

### `TrackerView`（`make_tracker_view` 的输出，下游唯一入口）

| 字段 | 内容 / 不变量 |
| --- | --- |
| `s` | 过滤后的 `Snapshot`：对方 HAND / DECK 区、对方 ZONE ≥ 5 与 `deck_ids_<对方>` 清空；我方牌库按卡名排序、slot = -1；不在对局时所有区清空；对方场上隐蔽中的单位（`covert_hidden`）留在 HQ / FRONT 区，但 `name` 空、`max_attack` / `max_defense` / `cost` / `spawner` = -1、`spawn_sig` = 0（`covert` / `revealed` / `slot` 保留），也不进 `visible_names` |
| `in_match` | `local_side` 为 0 / 1 |
| `mine`, `opp` | 左右下标 |
| `opp_hand_count`, `opp_deck_count` | 对方张数 |
| `deck_top` | 同 `DeckWatch.top` |
| `opp_all_ids`, `opp_hand_ids`, `opp_deck_ids_top_first` | 只有 id。`deck_top` 未知时为原始顺序，下游不得据此给位置 |
| `opp_deck_revealed`, `opp_hand_revealed`, `my_deck_revealed` | 游戏标记为明牌的牌（对方手牌用 `opp_hand_shown` = `revealed \|\| seen`） |
| `opp_deck_placed`, `my_deck_placed` | 置顶记录，带实时位置；`name` 空 = 未知卡牌 |
| `opp_deck_shuffled`, `my_deck_shuffled` | 已知在库、位置未知（只含有名字的） |
| `opp_placed_named` | 对方牌库有名字的置顶记录（含已被抽走的），供手牌记忆 |
| `deck_stats` | 牌库里的牌 id → 身材（攻 / 防），只放玩家看得到身材的牌（如流星的复制）；`MatchTracker` 拿来给 `DeckEntry` / `KnownRow` 的 `atk` / `def` |
| `opp_spawner` | 对方隐藏区牌 id → 生成者 id（不含被生成牌的卡名） |
| `visible_names` | 玩家看得到的 id → 卡名（双方公开区 + 我方全部） |
| `opp_spawn_sig` | 对方公开区牌 id → `spawnCardChosen` 哈希 |
| `opp_weather` | 对方手牌里的天气牌 id → 系别 `WX_*`（不含卡名 / 费用档） |
| `opp_decklist` | 对方完整开局卡组（卡名 → 张数，不含总部 / 生成牌）：只在 `raw.finished`（对局结束，游戏可复制对方卡组）时给出，取 `DeckWatch.start_names` + 本帧；对局进行中恒为空。`MatchRecorder` 据此写 `opp_deck` 事件 |
| `actions` | 过滤后的动作流（`ViewAction`，`filter_actions`）：`type` 完整名（对方的缩写已展开）、`side`（0 我 / 1 对 / -1 未知，按玩家 id）、`turn`（本条及之前的 `XActionStartOfTurn` 条数）、`args`（按类型解释的参数：card / slot / target / attacker / selected / choice（只有我方）/ side / reason / winner_side / player，值为原文字；卡牌代码与计时键不带出）、`subs`（我方操作的子动作；本条 `cardID` 不是玩家看得到的牌时，`card*` 键里的 `card_…` 卡名与 `customName*` / `customJson` 清空） |

## 3. 卡牌数据（`.inc`，见 DATA_FORMATS.md 第 2 节）

- `CardTitle{id, zh}` — `kCardTitles[]`，`zh_of` 用。
- `CardDetail{id, title, text, type, nation, rarity, cost, op, atk, def}` — `kCardDetails[]`，`detail_of`（精确 → `detail_fuzzy` 拼写容错）。数值 -1 = 无。
  `type` / `nation` / `rarity` 是中文（如 `"指令"`、`"德国"`、`"精英"`），代码里直接 `strcmp` 中文字面量。
- `CardKey{key, idx}` — `kCardKeys[]`，拼写容错索引（`"n"+字母数字归一` / `"s"+辅音骨架` → `kCardDetails` 下标）。
- `CardGen{id, kind, deck, label, cands, shown, count, rcands}` — `kCardGens[]`，`gen_of`（变体回退本体）。
  `kind` = `GenKind`：`GEN_FIXED` 0 卡面指定 · `GEN_FORECAST` 1 预报 · `GEN_POOL` 2 候选池 · `GEN_NOTE` 3 只有规则说明。
  `cands` / `rcands` 是 `'|'` 分隔的内部名；用 `gen_cands(gn)` 取（预备模式下自动并入 `rcands`），`gen_certain(gn)` 取唯一确定的卡名。
- `kReservedCards[]` — 已排序的 reserved 内部名，`is_reserved_card` 二分查找。
- 所有数组按 `id` 字典序排序，查找是二分；手改 `.inc` 打乱顺序会导致查不到。

## 4. 跨帧记牌（`MatchTracker`）

只消费 `TrackerView`。`update(v)` 每帧调用；`match_key` 变化或回合倒退时 `reset`。

| 字段 | 说明 |
| --- | --- |
| `key`, `last_turn`, `frame` | 当前对局、上一帧回合、本局帧计数 |
| `opp_copies` / `index` | 对方每张公开过的实体牌 `PlayedCopy{id, name, first_turn, loc_now, origin, seq}`；`loc_now = WHERE_GONE(-1)` 表示已移出 |
| `opp_groups` | 按卡名汇总的 `PlayedGroup`（最近出现的在前），界面“对方本局已出牌”与 `snapshot.json.opponent_played` 的来源 |
| `known_name`, `known_why` | 对方曾公开 / 明牌 / 置顶的 id → 卡名 / `KnownWhy`。回到隐藏区后仍认得 |
| `known` | 当前帧的已知牌行 `KnownRow{section, pos, id, name, why, src, atk, def, how, exact, cost, maybe_cost, cost_exact}`：`section` = `KNOWN_OPP_DECK` / `KNOWN_OPP_HAND` / `KNOWN_MY_DECK`；`why` = `WHY_REVEALED` / `WHY_SEEN` / `WHY_PLACED` / `WHY_SHUFFLED`；`name` 空 = 未知卡牌。明牌行优先用 `buffsFromCards` 算出的精确花费（`cost_exact`），未反射到时按改费记录回退推算（`opp_cost_fix` / `my_cost_fix`）；已知卡名的置顶 / 洗入 / 回手牌也按公开衍生来源规则与改费记录标出已知花费变动；`maybe_cost` 是可能改了花费但不确定的来源 |
| `baseline`, `baseline_set`, `baseline_exact` | 首帧对方全部 id（已排序）。现在来源主要按 id 规则判定，基线是兜底 |
| `my_deck`, `my_deck_total` | 我方牌库按卡名汇总 `DeckEntry{name, count, shuffled, atk, def, cost, gen, src, how, exact}`，按费用升序（同费按卡名，开局套牌在衍生牌前）。同名牌按 费用 / 身材 / 来源 分行；`gen` = 局内生成，`src` 来自 `my_src`。`cost` 优先取读取层由 `buffsFromCards` 还原的 `ZoneCard.eff_cost`，不支持时回退到 `my_cost_fix` + `ZoneCard.cost`；费用被效果改过的与同名原价牌分开计数，界面注明“花费 0（卡面 3）” |
| `my_src`, `my_gen_first` | 我方衍生牌的来源 `MySrc{src, how, exact}`（`resolve_my_sources`）：转换配对 > 生成者（战斗日志，`HOW_FIELD`，来源卡须见过）> 出牌顺序对齐（`order_src`）> 同回合时间窗口推测（来源卡候选须包含该牌，我方出牌优先；推测结果确定后不再改）。也写进 `KnownRow.src / how / exact`（我方牌库顶行） |
| `conv`, `converted_from`, `conv_leave`, `conv_born`, `loc_prev`, `ever_seen`, `conv_log_done` | 转换配对（`track_converts`；战斗日志里转换牌的 `multipletargets` 条目优先）：新 id → 执行转换的卡；被转换掉的原卡 id（从 `plays` / `recent_pub` 里去掉，不算出牌）。接入前的转换按日志回放（`conv_log_done` 记已回放的条目；原卡取不在任何区的受影响牌，可能为 -1） |
| `gen_rec` / `gen_hints` | 对方局内生成、在隐藏区的牌的归因 `GenHint`（`gen_hints` 是当前仍在对方手牌 / 牌库的，最新在前） |
| `recent_pub`, `plays`, `pub_seen_all`, `gen_vis`, `order_src`, `seen_names`, `sig_prev`, `spawn_events` | 归因用的中间状态 |
| `reserve_mode`, `reserve_evidence` | 预备模式判定（同时写全局 `g_reserve_mode`） |
| `covert` | 对方场上隐蔽中的单位（`track_covert`）：id → `CovertRec{since, miss}`，`since` = 首次见到的游戏回合（-1 = 接入第一帧就在场），揭示 / 离场 `COVERT_MISS_FRAMES`（4）帧后删除 |
| `dead`, `dead_ids[2]`, `attach_turn` | 被消灭的单位 `DeadUnit{id, side(左右下标), name, turn, grants, stripped}`（来自 `Snapshot.destroyed`，`turn = -1` 为接入前；`name` 只取 `seen_names`），消灭时身上的授予亡计一并拷下 |
| `gv_prev`, `gv_grave`, `gv_missing`, `gv_gone` | 坟场（`track_grave`，只在稳定帧更新）：上一帧每个 id 的位置 `GvLoc{side, loc, name}`（对方隐藏区的牌 `name` 取 `known_name`，不认得为空）；进弃牌区的 id → `GvRec{side, from, name, turn, frame}`（`from` = 进入前所在区，-1 未知；`turn` -1 = 接入前）；不在任何区的 id 先进 `gv_missing`，`GV_GONE_FRAMES`（4）帧后进 `gv_gone`，重新出现即删除 |
| `intel_obs`, `intel` | 对方牌库情报（`track_intel`）：我方打出巨人计算机 / 夜袭 / ORP 闪电号 / 直布罗陀巨岩的一次出牌一条观察 `IntelObs{src, turn, deck, copies, seen}`（`deck` = 当时对方牌库的 id，`copies` = 我方复制 id → 卡名；复制按 `my_src` 认，巨人计算机 / 夜袭 / ORP 闪电号只认指令（夜袭上场的突击队不算；Bf 109 G FI 是从对方卡组直接抽走，不算情报），直布罗陀巨岩按 id 顺序取每次出牌的第 1 张，且须是我方在该回合打出的；动作流里有这次出牌第 1 段的选项（我方子动作 `SelectCardToDrawPending.spawnCards`）时改用全部选项，记在 `seen`，不再只认选中的那张）。`intel` 每帧重算 `IntelRow{name, src, turn, n, exact, copies}`：巨人计算机可能重复复制同一张牌，所以同名复制不论几张都只算 1 张——`n` = 1 − 当时在库、后来认出是同名的 id 数，且不超过当时在库、现在仍在库且卡名未知的 id 数（即 `n` 只有 0 / 1，0 不列出）；同名跨观察也只算 1 张；`copies` = 仍有效的观察里一共复制到几张，只用于说明 |
| `cmod`, `cost_pending`, `cost_notes`, `cost_log_done`, `cost_dead_seen`, `cost_prev_hand`, `cost_prev_out` | 我方手牌 / 牌库的效果改费（`track_costs`，规则 `kCostRules`）：`cmod` = id → `CostMod{cost, by, turn, all}`（改后的花费；`by` 最近一次来源，`all` 全部来源）；`cost_pending` = 等战斗日志给出被选中牌的“选中 1 张”类；`cost_notes` = `CostNote{src, turn, what}`，改了某张但不知道是哪张（随机 / 日志没对上），牌库窗显示；从场上 / 弃牌区回到手牌 / 牌库时清除该 id。接入时补上接入前的改费（`turn = -1`）：选中 1 张 / 抽出按日志回放，打出 / 亡计作用于整片牌的对开局套牌还原（规则见 MAINTENANCE.md“改费规则”），不确定的进 `cost_notes`（`CostNote.tail` 是提示后半句）；日志里之后上过场的牌不补。只改我方手牌的不进 `cost_notes`（游戏里手牌显示的就是改后花费） |
| `opp_hand_mods`, `ohm_log_done`, `ohm_dead_seen` | 对方手牌受到的改费（`track_opp_hand_costs`）：`OppHandMod{src, turn, what, ids, upto, random, rule, pre}`，`ids` = 效果发生时在对方手里、现在还在的 id（离开手牌即去掉，空了删除）；`upto` = 有筛选条件 / 接入前打出（只给上限），`random` = 随机 1 张，`rule` = `kCostRules` 里的规则，`pre` = 接入前 / 不确定当时手里有谁。悬浮窗手牌条底部按来源合并显示（`opp_hand_cost_notes` → `OvData.hand_notes`）；反制提示按 `rule` 算花费（`counter_cost`） |
| `cm_turn`, `cm_events`, `cm_excl`, `cm_fired`, `cm_fire_frames`, `cm_mine_prev`, `cm_opp_hand_prev`, `cm_opp_dead_prev`, `cm_ui_prev`, `cm_orders`, `cm_front_prev`, `cm_hq_prev`, `cm_started` | 反制排除（`track_counter_turn`，只在我方回合，换回合 / 对方回合清空）：我方牌的区与 `attack_count` 逐帧比较出时机 `CmEvent{frame, trig, kr, card, cond}`（`kr` = 前一帧对方界面费用，`cond` = 满足的 `CmCond`），`CM_SETTLE`（12 帧）后若期间没有反制触发，`kCmRules` 里时机与条件都符合的反制记入 `cm_excl`（卡名 → `CmExcl{kr, trig, card}`，取最高 `kr`）；对方手牌里的牌在我方回合进弃牌区且是反制 → `cm_fired`。`counter_info` 用 `cm_excluded(卡名, 最高可能花费)` / `cm_fired_now` 把反制移到 `CounterInfo.excluded` |
| `opp_deck_mods` | 对方卡组受到的改费（同在 `track_opp_hand_costs`，`kCostRules` 里 scope 含卡组、作用于对方的打出 / 亡计规则，如国民服役）：`OppDeckMod{src, rule, ids, pre}`，`ids` = 效果发生时对方卡组里的 id（接入前的再加上现在的手牌），之后抽到手里仍带着改动；离开手牌和卡组即去掉。只给反制提示用 |
| `ops`, `ops_prev`, `ops_unsure` | 我方场上豹式坦克 A 型 防磁装甲型的本局行动次数（`track_ops`：优先取游戏存的 `ZoneCard.op_count`；读不到时按移至前线 + 攻击次数增量数，回到手牌 / 牌库清零），乌拉尔类卡牌用它算目标花费 |
| `dr_grants`, `dr_stripped`, `dr_board_prev`, `dr_pending`, `dr_unresolved`, `dr_gen_zero` | 本局授予的亡计（`DrGrant{src, turn, twice, nation}`，按 `kDrGrantCards` 登记）；从场上回到手牌 / 牌库时清除。指定目标的授予优先取战斗日志里该牌的 `customability` 条目的受影响单位，其次等打出牌的 `target`，约 3 秒都读不到记入 `dr_unresolved`；
接入那一帧按日志补上接入前的授予（`turn = -1`）。`track_deaths` 每帧更新 |

`Origin`：`ORIGIN_UNKNOWN` 0 · `ORIGIN_DECK` 1 · `ORIGIN_DECK_GUESS` 2（中途接入、基线不精确）· `ORIGIN_GENERATED` 3；`origin_of(id)` 主要看 id 规则。

### `GenHint`

`{id, src, turn, where, frame, name, exact, how, wx}`：

- `src`：来源卡内部名，空 = 未能归因。
- `turn`：生成回合（来自 id）；`where`：`LOC_HAND` / `LOC_DECK`；`frame`：首次见到的帧。
- `name`：**只有**玩家能确定时才非空（明牌 / 曾公开 / 卡面唯一指定 `gen_certain`），开发 / 随机 / 多选一的结果必须为空。
- `exact` + `how`（`GenHow`）：`HOW_ORDER` 1 出牌顺序 × id 序号对齐（`align_by_order`）· `HOW_FIELD` 2 生成者字段 · `HOW_SPAWN` 3 `spawnCardChosen` 时机 ·
  `HOW_CONVERT` 4 转换配对（优先于其他归因；`name` 用 `conv_certain`，界面显示“由 X 转换”）；
  `HOW_TIME` 0 = 时间窗口推断（`exact = false`，界面显示“推测来自”）。天气牌用 `forecast_source`。
- 转换（`track_converts`，数据 `kCardConvs`）：转换后的牌是新实例（`ConvertCard` 返回 NewCardIDs），原卡进弃牌区或消失。
  同一方“原卡离开 + 新 id 出现在转换落点”在 ±8 帧内、且有执行转换的卡才算：同回合刚打出 / 触发的 `on_play` 转换牌（任一方）·
  原卡自己是 `self` 转换牌 · 场上的触发型转换牌（只认转换另一方、且不在原卡一方回合里的）。新牌卡名可见时须在 `into` 里。
  配对成功：新牌来源 = 执行转换的卡；原卡不进出牌顺序 / 时间窗口（否则原卡若是生成牌，会被误当成新牌的来源）。
- `wx`：天气系别（`WX_RAIN` / `WX_STORM` / `WX_SUNNY`），0 = 不是天气牌。

## 5. 对局记录（`MatchRecorder`，全局 `g_rec`）

只消费 `TrackerView` + `MatchTracker`。`update(v, tr)` 每帧；`begin` 写 header，`finish(reason, tr)` 写 footer，`on_disconnect` 处理断开。

- `St{side(0 我 / 1 对), loc, name, slot, atk, def, atk_count, target, cost, covert}`：上一帧每张牌的状态，`state` 以 id 为键；
  `covert` = 对方场上隐蔽中的单位（由 true 变 false 且有了卡名时写 `reveal` 事件）。
  对方隐藏区的牌 `name` 恒为空，除非玩家认得。
- 输出：`dir` 非空时写 `dir/<开始时间>.jsonl`；`capture` 非空时把每行追加到该 vector（自检用）。`enabled = false`（`--no-record`）不写。
- 换局 / 去抖 / 调度 / 费用推算 / 反击推断的状态都是成员变量（`missing`、`votes`、`hq_*`、`attacked_*`、`inferred_turn` …），
  事件定义与排序规则见根目录 README“对局记录”。
- 重启接续（`try_resume`，`begin` 里调用）：返回 0 没有可接续的 / 1 已打开原文件 / 2 这一局已正常结束（`closed`）。接续时恢复
  `start_ms`（header 的 `start_unix_ms`，`t` 继续按原开局算）、`last_turn`（文件里最后的 `turn` 事件）、`hq_total`、`mull_stage`、`opp_deck_out`，
  已写过的动作 / 日志条目在 `act_out` / `log_seen` 里标 `RESUMED`（第一次再见到时只记签名、不重写）；不再写 header。
- 动作流：`act_out`（已输出的动作 idx → 签名；新动作立即输出，子动作补上后 revised 再输出）、`act_pre`（开始记录时已有的动作）、`act_gap`（已报过序号缺口的）、
  `act_attack_seen`；攻击去重 `act_attacks` / `frame_attacks`：键 (回合, 攻击者)，值为一边记下、另一边还没认领的次数。
  `action_events(v, &cur)` 在本帧最前面（卡名取本帧的 `cur`；出牌排在它造成的牌区变化之前，B-062），`action_attacks(v)` 随后、在 `battle_events` 之前（动作流先认领攻击）。
- 重新同步（B-052，`try_resume` 的重连分支）：常量 `RESYNC_WINDOW_S` / `RESYNC_MIN_ACTIONS` / `RESYNC_QUIET` / `RESYNC_MAX`；
  回放期状态 `resync_turn`（要追上的回合）/ `resync_quiet` / `resync_frames` / `resync_prev_turn` / `resync_prev_acts`；
  `resync_tick(v, tr)` 在回放期每帧调用，`rebase` 重设比较基准（不记牌区变化，只补新动作）。
- 回合开始的局面快照（`state` 事件）：`state_pending`（待写的回合，-1 无）/ `state_wait`（已等的帧数），`STATE_SETTLE` / `STATE_MAX`，
  `state_event(v, tr)` 写出。
- 调度汇总：`mull_stage`（0 调度中 · 1 已结束、等换上的牌 · 2 已输出）、`mull_open` / `mull_ret` / `mull_drawn`（开局手牌 / 退回 / 换上的 id）、
  `mull_names`、`act_drawn`（动作流里抽到我方手里的牌，每帧在牌区比对之前从 `v.actions` 收集，不算换上的）；`mulligan_tick(v)` 在 `begin` 末尾与每帧末尾调用。

## 6. 界面汇总（主窗口与悬浮窗共用）

全部只读 `TrackerView` / `MatchTracker`：

- `OppDeckSummary`（`opp_deck_summary`）：`tops`（明牌 / 置顶的 `KnownRow*`，按顺序）、`inside`（`InDeck{name, why, src, n, atk, def, cost}`，洗入 / 曾公开放回按卡名合并）、
  `named` / `total` / `unknown` / `inside_n`。
- `HandSlot`（`opp_hand_slots`，按对方手牌顺序）：`{id, name, why, gen, src, turn, wx}`；`name` 空 = 未知。
- `HandGroup`（`group_hand`）：`kind` = `HG_UNKNOWN` 未知卡牌 ×N · `HG_NAMED` 明置的卡牌（同名合并）· `HG_DERIVED` 由来源卡 A 衍生（按来源 + 天气系别合并）。
- `OvData`（`ov_collect`）：`in_match`、`hand`、`hand_groups`、`my_rows` / `opp_rows`（`OvRow`：`SECTION` / `CARD` / `NOTE`，带 `badge` / `card` / `name` / `sub` / `right` / `count`）、
  `my_total`、`opp_total`、`opp_stats[2]`（未知 / 已知）、`atk` / `atk_lethal` / `fatigue` / `deck_left`（场攻 / 疲劳窗，0 我方 1 对方）、`up`（`UprisingInfo`，`uprising_info`）、`dr[2]`（`DrSummary`，0 我方 1 对方，`deathrattle_summary`）、`last[2]`（`LastDeadInfo`，0 我方 1 对方）、`upg`（`UpgradeInfo`）、`covert`（`CovertInfo`）、`grave[2]` / `grave_rows[2]`（`GraveInfo` 与坟场窗的 `OvRow` 列表，0 我方 1 对方）。
- `CovertInfo`（`covert_info(v, tr)`）：`relevant`、`supported`（`Snapshot.covert_supported`）、`units`（`CovertUnit{id, loc, pos, of, since, turns, at_least}`：
  阵线 `LOC_HQ` / `LOC_FRONT`、阵线里第几个 / 共几个对方单位（按 slot，不含总部）、首次见到的回合、`[since, 当前回合)` 里对方的回合数（先手方未知时按一半估），
  `at_least` = 接入前就在场、从接入回合起算）。不含卡名。
- `LastDeadInfo`（`last_dead_info(v, tr, side)`，side 为左右下标）：`count`、上一个单位 `id/name/turn`（`id = -1` 还没有，`name` 空 = 卡名未知）、
  上一个陆军 `gid/gname/gturn`（`gid == id` 表示同一个）、`ground_unsure`（之后还有卡名未知的单位被消灭）。来自 `MatchTracker.dead`（消灭顺序）。
- `GraveInfo`（`grave_info(v, tr, side)`，side 为左右下标）：`n[GC_COUNT]` / `total`、`rows`（`GraveRow{name, cat, count, cost, gen, src, how, exact, conv, turn}`，
  `cat` = `GC_PLAYED` 打出 · `GC_DEAD` 阵亡 · `GC_DISCARD` 弃置 · `GC_GONE` 移出对局 / 被转换；按类别、卡面花费、卡名排序，同类别同名同来源合并）、
  `auras`（`AuraRow{name, count, turn, cost, left}`：打出过的使总部获得能力的指令（`hq_grant_card` 按卡面“总部获得：”判定，本局持续），以及打出时改整片手牌 / 卡组花费的指令（`cost_aura_text`：`kCostRules` 的 CT_PLAY 规则，`cost` = 改了什么，总部能力为空；`left` = 还受影响的牌数：我方取 `cmod` 里 `all` 含它、还在手牌 / 牌库的，对方手牌取 `opp_hand_mods`，改对方牌库的或我方牌库有说不准的为 -1；为 0 时不列）；同名合并）。
  从手牌消失的反制（已放下、未触发）不列。弃牌区取当前 `v.s.zones[side][LOC_GRAVE]`，移出对局取 `MatchTracker.gv_gone`（只列有卡名的）。
  `gen`：我方按 id 规则，对方按 `origin_of`（与“对方本局已出牌”一致）。
- `UpgradeInfo`（`upgrade_info(v, tr)`）：我方手牌里每种乌拉尔类来源卡一段 `UpgradeSection{src, delta, faction, result_type, target_type, targets}`；
  `UpgradeTarget{id, name, front, cost, extra, cost_unsure, nation, cands}` 是我方场上（支援阵线 + 前线，不含总部卡）能被指向的单位（类型符合 `target_type`），`cost` 为结算花费 = 卡面花费 + `extra`（豹式防磁自身加的费，`cost_unsure` = 可能偏少；-1 = 不在 `kPoolUnits`），
  `nation` = 候选国家（`faction` -1 时同目标），`cands` = 该国家、类型 `result_type`（0 任意）、卡面花费 `cost + delta` 的可获得单位
  （空 = 衍生池不合法）。`upgrade_pool` 按（国家, 类型, 花费, 含 reserved）缓存。`upgrade_title` = 窗口标题（只列手牌里有的卡）。
- `UprisingInfo{relevant, total, side[2]}`：本局被消灭的波兰单位（双方）。`DrSummary`：步兵第七十三联队的窗口（`from_turn`）、
  `rows`（`DrEntry{id, name, turn, lines(DrLine{text, src}), extra}`，`src` 空 = 卡面自带）、`triggers`、`doubled` / `matsumoto` / `oita`、`unresolved`、`pre_attach`。
- `DraftHint`（`draft_hint_enabled(v.s.draft)` → `draft_hint(ds, 各启用方案的评分)`，只在不在对局时由 `ov_collect` 算进 `OvData.draft`）：`active`、
  `cols`（启用的评分方案名，`g_draft_sets` 的顺序，一列一个）、`opts`（`DraftPick{card, nth, max, copies, nation, full, top, sc, cx/cy/w/h}`：`nth` = 已选张数 + 1；评分取第 `kth()` = min(nth + copies − 1, max) 张的分（评分是张数的分段函数，“×2”不累加）；
  `nation` ≠ 0 = 总部候选，评分取国家评分（`nation:<国家>`）；`full` = 已到稀有度上限；
  `sc[列]` = `DraftScore{rated, best, rating}`，按 `nth` 取该方案的区间评分（`arena_rating_of`，变体后缀退回基础 id），`best` = 该方案本轮最高分
  （至少两个候选有评分且分数不全相同时才标）；`top` = 每个标出了最高分的方案里它都最高，整行强调）、`picked` / `picked_known`。
- `OvWin`：持久 `fx` / `fy` / `fh`（游戏客户区比例，<0 = 默认）+ 运行时滚动、屏幕矩形、DIB、拖动区。

## 7. 共享状态（`AppState g_app`）

`mtx` 保护以下全部：`status` / `status_kind`（0 等待 1 连接 2 错误）/ `status_detail`、`view`、`tracker`、`hovers`（主窗口悬停矩形）、
`images`（卡图缓存，`Gdiplus::Image*`，UI 线程用）。`stop` / `reconnect` 是原子量。`g_rec` 也只在持 `g_app.mtx` 时使用。

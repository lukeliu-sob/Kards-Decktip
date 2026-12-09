# 文件格式

输入数据（`app_cpp/data/`）→ 生成的 C++ 表（`.inc`）→ 运行时输出（`live/`）。
所有 JSON 都是 UTF-8；Python 读写时显式 `encoding="utf-8"`。流水线的运行顺序见下面第 0 节。

## 0. 生成流水线

```
assets/db/cards.db + ../../kards-reverse（仓库外）
   └─ python app_cpp/tools/extract_card_details.py   （一次性，结果已提交）
        → data/card_details.json, data/generators.json（底稿：卡面指定 / 预报 / 规则说明）
          id 全集 = cards.json 的键 + 卡图文件名 + 悬停表里去掉末尾编号能对上本地 id 的编号变体（如天气牌第 3 种 deluge3）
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
        → data/import_ids.json（游戏内部名 → 2 字符卡组代码标识，对局记录页“复制代码”用）
   └─ python app_cpp/tools/build_draft_pool.py [--from-game app_cpp/live/draft_pool_game.json | --from-config app_cpp/live/sim_data.json [--check]]
                                                     （卡池更新时运行，结果已提交；--from-game 先按游戏导出重写 arena_pool.json；
                                                      --from-config 改按服务器配置推出卡池（--dump-sim-data 的导出或对局记录 header），--check 只对比；对不上时报错不写）
        → data/draft_pool.json（按内部名；游戏里核对用 KardsTip.exe --diag-draft-pool）
data/card_aliases.json（手工维护：游戏现名 → 数据里的旧 id，现名沿用旧 id 的详情）
data/cards.json + 上面两个 json
   └─ python app_cpp/gen_data_inc.py
        → card_titles.inc, card_details.inc   （生成文件，已提交，勿手改）
assets/cards_by_set/*.avif + assets/db/cards.db
   └─ python app_cpp/tools/fill_card_art.py  （一次性，只补缺失）→ assets/cards/*.png
```

- 构建时 CMake 按依赖自动运行 `gen_data_inc.py`（`data/*.json` 或脚本比 `.inc` 新就重新生成，需要 Python 3）；生成的 `.inc` 要一起提交。
- 新增被 `gen_data_inc.py` 读取的 json 时，同时加进 `CMakeLists.txt` 里该自定义命令的 `DEPENDS`。
- 读 `cards.db` 要用只读 URI（`file:cards.db?mode=ro`），避免生成 WAL 附属文件。

## 1. 输入数据 `app_cpp/data/`

键一律是游戏内部卡名（`card_<类型>_<stem>[_变体]`）。

### `cards.json` — 内部名 → 中文卡名

```json
{ "card_event_7075_aluminium": "7075 铝", ... }
```

最初提取自原版助手的内嵌表，含少量错位的垃圾值（`zh_of` 会过滤）。→ `card_titles.inc`。

### `card_details.json` — 卡牌详情（`extract_card_details.py` 产出）

```json
"card_event_a_few_good_men": {
  "title": "好人寥寥", "text": "从 3 张随机美国精英单位中选择 1 张加入手牌。",
  "type": "指令", "nation": "美国", "rarity": "精英",
  "cost": 2, "op": -1, "atk": -1, "def": -1
}
```

- `type`：`指令` / `反制` / `坦克` / `步兵` / `火炮` / `战斗机` / `轰炸机` / 空串（总部等）；`nation` 含 `中立`。
- 数值 `-1` = 不适用（指令没有攻防、非单位没有行动费用 `op`）。
- 底稿来自网站卡牌库 `cards.db`，会落后于游戏的平衡更新；`extract_generators.py` 再用游戏类默认对象（`card_data.json`）
  校正 `cost` / `atk` / `def` / `op`（`sync_stats`，跳过 `cipher ≠ 0` 的加密数值）。卡面文字不校正。
  游戏更新改了数值后：游戏里重新 `--dump-card-data`，再跑 `extract_generators.py` 和 `gen_data_inc.py`。
- → `card_details.inc` 的 `kCardDetails[]` 和拼写容错索引 `kCardKeys[]`。

### `generators.json` — 衍生 / 开发来源卡的生成规则

```json
"card_event_a_few_good_men": {
  "kind": "pool",            // fixed 卡面指定 | forecast 预报 | pool 候选池 | note 只有规则说明
  "where": "hand",           // hand | deck：生成的牌进入哪里
  "label": "从 3 张随机美国精英单位中选择 1 张加入手牌。（候选按游戏规则列出）",
  "cands": ["card_unit_us_signal_corps", ...],   // 候选内部名（fixed 时通常 1 个）
  "count": 1,                // 一次结算生成几张；0 = 取决于对局（武装抵抗洗入的张数 = 溢出伤害）
  "shown": false,            // 洗入卡组时游戏会明示卡名（如复制自己）
  "dynamic": true,           // 可选：条件依赖对局（来源方主国、JSON 字段等），cands 为上界
  "rcands": [...],           // 可选：只在预备模式出现的候选（reserved 的牌）
  "enemy": true              // 可选：生成进出牌方对手的手牌 / 卡组（解放把“抵抗”洗入敌方卡组），只有 fixed
}
```

两步生成：`extract_card_details.py` 按卡面文本写底稿（`where` / `count` / `shown` 来自文本），
`extract_generators.py` 用游戏蓝图字节码改写 `kind` / `cands` / `label`，补 `dynamic` / `rcands`（规则见 MAINTENANCE.md 第 6 节）。
**手工修正应改脚本而不是 json**，否则下次重跑会被覆盖。→ `kCardGens[]`（`where == "deck"` → `deck = 1`，`enemy`）。
代码里 `gen_of` 只返回生成进自己这边的规则，`gen_enemy_of` 返回 `enemy` 的，`gen_any` 不分方向。

### `reserved.json` — reserved 卡名数组

```json
["card_event_aa_barrage", ...]
```

`extract_generators.py` 从类默认对象的 `isReserved` 写出（含变体）。→ `kReservedCards[]`，用于预备模式判定。

### `converters.json` — 转换（ConvertCard）的卡

```json
"card_unit_jagdpanzer_iv": {
  "into": ["card_event_production"],   // 卡面指定的转换结果（字节码里与 ConvertCard 同函数的卡名常量）；空 = 取决于对局
  "zone": "hand",                      // 新牌落点：hand / deck / board（按“转换”那一句的卡面文字）
  "self": false,                       // 转换的是这张卡自己（蚊式、第 123 步兵团、远距离交战…）
  "on_play": false                     // 打出（反制：触发）时转换；false = 场上触发型（四号坦克歼击车）
}
```

`extract_generators.py` 从 `card_data.json` 写出（字节码调用 `ConvertCard` 的卡牌类）。→ `kCardConvs[]`，
`MatchTracker.track_converts` 用它把转换来的新牌归到执行转换的卡（见 DATA_STRUCTURES.md 第 4 节）。
变体（`_bal` 等）运行时沿用本体。

### `unit_pool.json` — 单位卡池（乌拉尔类卡牌：乌拉尔工厂 / 红色旗帜 / 改装 / 同仇敌忾）与卡池里的反制

```json
{
  "sources": {
    "card_event_refit": {"delta": 3, "faction": -1, "result_type": 3, "target_type": 3, "reserved": 1}, ...
  },
  "units": {"card_unit_su_76": {"faction": 4, "type": 3, "cost": 3, "active": 1, "reserved": 0}, ...},
  "countermeasures": {"card_event_ultra": {"faction": 2, "cost": 3, "reserved": 0}, ...}
}
```

`tools/extract_unit_pool.py` 从 `card_data.json` 写出。`sources`：随机函数遍历 `GetAllActiveStaticCards` 并 `GetRandomCard`、
花费取 `tmpTarget.getAndDecryptKredit` 的卡（只收卡池里的，战役版不收）。`delta` = 花费差（`KreditsToSpawn = Add_IntInt(·, N)`；
`KreditsToCheck = 目标花费` 时为 0）；`faction` = 候选国家（`FactionToSpawn = tmpTarget.faction` 为 -1 = 同目标，常量为固定国家）；
`result_type` = 循环体里对候选的类型判断（`IsTank` 等 → ETypeEnum，0 = 任意单位）；`target_type` = `CanPlayFromHand` 里对目标的类型判断；
`reserved` = 来源卡自己是否 reserved。`units`：全部单位卡（`IsUnit`），`faction` = EFactionEnum、`type` = ETypeEnum、
`cost` = 类默认对象的 `kredits`（卡面花费）、`active` = 在 `GetAllActiveStaticCards(false, ·)` 里（卡组 1 / 8–10 / 12 / 13 / 15–22）。
→ `kPoolUnits[]` / `kUpgradeSources[]`，`upgrade_info` 运行时按目标单位过滤（reserved 的单位只在来源卡 reserved 或预备模式时算）。
`countermeasures`：卡池里（`GetAllActiveStaticCards(false, true)`）全部反制（`Type` = 11，ETypeEnum.gotcha），`faction` = EFactionEnum、
`cost` = 卡面花费；只能衍生得到的（如“惩戒”）、`_bal` 等变体不在里面。→ `kCounterCards[]`，反制提示（`counter_info`）按对方国家取
（reserved 的只在预备模式）。

### `card_aliases.json` — 改名的卡：游戏现在的内部名 → 数据里的旧 id

```json
{"card_unit_katzmann": "card_unit_katzmann_regiment", ...}
```

手工维护。游戏改了内部名、而 `card_details.json`（底稿来自网站数据）还是旧 id 时登记；每对都要先核对游戏数值
（`--dump-card-data` 的费用 / 攻防 / 国家 / 稀有度）一致。`gen_data_inc.py` 让现名沿用旧 id 的详情（现名已有详情时不覆盖），
`tools/build_draft_pool.py` 用它把中文卡名对到现名。

### `hq_nations.json` — 总部卡的国家

`{"card_location_stalingrad": 4, ...}`：总部卡内部名 → EFactionEnum。由 `tools/extract_hq_nations.py` 从 `--dump-card-data` 的导出
（`classes[*].card.faction`）生成（`card_details.json` 里总部卡没有国家）。→ `kHqNations[]`（`hq_nation_of`），竞技场选牌提示在选总部那一轮按它取国家评分。

### `import_ids.json` — 卡组代码标识

`{"card_unit_13e_dragons": "rV", ...}`：游戏内部名 → 2 字符 `import_id`（全库唯一，平衡补丁不变）。由 `tools/extract_import_ids.py`
从仓库外的 kards 卡牌库（`../kards/data/cards.db`：`card_rotation.game_id` → `cards.card_id` → `cards.import_id`，对不上的去掉
`card_unit_` / `card_event_` 前缀直查 `card_id`）生成；总部卡没有。→ `kImportIds[]`（`import_id_of`）。

卡组代码（`deck_code`，对局记录页“复制代码”）与游戏内“复制卡组”同格式：`%%{主国}{盟国}|{1 张};{2 张};{3 张};{4 张}`——
每组是该张数的卡的 `import_id` 直接拼接，空组也保留分号；国家是 1 位数字，等于 EFactionEnum（德 1 英 2 日 3 苏 4 美 5 法 6 意 7
波 8 芬 9），澳新写 `a`；不含总部（39 张）。有卡查不到代码时不复制。

### `draft_pool.json` — 竞技场卡池

```json
{
  "meta": {"total": 936, "formula": "...", "exile_in_pool": 9},
  "cards": {"card_event_a_few_good_men": {"rarity": "Elite", "nations": ["usa"]}, ...}
}
```

`tools/build_draft_pool.py` 由 `assets/arena_pool.json`（名单：`{"meta", "cards": [{"id"?, "name": 中文卡名, "rarity", "nations"}]}`）
生成，`meta` 原样保留。条目有 `id`（内部名）时直接按 id，没有时按中文卡名反查。`--from-game <导出>` 先用
`KardsTip.exe --dump-draft-pool` 的导出（`{"source", "filters", "total", "cards": [内部名…]}`，默认写 `live/`，不入库）重写
`arena_pool.json`：每条带 `id`，稀有度取游戏，国家沿用原名单（新进卡池的卡只有游戏里的单一国家，脚本列出来供手工补），
`meta` = `{total, source, filters}`。`rarity` = Standard / Limited / Special / Elite；`nations` = `faction_key` 的国家名，双国家的卡（波兰 PL 卡等）有两个。
`--from-config <--dump-sim-data 的导出或对局记录>` 不用游戏导出，按服务器配置 `draft_card_limits` 与卡池轮换计划推出内部名列表
（规则见 MAINTENANCE.md 第 7 节“卡池”），之后与 `--from-game` 相同；`meta.source` 写推算来源与时间。加 `--check` 只对比 `draft_pool.json`、不写文件。
→ `kDraftPool[]`（`draft_of`）。核对游戏里的实际卡池用 `--diag-draft-pool`（MAINTENANCE.md 第 7 节）。

## 2. 生成的 C++ 表（`gen_data_inc.py`，勿手改）

```cpp
// card_titles.inc
struct CardTitle { const char* id; const char* zh; };
inline constexpr CardTitle kCardTitles[];            // 按 id 排序

// card_details.inc
struct CardDetail { const char* id; const char* title; const char* text; const char* type;
                    const char* nation; const char* rarity; int cost, op, atk, def; };
inline constexpr CardDetail kCardDetails[];          // 按 id 排序
struct CardKey { const char* key; int idx; };        // "n<字母数字归一>" / "s<辅音骨架>" → kCardDetails 下标
inline constexpr CardKey kCardKeys[];                // 按 key 排序；只收唯一指向一个中文名的键，变体卡不进索引
struct CardGen { const char* id; int kind; int deck; const char* label; const char* cands; int shown; int count;
                 const char* rcands; };              // kind: 0 fixed 1 forecast 2 pool 3 note；cands / rcands 用 '|' 分隔
inline constexpr CardGen kCardGens[];                // 按 id 排序
inline constexpr const char* kReservedCards[];       // 按 id 排序；为空时含一个 ""，kReservedCardsCount = 0
inline constexpr PoolUnit kPoolUnits[];              // {id, faction, type, cost, active, reserved}，按 id 排序（unit_pool.json units）
inline constexpr UpgradeSource kUpgradeSources[];    // {id, delta, faction, result_type, target_type, reserved}（unit_pool.json sources）
inline constexpr CounterCard kCounterCards[];        // {id, faction, cost, reserved}，按 id 排序（unit_pool.json countermeasures）
inline constexpr DraftCard kDraftPool[];             // {id, rarity 1–4, nations = 1 << EFactionEnum 位掩码}，按 id 排序（draft_pool.json）
```

每个数组配一个 `k…Count`。查找全是二分，依赖排序。构建时 CMake 按依赖自动重新生成（json 或脚本有改动时），
也可手动跑 `python app_cpp/gen_data_inc.py`。

## 3. 游戏导出 `--dump-card-data`（`live/card_data.json`，不入库）

```json
{
  "classes": {
    "card_unit_routed_troops_C": {
      "super": "BaseCardObject",
      "card": { "name": "card_unit_routed_troops", "type": 6, "faction": 12, "kredits": 1,
                "attack": 1, "defense": 1, "op": 1, "rarity": 1, "set": 3,
                "reserved": 0, "permanent": 0, "exile": 0, "cipher": 0,
                "draft_w": 1, "draft_ally_w": 1, "tags": [] },
      "funcs": { "CanPlayFromHand": { "hex": "<字节码 hex>", "names": { /* 偏移 → FName 常量 */ } } }
    }
  },
  "sym": { "<指针 hex>": "<对象或属性的符号名>" }
}
```

`type` = `ETypeEnum`、`faction` = `EFactionEnum`（MAINTENANCE.md 第 3 / 6 节）。`draft_w` / `draft_ally_w` 是
`BaseCardObject.draftBaseWeight` / `draftAllyWeight`（竞技场出牌权重，全部卡都 > 0，**不表示是否在竞技场卡池**，见 MAINTENANCE.md 第 7 节）。没有函数的类（如老兵卡 `*_vet`）`funcs` 为 `{}`。
`names` 的细节以 `Reader::dump_card_data` 和 `tools/extract_generators.py` 的 `load_dump` 为准。只读类与类默认对象，不读对局实例。

### 模拟器导出 `--dump-sim-data`（B-054，不入库）

`Reader::dump_sim_data`：卡牌类 + 核心规则类（`BP_CardFunctions_C` / `BP_Logic_C` / `BP_GameState_Battle_C` / `BP_OnlineMatch_C` /
`UtilityFunctions_C`），再加上字节码里引用到的全部蓝图类及其蓝图父类（传递闭包，会带进不少界面类；当前约 2100 个类、40 MB）。

```jsonc
{
  "classes": { "<类>": { "super": "…", "size": 1234,          // PropertiesSize
      "props": [ /* 属性，见下 */ ], "cdo": "<类默认对象原始字节 hex，长度 = size>",
      "funcs": { "<函数>": { "flags": "<FunctionFlags hex>", "nparms": 3, "parms_size": 9, "ret": 8,   // ret = 65535 表示没有返回值
                             "props": [ /* 参数与局部变量 */ ], "hex": "<字节码>", "names": { /* 偏移 → FName */ } } } } },
  "natives": { "<所属类.函数>": { "flags": "…", "nparms": 1, "parms_size": 1, "ret": 65535, "props": [ … ] } },  // 被调用的原生函数，只有签名
  "structs": { "<包.结构体>": { "size": 16, "props": [ … ] } },     // StructProperty 引用到的结构体（递归）
  "sym": { "<指针 hex>": "<符号名>" }                                // 同 --dump-card-data
}
```

`enums`：全部枚举，名字 → `[[项名, 值], …]`（用户定义枚举的项名是 `NewEnumerator0` …）。映射类型的默认值导出成 `[[键, 值], …]`、集合导出成数组。

类和 `native_classes`（类导出链上的原生父类）都带 `defaults`：类默认对象按属性类型解析好的值（FName / 字符串 / 数组 / 结构体 / 对象名）；
蓝图类只写与父类类默认对象不同的属性，原生类写整条链。`cdo` 是同一对象的原始字节。

属性：`{"name", "type", "offset", "size", "dim", "flags": "<PropertyFlags hex>", "bool": [ByteOffset, FieldMask], "x70": …, "x78": …}`。
`x70` / `x78` 是 FProperty 之后的两个指针：指向 UObject 时写“类型 完整名”（结构体 / 对象类 / 枚举 / 委托签名），指向 FField 时递归写内层属性
（数组元素、映射的键值）。参数用 `flags` 区分：`0x80` 参数、`0x100` 输出、`0x400` 返回值。只读类、函数、结构体与类默认对象，不读对局实例。

`session`：登录状态下会话对象 `BP_KardsSession_C` 上服务器下发的卡池数据（`Reader::sim_session_json`；没登录 / 找不到时为 `null`），
IsCardReserved 与禁用卡判定用（docs/SIMULATOR.md 1.7）：

```jsonc
"session": { "cards_reserve_changes": [ { "activation_date": {"Ticks": …},     // FDateTime：0001-01-01 起的 100ns 数
                                          "to_be_reserved": ["card_…"], "coming_back": ["card_…"] } ],
             "cards_blacklist": [ { "card_type": "card_…", "end_date": {"Ticks": …} } ],
             "server_time_on_logon": {"Ticks": …} }
```

`server_config`：服务器配置（引擎子系统 `ConfigSubsystem` 的 JSON 原样转出，`Reader::sim_config_json`，布局见 MAINTENANCE.md“服务器配置”；
没就绪时为 `null`），如系列上线日期 `"oceania_storm_date": "2026.06.11-08.00.00"`、各种开关（数字 1 / 0）。

传递闭包也跟随字节码里引用的蓝图类默认对象（`obj(Default__X_C).F(...)`，蓝图函数库）。

### 模拟器研究记录 `live/simtrace/<match_id>.jsonl`（`--diag-sim-trace`，B-054，不入库）

**含隐藏信息（对方手牌、双方牌库顺序、随机流种子），只用于本地离线研究**，不进任何记牌器输出。每行一个事件，`t` 是录制开始后的毫秒数：

```jsonc
{"t":46906,"ev":"header","match_id":1346285245,"local_side":1,"game_build":"eecda7efaba911a6","match_type":"battle","unix_ms":0,
 "session":{…},"server_config":{…}}                                // 同 --dump-sim-data 的 session / server_config（对局当时的）；2026-11-26 起
{"t":47156,"ev":"static_order","hash":"…","names":["card_…",…]}   // 静态卡库顺序（B-084，2026-11-27 起）：开局后读到一次就写，同对局记录的 static_order
{"t":46906,"ev":"rng","init":1346285245,"seed":1346285245}          // BP_CardFunctions_C.cardsRandomStream 变化时（约 50ms 采样）
{"t":66078,"ev":"action","seed":…,"a":{"idx":1,"aid":-1,"type":"XActionStartOfTurn","player":170274,
   "data":[["键",数值,"文字"]…],"subs":[["ZActionChangeKredits",[["键",数值,"文字"]…]]…]}}   // 新动作或子动作有变化时
{"t":66078,"ev":"state","seed":…,"turn":3,"finished":0,"deck_l":[卡牌],"deck_r":[卡牌],
   "zones":[[左方 8 个牌区],[右方 8 个牌区]],"dmg":[[id,数值,治疗,结算后,攻击者]…],"fatigue":[l,r],"winner":0}   // 局面有变化时（250ms 采样）
```

卡牌：`{"id","n"(内部名),"slot","atk","def"(maxAttack / maxDefense),"ac"(本回合攻击次数),"cost","cb","seen","rev","sp"(生成者)}`；
牌区下标同 `ZONE_*`，side 下标 0 = left。动作的 `seed` 是写下这一行时的种子，用 `rng.steps_between(match_id, seed)` 换算成第几步。

## 4. 运行时输出 `live/`

目录：exe 旁有 `assets/` 时为 exe 旁的 `live/`；在 `app_cpp/bin/` 里运行时为 `app_cpp/live/`（`g_live_dir`）。

### `snapshot.json`（每 250ms 覆盖写，`write_snapshot`）

只含过滤后的信息。未连接时写一个简短的状态对象：

```json
{"schema":1,"status":"waiting_or_error","captured_unix_ms":0,"message":"等待游戏中的 KARDS 客户端"}
```

连接后（`schema: 3`）：

```jsonc
{
  "schema": 3, "mode": "tracker", "status": "ok" | "error",
  "client": "steam", "pid": 1234, "captured_unix_ms": 0,
  "meta": {
    "local_side": 0, "turn": 7, "finished": false,
    "revealed_supported": true, "spawner_field": "", "spawn_chosen_supported": true,
    "deck_top": "unknown" | "front" | "back",
    "origin_baseline": "none" | "exact" | "approx",
    "reserve_mode": false
  },
  "opponent": { "hand_count": 5, "deck_count": 20 },
  "zones": {                                   // 只输出非空的 hand / deck / discard；不输出场上
    "mine":     { "hand": [{"id":101,"name":"card_...","slot":0}], "deck": [...], "discard": [...] },
    "opponent": { "discard": [...] }           // 对方手牌 / 牌库已在隔离层清空
  },
  "tracker": {
    "my_deck_total": 25,
    "my_deck": [{"name":"card_...","count":2,"shuffled_in":0,"cost":0,   // 按费用升序；cost = 实例当前费用（读到时才有）
                 "generated":true,"source":"card_event_pams","source_exact":true,"source_by":"play_order"}],   // 后四项只有衍生牌有
    "known": [{"where":"opponent_deck"|"opponent_hand"|"my_deck","id":206,"name":"","pos_from_top":2,
               "why":"revealed"|"seen_before"|"placed_on_top"|"shuffled_in"}],
    "opponent_played": [{
      "name":"card_...","first_turn":3,"copies":2,"last_origin":"unknown"|"deck"|"deck_guess"|"generated",
      "from_deck":1,"generated":1,"origin_unknown":0,
      "now":{"board":1,"discard":1,"hand":0,"deck":0,"gone":0},
      "cards":[{"id":205,"first_turn":3,"origin":"deck","now":"frontline"|"hq"|"discard"|"hand"|"deck"|"gone"}]
    }],
    "opponent_generated": [{
      "id":9001,"source":"card_event_us_weather_bureau","source_exact":true,
      "source_by":"time_window"|"play_order"|"spawner_field"|"spawn_timing"|"convert",
      "turn":9,"where":"hand"|"deck","name":"","weather":""|"rain"|"storm"|"sunny"
    }]
  }
}
```

- `name` 为空 = 未知卡牌；`pos_from_top` 为 -1 = 位置未知。
- 我方 `deck` 已按卡名排序，不带 `slot`（不暴露抽牌顺序）。
- 字符串字段目前不做 JSON 转义（内部名只含 `[a-z0-9_]`）；要输出中文 / 任意文本时先加转义。
- 加字段：改 `write_snapshot`，结构不兼容时提升 `schema`，并更新本节。

### `matches/<开始时间>.jsonl`（`MatchRecorder`，`--no-record` 关闭）

每行一个事件对象，以 `MatchRecorder::head` 写出的 `{"type":"…","t":<距开局秒数，两位小数>,"turn":N` 开头。事件类型：
`header` / `turn` / `move` / `mulligan`（我方调度汇总）/ `action`（动作流里的玩家操作）/ `attack` / `hq_damage` / `hp` / `kredits` / `fatigue` / `stats` / `reveal` / `opp_hidden` / `opp_generated` / `log`（战斗日志条目）/ `gap` / `opp_deck`（对局结束后的对方完整卡组）/ `footer`，
footer 之后还可能有 `arena_result` / `knockout_result` / `rank_result`（结算后服务器才更新的战绩、淘汰赛进度与段位变化，B-076 起有 `rank_result`），
各字段含义见根目录 README“对局记录”。信息范围与界面相同。对局记录页（`hist_parse`）读这些文件：列表信息取 `header` / `footer` / `action` 的 end_match，
卡组取 `header` 与各事件里的卡牌（有 `opp_deck` 时对方卡组取它），详细记录按事件整理、按完整回合（`hist_round`：游戏回合 1、2 → 第 1 回合）分组；解析不了的行跳过，没有 `footer` 的也能打开。
我方套牌名取 `header.my_deck.name`（B-078）；没有时按 `my_deck` 卡牌在卡组本里认（`hist_deck_name`），仍认不出时统计页用张数最多的几张牌代替。各项锦标赛赛事（`tour_*` 与认不出赛事的 `tournament`）在界面上都归在“锦标赛”下（`hist_is_tour`）。
对局模式取 `header.mode.name`，没有时按 `mode.selected`（或 `mode.raw` 里的 `SelectedGameMode=`）与 `mode.reserve` 推出（`MatchRecorder::game_mode_key`）。
同一 `idx` 的 `action` 只整理一次：位置取第一次出现的那条、内容取最后一条（`revised`，子动作最全）；开发 / 预报的选项取我方子动作
`SelectCardToDrawPending.spawnCards`（`;` 分隔，`cardBeingPlayed` 为来源卡 id），选中的取 `CardToDrawSelected.cardID` 对应的
`CreateNonVisualCard.card_type`，没有时按 `choice` 下标取；洗入 / 加入取我方子动作 `CreateNonVisualCard`（`location` 为 `Deck_*` / `Hand_*`）
与 `MoveCardToNewLocation`（移进 `Deck_*`），以及 `opp_generated`（未 `update` 的）与我方 `move`（`created`）的 `source`。

`header.schema`：1 = 没有 `action` 事件；2 = 加了 `action` / `mulligan` 事件、`attack.by` 多了 `action`、`gap.kind`
（disconnect / action_index；schema 1 的 `gap` 没有 `kind`，都是断开）、`footer.actions`。
之后（schema 不变）加了：`header.pid` / `header.match_key`（十六进制字符串，对局对象地址）——记牌器重启时 `MatchRecorder::try_resume`
在最近 8 个文件里找同一进程、同一局、同一方的记录接着写（只接 footer 为 app_exit 或没有 footer、回合不超过当前回合的——
游戏会复用对局对象地址（B-051）；截掉崩溃时写了一半的行，写 `gap` kind restart）；
没有这两个字段的旧记录不会被接续。同一秒开始的两局文件名加 `-2`、`-3` 区分。
重新同步（B-052）：`match_key` 不同时，只看最新一份同进程同一方的记录：`RESYNC_WINDOW_S` 秒内以 left_match / disconnected /
next_match 结束、且记录里首次输出的 `action` 与新动作流同序号的（`act` / `side` / 卡牌 `id`）至少 `RESYNC_MIN_ACTIONS` 条全部一致，
就接着写（`gap` kind resync）；`resync_tick` 在回放期每帧 `rebase` 重设比较基准、只补新动作，回合追上记录里的回合且回合与动作数
连续 `RESYNC_QUIET` 帧不变（或满 `RESYNC_MAX` 帧）后照常记录。实测两份拆开的记录：战斗日志与动作流同序号的条目完全一致。
重连后 `MatchTracker` / `DeckWatch` 按新对局重置，对局结束时的对方完整卡组取自重建后的局面（被转换掉的原卡可能缺）。
3（现在）= 加了 `state` 事件（回合开始的可见局面快照，`MatchRecorder::state_event`，回合切换后至少 `STATE_SETTLE` 帧、且行动方费用估算已按界面值校正（最多等 `STATE_MAX` 帧）才写出）与
`header.game_build`（`Snapshot.exe_digest` 前 16 位）/ `header.card_data`（`kCardDataHash`：`gen_data_inc.py` 对详情 / 改名 / 衍生 /
转换 / reserved / 单位池几份 json 规范化后取 SHA-256 前 16 位，与换行符无关）/ `header.mode`（`selected` 取 `Snapshot.game_mode`，`name` 由 `MatchRecorder::game_mode_key` 按编号与 `reserve` 给出；`reserve` 取 `MatchTracker::reserve_mode`；
`raw` 取 `Snapshot.mode_raw`：`Reader::read_mode_raw` 每局读一次候选字段的原值，格式“类.字段=值;…”，见 MAINTENANCE.md“预备模式”）。
之后（schema 不变）加了 `header.session` / `header.server_config`（B-082）：与 `--dump-sim-data` 的同名字段相同（`Reader::sim_session_json` /
`sim_config_json`），`Reader::read_match_info` 在 `match_id` 变化时读一次（`Snapshot.server_session` / `server_config`，各帧共用一份）；
没读到时不写。离线模拟器的普通记录重放优先用它们（`RecordReplayer`）。
再之后加了 `header.static_order`（B-084）：静态卡库顺序（`BP_GameState_Battle_C.AllStaticCardsSortedByName` 里卡名的顺序——名字叫“按名字排序”，
实际是原生 `GetKardMap` 的遍历顺序，开发 / 随机候选池按它遍历，见 SIMULATOR.md 3.4）的 FNV-1a 64 位哈希（16 位十六进制，对 JSON 数组文本算）。
内容（卡名 JSON 数组）存在 `live/static_order/<哈希>.json`（`MatchRecorder::save_static_order`，已有就不重写）；`Reader::read_static_order`
每个 GameState 读到一次非空就缓存（`Snapshot.static_order` / `static_order_hash`）。开局时没读到不写，之后读到时补一条 `static_order` 事件（`hash`）。
离线模拟器的两种重放用它构造 `CardsClassList`（`World._load_static_cards`），没有时看环境变量 `KARDS_SIM_STATIC_ORDER` 指的文件。
同日起 `state.me.hand` 每张带 `slot`（手牌位置号，界面从左到右，取自 `Snapshot.zones[我方][LOC_HAND]`；`MatchRecorder` 的牌区表里手牌不存位置，
避免位置变化被当成移动）：离线模拟器按它校正我方手牌顺序（`RecordReplayer._fix_my_hand_slots`，SIMULATOR.md 3.5）。
`action` 的 `side`：turn_start / turn_end 按动作自己的 `side` 参数（left / right）认（B-080，`filter_actions`）；之前的记录在对方超时 / 掉线的回合里
这两条可能是 me（服务器发来的 player 是我方 id）。

### `drafts/<开始时间>.jsonl`（竞技场选牌记录，`DraftRecorder` / `g_draft_rec`，B-077；`--no-record` 关闭）

每轮竞技场一个文件，每行一个对象（`type` 区分），选牌记录页（`draft_parse`）读它，导入 / 导出就是复制这个文件：

| `type` | 字段 |
| --- | --- |
| `draft_header` | `schema`（1）、`start`（本地时间 ISO）、`start_unix_ms`、`total`（卡组张数，不含总部，39；游戏的 `TotalCardCount` 是 40，含第一轮选的总部。V2.23 写的记录这里是 40，读回按 39）、`app`（记牌器版本） |
| `prior` | 开始记录时已选的牌：`cards: [{card, count}]`（记牌器选到一半才打开时；这些轮没有候选） |
| `pick` | 一轮：`t`（距开始秒数）、`round`（从 1 起，第 1 轮是选总部）、`options: [{card, copies}]`（这一轮的候选，按界面从左到右；没读到时为空）、`choice`（选了第几个，0 起；-1 = 没记下候选）、`card` / `copies`（选到的牌与张数） |
| `deck` | 选满后一次：`hq`、`count`、`cards: [{card, count}]`（最终构筑，不含总部） |
| `resume` | 记牌器重启后接着写这个文件（`DraftRecorder::try_resume`：最近一个没有 `deck` 行、已选的牌都还在的记录） |

候选取“已选的牌变化前一帧”读全了卡名的那份（选中的那一帧游戏已换成下一轮候选），找不到选中的牌时再看本帧。
一轮的识别：已选的牌只增不减；连续 `NEW_RUN_FRAMES` 帧（约 1 秒）读到的已选牌不包含已记下的才另起一个文件。


## 对手卡组 `live/opp_decks.json`（B-089 / B-090）

“对手卡组”页存下的对手卡组（`OppDeckBook` / `g_opp`），有变化时整份重写（先写 `.tmp` 再替换）；读取时向后兼容 schema 1（单 `active`、单 `code`）：

```json
{"schema": 2, "keep": false, "actives": [1, 2], "decks": [{"id": 1, "name": "德苏快攻", "added": "1796181816648", "variants": [{"label": "", "code": "%%14|…"}, {"label": "带虎式", "code": "%%14|…"}]}]}
```

- `decks[]`：`id`（递增）、`name`（可空，界面按国家和张数显示）、`added`（添加时刻，unix 毫秒，写成字符串）、`variants[]`（至少 1 个变种，国家须一致；每项含 `label` 变种名和 `code` 游戏卡组代码，`deck_code_cards` 只取主卡组，牌在读取时由 `import_ids.json` 还原，认不出的不计）。
- `actives`：当前勾选的备选卡组 `id` 列表（空数组 = 未选）。`keep`：是否在对局结束后保留备选（默认 `false`）。
- 轮询线程启动后第一帧读这个文件；`keep` 为 `false` 时，本局读到结束（`Snapshot.finished`）或连续 `OPPDECK_AWAY_FRAMES` 帧不在对局时清掉 `actives` 并重写文件（偶发读不到对局不算）。结果画面里新指定的备选保留到下一局。

## 卡组本 `live/decks.json`（B-078）

我方全部套牌的缓存（`DeckBook` / `g_decks`），读取层在出战选卡组界面的卡组按钮上读到（`Snapshot.decks`）后合并，有变化时整份重写（先写 `.tmp` 再替换）：

```json
{"schema":1,"decks":[
{"id":253783113,"name":"Propaganda","main":"germany","ally":"france","code":"%%16|34353n…;…|oj0G","last_played":"639305676643980407"}
]}
```

`code` 是游戏的卡组代码：`%%主国盟国|1 张;2 张;3 张;4 张`，预备模式的卡组在 `~` 后接预备牌，第二个 `|` 后不是卡（`deck_code_cards` 只取主卡组）。
`last_played` 是 FDateTime Ticks（超出 double 精度，写成字符串）。删掉的套牌不会自动移除（不影响认卡组）。
开局时 `MatchRecorder::my_deck_of` 用我方开局卡组（按 import_id）与各套比：国家相同、相似度（共同张数 / 较大总张数）≥ 0.8 中最像的，一样像时优先出战界面选中的、再取最近用过的。

### `leaderboards/<kind>.jsonl`（排行榜记录，`LeaderLog` / `g_lb_log`，B-076；`--no-record` 关闭）

`kind` = `ladder`（天梯 / 军官俱乐部）/ `knockout`（淘汰赛）/ `tourney`（锦标赛），按读取层给的种类分文件。读到的排行榜（`Snapshot.boards`）内容变化时追加一行：
`{"type":"board","unix_ms":…,"time":"<本地时间 ISO>","kind":…,"source":"<类.属性>","score_field":"elo|total_score|stars|…","hash":"<16 位十六进制>","rows":[[名次,"玩家名",分数,胜场],…]}`，
分数 / 胜场 -1 = 没有。`hash` 是内容（种类、分数字段、全部行）的 FNV-1a 64 位哈希；记牌器启动后第一次写某种之前先读文件最后一行的 `hash`，相同不写。
统计页（`board_scan` / `board_snapshots`）显示最后一行，名次变化与倒数第二行比（`board_trend`）。

### `reports/<记录文件名>.txt`（战报，B-038）

对局记录页“导出战报”（`hist_write_report`）/ `--export-report` 写出：UTF-8 带 BOM、`\r\n` 换行的纯文本，内容是 `hist_report`
（概要、结算段位、双方卡组、按完整回合与行动方分段的每条记录，与对局记录页同一份 `HistMatch`）。只供阅读，记牌器不再读它。

### `arena/<方案名>.json`（竞技场评分方案，`arena_save` / `arena_open_set`；导入 / 导出同一格式）

**完整格式、张数上限、导入规则与方案的存放位置见 [ARENA_RATINGS.md](ARENA_RATINGS.md)（单独成文，便于外部工具迁移）**；
这里只记实现相关的部分。用户方案在 `live/arena/`，内置方案（只读）在 `assets/arena_ratings/`（`g_arena_builtin_dir`）；
当前方案与快速评分开关存在 `live/arena.ini`（`[arena] set / set_builtin / quick`）；选牌提示启用的评分方案存 `draft_sets`
（按列的顺序，`|` 分隔：`@` = 跟随当前方案，`u:<方案名>` 用户方案，`b:<方案名>` 内置方案，最多 4 个；没有这一行 = 只用当前方案，空值 = 都不启用）。

竞技场卡池 json（`assets/arena_pool.json`）的格式，每张卡多一个 `ratings`：

```json
{
 "meta": {"total": 936, "rated": 2, "source": "KardsTip V2.13 竞技场评分", "format": "..."},
 "cards": [
  {"id": "card_event_aans", "name": "新西兰陆军护理队", "rarity": "Limited", "nations": ["anzac"],
   "ratings": [{"range": [1, 1], "rating": 8.5}, {"range": [2, 3], "rating": 5}]},
  {"id": "card_event_a_few_good_men", "name": "好人寥寥", "rarity": "Elite", "nations": ["usa"], "ratings": []}
 ]
}
```

- `ratings[].range = [A, B]`：选到这张卡的第 A~B 张（含两端，1 ≤ A ≤ B ≤ 稀有度上限）时评分为 `rating`（任意数字）。
  区间按 A 排序；允许重叠（界面提示，`arena_rating_of` 取靠前的区间）。每张卡最多 8 个区间。
- 写出（`arena_json`）：卡池里每张卡一行（按内部名排序，没评分的 `ratings` 为 `[]`），`rarity` / `nations` 取自 `kDraftPool`；
  不在当前卡池但有评分的卡排在后面，只有 `id` / `name` / `ratings`。先写 `.tmp` 再替换。
- 读入（`arena_parse`）：根是对象（取 `cards`）或直接是数组；按 `id` 认卡，没有 `id` 时按 `name`（卡池内唯一的中文卡名）；
  没有 `ratings` 字段的卡跳过（不改本地），`ratings: []` = 这张卡没有评分。`range` 也可以是单个数字（= `[A, A]`），
  键名也接受 `rage`，省略 = 不区分张数；不合规的区间（非整数、A > B、`rating` 不是数字）跳过，起点超出稀有度上限的跳过、
  终点超出的截断，分别计数。可带 UTF-8 BOM。
- 导入（合并）只覆盖文件里 `ratings` 非空的卡；导入（替换）先清空。导入前把当前方案文件复制为 `<方案名>.json.bak`；
  打开方案时读坏的文件复制为 `<方案名>.json.broken`，并停止自动保存（`g_arena_loaded = false`），直到导入一份。
  `--arena-test` 在临时目录里读写（结束删掉）；`--render-png ... arena`（`g_arena_persist = false`）不读写任何文件。

### `overlay.ini`（悬浮窗位置与开关，`ov_save` / `ov_load`）

```ini
[overlay]
hand=0.7415 0.0454 -1.0000
my=0.0689 0.1171 0.5157
opp=0.8388 0.1996 -1.0000
slots=-1.0000 -1.0000 -1.0000
atk_my=-1.0000 -1.0000 -1.0000
atk_opp=-1.0000 -1.0000 -1.0000
fat_my=-1.0000 -1.0000 -1.0000
fat_opp=-1.0000 -1.0000 -1.0000
uprising=-1.0000 -1.0000 -1.0000
d73_my=-1.0000 -1.0000 -1.0000
d73_opp=-1.0000 -1.0000 -1.0000
last_my=-1.0000 -1.0000 -1.0000
last_opp=-1.0000 -1.0000 -1.0000
upgrade=-1.0000 -1.0000 -1.0000
grave_my=-1.0000 -1.0000 -1.0000
grave_opp=-1.0000 -1.0000 -1.0000
counter=-1.0000 -1.0000 -1.0000
covert=-1.0000 -1.0000 -1.0000
draft=-1.0000 -1.0000 -1.0000
hand_state=1 0
my_state=1 1
opp_state=1 0
slots_state=0 0
atk_my_state=1 0
atk_opp_state=1 0
fat_my_state=1 0
fat_opp_state=1 0
uprising_state=1 0
d73_my_state=1 0
d73_opp_state=1 0
last_my_state=1 0
last_opp_state=1 0
upgrade_state=1 0
grave_my_state=1 0
grave_opp_state=1 0
counter_state=1 0
covert_state=1 0
draft_state=1 0
detail_state=1 0
counter_exclude=1
opp_intel=1
```

位置行 `fx fy fh`（详情窗之前的窗，`OVP_SAVED` 个）：游戏客户区比例，`-1` = 默认。手牌条的 `fx` 是中心 x，其余是左上角；
`fh` 只对牌库窗和坟场窗（`grave_my` / `grave_opp`）有效。选牌提示（`draft`）的 `fx fy` 是相对默认位置（卡牌上方）的偏移，0.5 = 不偏移，单位为画面宽 / 高。场攻窗 `fx < 0` 时贴在该方牌库窗下方，疲劳窗贴在该方场攻窗下方；起义窗与我方七十三联队窗默认在我方牌库窗右侧（上下排），对方七十三联队窗在对方牌库窗左侧；上一个阵亡窗接在同侧那一列下面，乌拉尔类卡牌窗接在我方那一列下面（高度不超过剩下的空间，并给默认位置的我方坟场窗留出空间），隐蔽窗接在对方那一列（可能的反制下面），坟场窗接在同侧那一列最下面。V2.5 的 `death` / `death_state` 行已不再读取。
`<窗>_state` = `启用 最小化 贴边`（`OvWin::enabled minimized dock`，全部窗都有，含详情窗；贴边 -1 左、1 右、0 不贴边，选牌提示与详情窗恒为 0，旧文件只有前两项时按不贴边）；没有这一行时用默认值
（炸槽计数默认关闭，其余开启、不最小化）。
`counter_exclude` = 反制提示的次级开关“按本回合操作排除”（实验性功能，`g_cm_exclude`）：1 开 0 关，没有这一行时开启。
`opp_intel` = 对方牌库窗的次级开关“牌库情报”（`g_opp_intel`）：1 = 在对方牌库窗末尾列出牌库情报，0 不列；没有这一行时开启。V2.15 及以前的独立情报窗 `intel` / `intel_state` 行已不再读取。
读取时也兼容旧的 4 值格式（只取后两个作为位置）。测试 / 离屏渲染（`g_ov_persist = false`）不写。

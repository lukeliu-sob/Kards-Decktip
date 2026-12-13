# 代码索引（生成文件）

由 `python app_cpp/tools/codemap.py --write` 生成，勿手改；ctest `codemap` 检查它是否最新。
按 include 顺序列出各文件的分节注释与符号，说明取自定义上方的注释（第一句）。
这里**不写行号**（代码一改就漂移）；要 `file:line` 和函数行数用查询命令：

```
python app_cpp/tools/codemap.py grave          名字 / 说明里的关键词；中文先按 GLOSSARY.md 展开
python app_cpp/tools/codemap.py --file counters  一个文件的提纲（带行号、行数）
python app_cpp/tools/codemap.py --long 150     超过 150 行的函数
```

中文功能名 ↔ 标识符见 [GLOSSARY.md](GLOSSARY.md)。全局变量只列命名空间作用域的；结构体字段不列（见 DATA_STRUCTURES.md）。

## app_cpp/reader.hpp

**`// ---- 客户端配置（逆向自 client_profiles.hpp；与 CLIENT_COMPATIBILITY.md 一致）----`**

- `ClientProfile` 结构体
- 全局：`kProfiles`

**`// ---- 特征码自动定位（未知客户端构建时使用）------------------------------------`**

- `Signature` 结构体 — 游戏更新后哈希不在 kProfiles 里：在游戏的可执行节里扫描引擎代码中引用 GObjects /
- 全局：`kSigGObjects` `kSigNamePool`
- `Votes` 类型别名 — 目标 RVA → 命中次数
- `parse_pattern` 函数
- `scan_votes` 函数 — 在一段代码缓冲（起始 RVA = buf_rva）里扫描一组特征码，结果累加进 votes
- `top_votes` 函数 — 票数从高到低的候选（最多 max_n 个）
- `PeSection` 结构体 — PE 节表遍历（hdr 为从镜像/文件开头读入的头部字节）
- `pe_sections` 函数
- 全局：`SCN_EXECUTE`
- `scan_exe_file` 函数 — 离线：对磁盘上的游戏 EXE 做同样的扫描（--diag-scan <exe> 用，便于游戏更新后先验证）

**`// ---- 原版错误消息（EXE 字符串表复原）--------------------------------------`**

- 全局：`MSG_NOT_RUNNING` `MSG_MULTIPLE` `MSG_OPEN_FAILED` `MSG_MODULE_ENUM` `MSG_MAIN_MODULE` `MSG_PE_HEADER` `MSG_NT_HEADER` `MSG_UNSUPPORTED` `MSG_UPDATE` `MSG_SCAN_FAILED` `MSG_IDENTITY` `MSG_NAME_POOL` `MSG_OBJ_ARRAY` `MSG_BLOCK_RANGE` `MSG_FNAME_LEN` `MSG_CORE_CLASSES` `MSG_READ_FAILED`
- `game_mode_from_raw` 函数 — 对局模式（E_GameMode）从 read_mode_raw 的原值取：主菜单 WBP_NUI_Playbar_C.SelectedGa…

**`// ---- 字段偏移（runtime-metadata.json 反射实测）-----------------------------`**

- `CARD_NAME_FIELD` 全局 — NameProperty (FName)
- `CARD_CARD_ID` 全局 — IntProperty
- `CARD_CARD_SEEN` 全局 — BoolProperty
- `CARD_LOCATION` 全局 — EnumProperty(1B)
- `CARD_SIDE` 全局 — EnumProperty(1B)
- `CARD_LOCATION_NUM` 全局 — IntProperty
- `GS_DECK_LEFT` 全局 — TArray<int32>
- 全局：`GS_DECK_RIGHT` `GS_TURN_NUMBER` `GS_MATCH_FINISHED`
- `LOGIC_LOCAL_SIDE` 全局 — BP_Logic_C.LocalPlayerSide
- 全局：`GAME_MODULE`
- `ReaderError` 结构体
  - `ReaderError::ReaderError` 成员函数
- `Card` 结构体
- `ZoneCard` 结构体 — spawner：生成这张牌的卡牌实例 id（BaseCardObject 上的生成者字段，反射得到
- `Zone` 类型别名
- `DamageEntry` 结构体 — 场上卡牌显示对象（BP_BoardCard_C）伤害队列里的一条（damageQueueStruct）：受伤 / 治疗动画排队用，
- `BattleLogEntry` 结构体 — 战斗日志（BP_History_C）的一条：画面左侧战斗日志的数据，整局累计（见 MAINTENANCE.md“战斗日志”）
- `ActionKV` 结构体 — 数值在 value（-1 = 无），文字在 text
- `MatchSubAction` 结构体 — ZAction*
- `MatchAction` 结构体
- `DraftOption` 结构体 — 竞技场选牌界面（/Game/Maps/DraftDeck 的 BP_DraftDeckCreation_C，MAINTENANCE.md …
- `DraftState` 结构体
- `LeaderRow` 结构体 — 排行榜（B-076，MAINTENANCE.md 第 8 节）：游戏里打开过的天梯 / 锦标赛排行榜，界面上本来就能看到的公开信息，与对局…
- `LeaderBoard` 结构体
- `RankEnd` 结构体 — 对局结算（MatchControllerV2.EndDetails：EndOfMatchDetails）：段位 / 星 / 军官俱乐部名次…
  - `RankEnd::valid` 成员函数
  - `RankEnd::sig` 成员函数 — 比较用：全部数值拼起来

**`// ---- 游戏枚举（运行时从 UEnum 对象读出，--diag-enums 可复核）--------------`**

- `map_card_zone` 函数 — (side, location) → (归属方下标, 语义牌区)
- `UserDeck` 结构体 — 我方的一套卡组（B-078，游戏的 DeckHeader）：id 改卡组后不变
- `Snapshot` 结构体

**`// ---- 对局状态（仅反射；-1 = 不支持 / 未读到）。side 值同 ESideEnum：1 left 2 right ----`**

- `Reader` 类
  - `Reader::~Reader` 成员函数
  - `Reader::profile` 成员函数 — 自动定位时为 nullptr
  - `Reader::client_id` 成员函数
  - `Reader::auto_located` 成员函数
  - `Reader::gobjects_rva` 成员函数
  - `Reader::name_pool_rva` 成员函数
  - `Reader::exe_digest` 成员函数
  - `Reader::pid_of` 成员函数
  - `Reader::process_alive` 成员函数 — 已连接的游戏进程是否还在运行（读取出错时区分“进程退出”与“一帧读到正在回收的对象”）
  - `Reader::attach` 成员函数 — 完整 attach 管线（复刻 0x1400295b0 顺序）
  - `Reader::detach` 成员函数

**`// ---- 对局快照 --------------------------------------------------------`**

  - `Reader::take_snapshot` 成员函数
  - `Reader::read_battle_state` 成员函数 — 对局状态字段（反射到才读

**`// ---- 场上卡牌显示对象：伤害队列 ----------------------------------------------------`**

  - `Reader::resolve_board_layout` 成员函数 — BP_BoardCard_C 与卡牌 id 之间没有映射，只能扫对象表找实例（约 0.25s）：场上出现没见过的卡牌 id 时重扫
  - `Reader::scan_board_cards` 成员函数
  - `Reader::read_board_damage` 成员函数
  - `Reader::layout_report` 成员函数 — 布局诊断：反射得到的偏移与内置常量的对照

**`// ---- 反射属性查找（偏移取证自原版 0x1400659f0，已在活游戏验证）----`**

- `Reader::PropInfo` 结构体 — UClass/UStruct: SuperStruct @+0x40, ChildProperties(FField*) @+0x50, …
  - `Reader::find_class` 成员函数
  - `Reader::for_each_property` 成员函数
  - `Reader::safe_u64` 成员函数
  - `Reader::find_property` 成员函数
  - `Reader::diag_props` 成员函数
  - `Reader::diag_enums` 成员函数 — 诊断：列出名字含 filter 的 UEnum / UserDefinedEnum 的枚举项
  - `Reader::diag_battle_values` 成员函数 — 诊断（第二阶段字段探查）：按名字反射读取 Logic / GameState / 场上卡牌的候选字段，返回 key → 值
  - `Reader::diag_array` 成员函数 — 诊断：TArray 属性的元素类型与内容（类默认对象 + 全部实例）
  - `Reader::diag_script` 成员函数 — 诊断：蓝图类的函数（UStruct::Children @+0x48，UField::Next @+0x28）与字节码（UStruct::…
  - `Reader::dump_class_script` 成员函数
  - `Reader::json_each` 成员函数 — FJsonObject（卡牌 customJson 指向的对象，卡牌蓝图用 JSON_SetInt / JSON_GetInt 存自定义计…
  - `Reader::json_number` 成员函数
  - `Reader::diag_json` 成员函数 — 诊断：某类（含子类）全部实例的 customJson 键值（--diag-json）
  - `Reader::diag_value` 成员函数 — 诊断：某类（含子类）全部实例上一个属性的值（Int / Bool / Byte / Enum / Str / Name / Array 长…
  - `Reader::probe_inner_fields` 成员函数 — 诊断：递归展开一个属性的值（数组 / 映射 / 结构体 / 蓝图结构体），用于摸清对局历史、战斗日志等结构
  - `Reader::probe_struct_of` 成员函数
  - `Reader::field_type` 成员函数
  - `Reader::fstring_at` 成员函数 — 诊断输出用（带引号）
  - `Reader::fstring_raw` 成员函数
  - `Reader::short_name` 成员函数 — 蓝图结构体字段名去掉 _数字_GUID 后缀
  - `Reader::dump_max_elems` 成员函数 — dump_value 展开数组 / 映射的元素上限：默认 60，环境变量 KARDSTIP_DUMP_MAX 可调大
  - `Reader::dump_max_depth` 成员函数 — 嵌套展开层数（KARDSTIP_DUMP_DEPTH，默认 4）
  - `Reader::dump_value` 成员函数
  - `Reader::read_mode_raw` 成员函数 — 对局模式候选字段（尚未确认取值，MAINTENANCE.md“预备模式”）：取各类第一个非默认实例的原值（dump_value 格式），

**`// ---- match info ----`**

  - `Reader::native_cmp_offset` 成员函数 — 对局控制器（MatchControllerV2，蓝图子类 MatchController_C，在 StartingLevel 常驻）与竞技…
  - `Reader::find_match_ctrl` 成员函数
  - `Reader::resolve_deck_header` 成员函数 — 出战选卡组界面（W_MatchDeckSelectionLayout_C）侧栏里的 W_UserDeckSelection_C：DeckH…
  - `Reader::read_deck_header` 成员函数
  - `Reader::read_user_decks` 成员函数 — 全部套牌：出战选卡组界面每套一个 W_MatchDeckSelectionDeckButton_C（空位的 ID = -1），界面关掉后控…
  - `Reader::find_user_deck` 成员函数
  - `Reader::read_user_deck` 成员函数
  - `Reader::read_match_info` 成员函数

**`// ---- leaderboards ----`**

- `Reader::LbRowLayout` 结构体 — 排行榜（B-076，MAINTENANCE.md 第 8 节）
- `Reader::LbProp` 结构体
  - `Reader::ftext_raw` 成员函数 — FText 的显示字符串：TextData 指向的对象里找第一个像 FString 的 {指针, 长度, 容量}（各版本布局不同，按值判断）
  - `Reader::ftext_localized` 成员函数 — FText 的本地化显示字符串（卡牌 title / Text）：
  - `Reader::lb_name_has` 成员函数
  - `Reader::lb_row_layout` 成员函数 — 排行榜条目结构体的行布局（按字段短名
  - `Reader::lb_props_of` 成员函数 — 一个类上的候选属性：元素结构体名像排行榜条目的数组
  - `Reader::lb_scan` 成员函数
  - `Reader::lb_read_rows` 成员函数
  - `Reader::read_leaderboards` 成员函数
  - `Reader::diag_leaderboards` 成员函数 — 诊断（--diag-leaderboard）：候选对象 / 属性、条目结构体的字段对应、每个榜的前几行
  - `Reader::diag_dump` 成员函数
  - `Reader::diag_refresh_cards` 成员函数 — 诊断用：读一帧卡牌表（dump_value 把卡牌对象解析成 id + 内部名）
- `Reader::CollectionFilterView` 结构体 — 诊断（--diag-draft-pool）：收藏界面当前筛选出的卡（CardLibrary.filteredCardsOrdered 各元…
  - `Reader::read_collection_filter` 成员函数

**`// ---- 竞技场选牌（MAINTENANCE.md 第 7 节“选牌过程”）----------------------------------`**

  - `Reader::card_like` 成员函数 — 字段来自 kards-reverse 的反射导出，元素类型未逐一实测，所以卡名按值的类型通用地找：
  - `Reader::str_value` 成员函数
  - `Reader::bool_value` 成员函数
  - `Reader::obj_card_count` 成员函数 — 对象上的 CardCount（如 PickedCards 的值 / 候选卡 BP_DraftingCard_C：这次选到几张）
  - `Reader::sub_offset` 成员函数 — 结构体属性 field 里名为 name 的字段（相对结构体起点的偏移，-1 = 没有）
  - `Reader::read_vec` 成员函数 — 读 FVector / FVector2D / FRotator（UE5 为 double
- `Reader::Pov` 结构体 — 当前相机（PlayerCameraManager.CameraCachePrivate.POV）
  - `Reader::read_pov` 成员函数
  - `Reader::resolve_camera` 成员函数
  - `Reader::project` 成员函数 — 世界坐标 → 视口比例（UE 的 FRotationMatrix 轴
  - `Reader::draft_collect` 成员函数
  - `Reader::draft_elems` 成员函数 — 数组属性的每个元素各取一个卡名（读不出的元素为空串，保留位置）
  - `Reader::resolve_draft` 成员函数
  - `Reader::draft_geometry` 成员函数 — 候选卡在画面上的矩形：GoalLocation 投影到视口（viewportSize），大小 = CardSize × GoalScale
  - `Reader::draft_alive` 成员函数
  - `Reader::read_draft` 成员函数 — 每帧：选牌界面实例（取最新的一个）的候选与已选
  - `Reader::diag_draft` 成员函数 — 诊断（--diag-draft）：选牌界面相关对象的原始字段（dump_value 格式），对照 read_draft 的解析结果
  - `Reader::dump_card_data` 成员函数 — 离线数据导出（tools/extract_generators.py 的输入）：全部 card_* 蓝图类的
  - `Reader::sim_js` 成员函数 — 模拟器导出用的反射序列化（dump_sim_data 与研究记录的会话数据共用）
  - `Reader::sim_obj_full` 成员函数
  - `Reader::sim_field_type` 成员函数
  - `Reader::sim_val_json` 成员函数 — 地址 a 处属性 f 的值 → JSON
  - `Reader::sim_json_value` 成员函数 — 服务器配置（B-054）：引擎子系统 ConfigSubsystem 的 JSON 配置（系列上线日期 <系列>_date、服务器开关等）…
  - `Reader::sim_config_json` 成员函数

**`// ---- static card order`**

  - `Reader::read_static_order` 成员函数 — 静态卡库顺序（B-084，离线模拟器用）：BP_GameState_Battle_C.AllStaticCardsSortedByName…
  - `Reader::sim_session_json` 成员函数 — 会话里服务器下发的卡池数据（B-054，docs/SIMULATOR.md 1.7）：BP_KardsSession_C 的 cards_…
  - `Reader::dump_sim_data` 成员函数 — 模拟器导出（B-054 M1，--dump-sim-data）：卡牌类 + 核心规则类（BP_CardFunctions_C / BP_L…
  - `Reader::read_card_rng` 成员函数 — 模拟器研究记录（B-054，--diag-sim-trace）：BP_CardFunctions_C.cardsRandomStream …
  - `Reader::diag_find_prop` 成员函数 — 诊断：在所有类（含蓝图 / 控件蓝图类）自身声明的属性里按名字子串搜索，输出 “类.属性 offset type”
  - `Reader::diag_classes` 成员函数 — 诊断：列出名字含 filter 的类（Class / BlueprintGeneratedClass），以及每个类当前的实例数（排除 CD…
  - `Reader::diag_card_groups` 成员函数 — 诊断：按 (outer 类链, side, location, id==0, seen) 汇总 BaseCardObject 数量，

**`// ---- 底层读取 --------------------------------------------------------`**

  - `Reader::read` 成员函数
  - `Reader::u8` 成员函数
  - `Reader::i32` 成员函数
  - `Reader::u32` 成员函数
  - `Reader::u64` 成员函数

**`// ---- 进程/模块枚举（Toolhelp32，与原版一致）--------------------------`**

  - `Reader::find_game_pids` 成员函数
  - `Reader::find_main_module` 成员函数

**`// ---- 远程 PE 校验（原版 0x14002a0be 起）-------------------------------`**

  - `Reader::validate_remote_pe` 成员函数

**`// ---- SHA-256 门禁：哈希游戏 EXE 文件（与 CLIENT_COMPATIBILITY.md 的文件哈希一致，`**

  - `Reader::gate_remote_hash` 成员函数 — 映射映像因节对齐与文件不同，不是原版门禁对象），另做远程映像身份比对

**`// ---- 未知构建：特征码定位 GObjects / FNamePool --------------------------`**

  - `Reader::locate_by_signature` 成员函数 — 扫描远程镜像的可执行节 → 投票 → 逐个候选做活进程校验

**`// ---- FName 解码（复刻 0x14004f710）------------------------------------`**

  - `Reader::fname` 成员函数

**`// ---- TUObjectArray sanity（复刻 0x14007433e..b4）----------------------`**

  - `Reader::object_array_ok` 成员函数

**`// ---- UObject 头（0x28B：flags/internal/class/FName/outer）--------------`**

- `Reader::UObjectHead` 结构体
  - `Reader::uobject` 成员函数

**`// ---- 遍历（FUObjectItem 24B，每块 0x10000 项，复刻 0x1400743f0）-------`**

  - `Reader::for_each_object` 成员函数
  - `Reader::object_name` 成员函数
  - `Reader::class_of` 成员函数
  - `Reader::class_name_cached` 成员函数 — 类对象常驻，按指针缓存类名：全量扫描从每对象 3 次读降为 1 次

**`// ---- 布局：运行时反射，常量兜底 ----------------------------------------`**

- `Reader::Layout` 结构体
  - `Reader::resolve_spawner` 成员函数 — 生成者字段：先按已知候选名精确匹配，再按名字特征模糊匹配
  - `Reader::resolve_layout` 成员函数
  - `Reader::super_of` 成员函数 — 类对象的 SuperStruct(@+0x40) 缓存：读失败或返回 0 不写缓存（永久根类 Object 除外），避免偶发读失败截断继承链
  - `Reader::is_subclass` 成员函数
  - `Reader::is_instance_of` 成员函数 — instance-of 语义：对局卡牌是 BaseCardObject 的蓝图子类（card_xxx_C），
  - `Reader::logic_alive` 成员函数
  - `Reader::gs_of_logic` 成员函数
  - `Reader::find_logic` 成员函数 — GObjects 里找当前 BP_Logic_C：优先 GameStateRef 有效、索引最大（最新）的实例
  - `Reader::resolve_history` 成员函数 — 战斗日志的反射布局
  - `Reader::resolve_actions` 成员函数 — 动作流的反射布局：Action2 / SubAction 是原生结构体，键值结构体从数组的内层属性取
- `Reader::ActCache` 结构体 — 动作流：整个数组一次读入
  - `Reader::read_kvs` 成员函数
  - `Reader::read_actions` 成员函数
- `Reader::HistEntry` 结构体 — 战斗日志条目：类型 + 受影响的牌 {cardID, InstigatorID}
  - `Reader::history_entries` 成员函数
  - `Reader::read_history` 成员函数
  - `Reader::history_sources` 成员函数
  - `Reader::read_card_map` 成员函数 — 读 TMap<int32, UObject*>（TSparseArray + TBitArray<inline 4>）→ 卡牌列表
  - `Reader::resolve_buffs` 成员函数
  - `Reader::read_eff_cost` 成员函数
  - `Reader::read_card` 成员函数
  - `Reader::same_cards` 成员函数
  - `Reader::read_match` 成员函数
- `Reader::DraftLayout` 结构体
- `Reader::CamLayout` 结构体 — 相机管理器（类名含 CameraManager 的实例，随 find_logic 的扫描找）与 POV 字段偏移
- `Reader::HudCand` 结构体
- `Reader::DQ` 结构体
  - `Reader::last_read_error` 成员函数
  - `Reader::debug_u64` 成员函数 — 调试探针：直接读地址 / 把地址当 FName(index,number) 解码
  - `Reader::debug_probe_map` 成员函数 — 探针：打印 AllCardsInBattle 前若干条目的原始内容与对象身份
  - `Reader::debug_i32` 成员函数
  - `Reader::debug_fname_ptr` 成员函数

## app_cpp/src/util.hpp

**`// ---- utilities`**

- `find_by_key` 函数 — 卡牌详情 / 衍生来源表（card_details.inc，按 id 排序生成）
- `find_by_id` 函数
- `strip_variant` 函数 — 去掉变体后缀（_bal 平衡版、_cam 战役版等）
- `detail_fuzzy` 函数 — 拼写容错查找：游戏报出数据里没有的内部名（新卡 / 网站 id 与内部名拼写不同）时，
- `detail_of` 函数
- `gen_any` 函数 — 生成规则查找：数据里只登记了本体时，变体（如 card_event_overcast_bal）沿用本体的规则
- `draft_of` 函数 — 竞技场卡池（data/draft_pool.json → kDraftPool，tools/build_draft_pool.py 生成）…
- `hq_nation_of` 函数 — 总部卡的国家（data/hq_nations.json → kHqNations）：EFactionEnum，没有返回 0
- `import_id_of` 函数 — 卡组代码标识（data/import_ids.json → kImportIds，tools/extract_import_ids.py …
- `gen_of` 函数
- `gen_enemy_of` 函数
- `GenKind` 枚举
- `WeatherCat` 枚举 — 天气（预报）：打出预报牌 → 先选系别（雨 / 风暴 / 晴，选择动画对双方公开）→ 再从该系 2/4/6 费三种里选一张
- 全局：`WX_NAMES` `WX_KEYS`
- `weather_cat` 函数
- `weather_options` 函数 — 某系可能入手的天气牌（按 2 / 4 / 6 费
- `id_generated` 函数 — 卡牌实例 id 规则（实测）：开局套牌 / 总部为小号（< 1000）
- `turn_round` 函数 — 游戏的回合计数每方行动一次加 1
- `id_gen_turn` 函数
- `id_gen_seq` 函数
- `is_reserved_card` 函数 — reserved 的卡（游戏类默认对象 isReserved，来自 tools/extract_generators.py）
- `split_ids` 函数
- `gen_cands` 函数
- `gen_reserve_extra` 函数 — 当前模式下比规则池多出来的候选数（界面标注用）
- `GenStage` 结构体 — 多段开发（贝克街分队、直布罗陀巨岩、英国太平洋舰队…）：每段单独的说明与候选（当前模式下）
- `gen_stages` 函数
- `gen_certain` 函数 — 玩家能确定是哪张牌：卡面指定、且只有 1 种可能
- `ConvZone` 枚举 — 转换（ConvertCard，data/converters.json）：被转换的牌换成新实例（新 id），新牌的来源是执行转换的卡，
- `conv_of` 函数
- `conv_into` 函数
- `conv_certain` 函数 — 转换结果玩家能确定：卡面指定且只有 1 种
- `zh_of` 函数
- `widen` 函数
- `narrow` 函数
- `json_escape` 函数
- `json_quoted` 函数
- `read_file` 函数
- `write_file_atomic` 函数 — 先写 .tmp 再替换，写到一半退出不会弄坏原文件

## app_cpp/src/tracker_view.hpp

**`// ---- tracker filter`**

- 全局：`LOC_NAMES`
- `DeckTop` 枚举 — 牌库观察器（只吃原始快照，向下游只给方向标志与“置顶”记录，不暴露牌序）：
- 全局：`DECK_TOP_NAMES`
- `PlacedRec` 结构体 — end：插入到原始数组的哪一端（TOP_*）
- `MatchEdge` 结构体 — 换局判定（DeckWatch / MatchTracker 共用）
  - `MatchEdge::step` 成员函数
- `covert_hidden` 函数 — 隐蔽（Covert）单位在揭示前背面朝上：对方看不到是哪张、也看不到身材
- `opp_hand_shown` 函数 — 对方手牌里玩家看得到卡面的明牌
- `deck_stats_public` 函数 — 在牌库里的身材玩家能由公开信息推出的牌：流星——攻击结算之后，按结算后的身材（已计入反击伤害，如攻击单位后
- `DeckWatch` 结构体
  - `DeckWatch::observe` 成员函数
- `DeckOrientation` 类型别名
- `KnownCard` 结构体 — pos：距牌库顶第几张（1=顶），-1=未知
- `known_face` 函数
- `ViewAction` 结构体 — 过滤后的一条动作（动作流 Snapshot.actions → make_tracker_view → TrackerView.actio…
- `TrackerView` 结构体
- `hide_order` 函数
- `deck_revealed` 函数 — 牌库（权威 DeckCardIDs 顺序）里的明牌及其距顶位置
- `filter_actions` 函数 — 动作流的过滤（make_tracker_view 调用）
- `make_tracker_view` 函数
- `log_lists` 函数 — 战斗日志里有没有一条 type 类型、受影响的牌包含 id 的条目（inst 非空时要求发起者为 *inst，-1 = 不限）

## app_cpp/src/match_tracker.hpp

**`// ---- match tracker`**

- `Origin` 枚举 — 记牌：跨帧累计对方本局公开过的每一张实体牌（按 cardID 区分复制），再按卡名汇总：
- 全局：`ORIGIN_NAMES` `WHERE_GONE`
- `GenHow` 枚举 — cost：牌库里这张牌实例的当前费用（BaseCardObject.kredits
- `DeckEntry` 结构体 — gen：局内生成的牌
- `PlayedCopy` 结构体
- `PlayedGroup` 结构体
- `KnownSection` 枚举
- `KnownWhy` 枚举
- 全局：`WHY_NAMES`
- `KnownRow` 结构体 — cost：明牌的当前花费（按改费记录修正
- `GenHint` 结构体 — 对方衍生牌：src 为来源卡（空 = 未能归因）
- `is_hq_card` 函数

**`// ---- 亡计：卡面文字解析 + 授予亡计的牌（步兵第七十三联队提示用）`**

- `own_deathrattle` 函数 — 本单位卡面自带的亡计（“亡计：……”这一段，不含引号里授予其他单位的）
- `granted_deathrattle` 函数 — 授予亡计的牌给出的那段亡计：“亡计：……”引号里的内容
- `DrGrantKind` 枚举 — 让其他单位获得亡计 / 改变亡计的牌
- `DrGrantCard` 结构体
- 全局：`kDrGrantCards`
- `dr_grant_card` 函数
- `is_unit_detail` 函数

**`// ---- 我方手牌 / 牌库的改费 ----`**

- `CostTrig` 枚举 — 卡牌效果用 ChangeKreditCost 模式 1（加减基础花费）/ 2（设为某值）改我方手牌 / 牌库里的牌，改后的花费加密存放读不到
- `CostScope` 枚举
- `CostFilter` 枚举
- `CostRule` 结构体 — enemy：作用于打出者的对方（对方打出时改我方的牌）
- 全局：`kCostRules`
- `CostSrcRule` 结构体 — 按衍生来源改费（生成时就改好，my_src 是该来源）：set = 设为 val，否则 卡面 + val
- 全局：`kCostSrcRules`
- `kBondCards` 全局 — 协力牌（卡面文字里不写关键词）：card_data.json 里带 ability.bond 标签的卡（2026-11-13）
- `cost_rules_of` 函数
- `cost_src_rule` 函数
- `is_bond_card` 函数
- `cost_filter_ok` 函数 — cur：这张牌当前的花费（已含之前的改动）

**`// ---- 反制的触发时机（我方回合排除用）：卡面文字“敌方单位部署时 / 单位移至前线时 / 单位攻击时 / 敌方使用指令时 /`**

- `CmTrig` 枚举 — 友方单位被消灭时 / 友方总部受到伤害时……”
- `CmCond` 枚举
- `CmRule` 结构体
- 全局：`kCmRules`
- `CMT_ZH` 全局 — 排除理由里的时机名
- `MatchTracker` 结构体
- `MatchTracker::PubEvent` 结构体
- `MatchTracker::Play` 结构体 — side：左右下标
- `MatchTracker::SpawnEvent` 结构体
- `MatchTracker::ConvLeave` 结构体 — side：左右下标
- `MatchTracker::ConvBorn` 结构体
- `MatchTracker::ConvRec` 结构体
- `MatchTracker::MySrc` 结构体 — 我方局内生成的牌（卡名本来可见）的来源：转换配对 > 出牌顺序对齐 > 同回合时间窗口推测
- `MatchTracker::DrGrant` 结构体 — twice：义重如山（额外触发一次）
- `MatchTracker::DeadUnit` 结构体 — side：左右下标
- `MatchTracker::CovertRec` 结构体 — 对方场上隐蔽中的单位（B-061，track_covert）：id → {首次见到它隐蔽在场上的游戏回合（-1 = 接入第一帧就已在场）,
- `MatchTracker::DrPending` 结构体
- `MatchTracker::DrLoose` 结构体
- `MatchTracker::OpPrev` 结构体 — 豹式坦克 A 型 防磁装甲型（字节码）：每次行动后（OnAfterAttack / OnMoveToFrontline，含被迫移动）ope…
- `MatchTracker::GvLoc` 结构体 — side：左右下标
- `MatchTracker::GvRec` 结构体 — from：进入前所在区（-1 = 未知）
- `MatchTracker::IntelObs` 结构体 — 对方牌库情报（track_intel，情报窗 / 主窗口对方牌库页用）：我方打出巨人计算机（对方卡组里 3 张指令的复制洗入我方卡组）、
- `MatchTracker::IntelRow` 结构体 — copies：仍有效的观察里一共复制到几张（可能是同一张）
  - `MatchTracker::reset` 成员函数
- `MatchTracker::CmEvent` 结构体 — cond：这次时机满足的 CmCond
- `MatchTracker::CmExcl` 结构体 — card：触发时机的我方牌（对局诊断用
- `MatchTracker::CmMinePrev` 结构体
  - `MatchTracker::cm_reset_turn` 成员函数
  - `MatchTracker::track_counter_turn` 成员函数
  - `MatchTracker::cm_excluded` 成员函数 — 反制 cm 本回合是否已排除：某次时机发生时对方剩余指挥点 ≥ max_cost（对方手里这张最高可能的花费）却没触发
  - `MatchTracker::cm_fired_now` 成员函数
  - `MatchTracker::track_intel` 成员函数 — 对方牌库情报
  - `MatchTracker::track_grave` 成员函数 — 坟场：每个稳定帧比较全部 id 的位置
  - `MatchTracker::my_cost_fix` 成员函数 — 我方实例费用的规则修正
  - `MatchTracker::opp_src_cost` 成员函数 — 对方衍生来源改费（7075 铝 / 皇国二号兵器 / 警察辅助信使队 / 异乡之翼 / 供应链 / 航母战 / 先发制人）
  - `MatchTracker::opp_cost_fix` 成员函数 — 对方一张牌的当前花费（读取层未反射到 buffsFromCards 时的规则回退，以及未知手牌反制提示的区间推算）：
  - `MatchTracker::src_cost` 成员函数
- `MatchTracker::CostMod` 结构体 — by：最近一次
- `MatchTracker::CostPending` 结构体
- `MatchTracker::CostNote` 结构体
  - `MatchTracker::track_costs` 成员函数
- `MatchTracker::OppHandMod` 结构体 — 对方手牌受到的改费（kCostRules 里作用于对方手牌的：我方主动声呐 / 兰开斯特 / 雷暴 / 鹰号，对方自己的空中侦察 /
- `MatchTracker::OppDeckMod` 结构体 — 对方卡组受到的改费（国民服役：卡组中的英国指令和反制 -1
  - `MatchTracker::track_opp_hand_costs` 成员函数
  - `MatchTracker::track_ops` 成员函数 — 豹式防磁的行动次数：支援阵线 → 前线 记一次移动
  - `MatchTracker::track_deaths` 成员函数 — 每帧：先处理离场重置，再登记本帧打出的授予亡计的牌、解析指定目标，最后记新被消灭的单位
  - `MatchTracker::attribute` 成员函数 — 来源归因（无生成者字段时）：
  - `MatchTracker::forecast_source` 成员函数 — 天气牌的预报来源：天气牌在预报的“下个回合开始时”才入手，时间窗口归因够不着
  - `MatchTracker::track_converts` 成员函数 — 本回合出牌顺序 × id 序号对齐：id = 回合 × 1000 + 本回合第几张生成（双方共用计数）
  - `MatchTracker::resolve_my_sources` 成员函数 — 我方衍生牌的来源（每帧，在转换配对与出牌顺序对齐之后）
  - `MatchTracker::align_by_order` 成员函数
  - `MatchTracker::origin_of` 成员函数
  - `MatchTracker::track_covert` 成员函数 — 对方场上隐蔽中的单位：第一次见到时记下回合，离场或揭示（covert_hidden 不再成立）COVERT_MISS_FRAMES 帧后去掉
  - `MatchTracker::update` 成员函数

## app_cpp/src/snapshot_io.hpp

**`// ---- states`**

- `HoverInfo` 结构体
- `AppState` 结构体
- 全局：`g_app` `g_hwnd` `g_tip`

**`// ---- snapshot io`**

- `g_live_dir` 全局 — 快照输出目录：exe 同目录 live（bin/ 时 ../live）
- `g_assets_dir` 全局 — 初始化于 main：exe 同目录 assets，
- 全局：`g_snap_io_mtx` `g_snap_last_dir`
- `g_snap_last_key` 全局 — 上次落盘的快照去时间戳正文（不变时不写盘）
- `unix_ms` 函数
- `write_status_snapshot` 函数
- `write_snapshot` 函数

## app_cpp/src/deck_book.hpp

**`// ---- deck book`**

- `deck_code_cards` 函数 — 游戏卡组代码 → {2 字符 import_id: 张数}
- `deck_add_card` 函数 — 卡名 → import_id 计数（没有代码的牌不计）
- `deck_similarity` 函数 — 两份卡组的相似度：共同张数 / 较大的总张数
- `DeckBook` 结构体
  - `DeckBook::merge` 成员函数 — 读到的套牌并进来（同编号的以新读到的为准
  - `DeckBook::match` 成员函数 — 按卡牌内容找这套卡组：国家相同、相似度 ≥ 0.8 里最像的
  - `DeckBook::empty` 成员函数
- 全局：`g_decks`

## app_cpp/src/recorder.hpp

**`// ---- match recorder`**

- `MatchRecorder` 结构体 — 对局自动记录：逐帧比较【已过滤】的 TrackerView，把卡牌在牌区间的流转写成 JSONL
- `MatchRecorder::St` 结构体 — side：0 我方 1 对方
- `MatchRecorder::LogSeen` 结构体 — 战斗日志条目（log 事件）：条目序号 → {签名, 连续不变的帧数}
  - `MatchRecorder::is_unit_card` 成员函数
  - `MatchRecorder::active_side` 成员函数
  - `MatchRecorder::slots_for` 成员函数
  - `MatchRecorder::spend_play` 成员函数 — 打出（从手牌）时扣费，返回用到的费用（-1 = 未知 / 不扣）
  - `MatchRecorder::kredit_lines` 成员函数
  - `MatchRecorder::active_of` 成员函数 — 回合 t 的行动方（双方交替行动，按奇偶投票）
  - `MatchRecorder::esc` 成员函数
  - `MatchRecorder::qs` 成员函数
  - `MatchRecorder::faction_key` 成员函数 — EFactionEnum（--diag-enums faction）
  - `MatchRecorder::loc_name` 成员函数
  - `MatchRecorder::is_public` 成员函数
  - `MatchRecorder::action_of` 成员函数
  - `MatchRecorder::save_static_order` 成员函数
  - `MatchRecorder::emit` 成员函数
  - `MatchRecorder::t_now` 成员函数
  - `MatchRecorder::head` 成员函数
  - `MatchRecorder::visible` 成员函数 — 当前帧玩家可见的位置表
  - `MatchRecorder::state_event` 成员函数
  - `MatchRecorder::origin_of` 成员函数

**`// ---- 记牌器重启后接着记同一局 ----`**

  - `MatchRecorder::post_line` 成员函数
  - `MatchRecorder::arena_post` 成员函数
  - `MatchRecorder::game_mode_key` 成员函数 — 对局模式名（header 的 mode.name）：E_GameMode 取值 2026-11-16 在主菜单逐个点选、开局实测
  - `MatchRecorder::mode_key` 成员函数 — 本局的模式（B-072）：依次看 ①对局控制器的大厅类型（这一局实际进的大厅：EPVPMatchType / EAIMatchType，原…
  - `MatchRecorder::knockout_kind` 成员函数 — 淘汰赛的种类（B-073）：按服务器给的英文赛事名（"Iron Tournament - November 2026"）
  - `MatchRecorder::my_deck_of` 成员函数 — 我方套牌（B-078）：开局卡组（cards：import_id → 张数）按卡牌内容在卡组本 g_decks 里找（锦标赛等另选的卡组也…
  - `MatchRecorder::mode_fields` 成员函数 — header / mode 事件里 mode 对象的内容（不含花括号）
  - `MatchRecorder::key_hex` 成员函数
  - `MatchRecorder::jl_field` 成员函数
  - `MatchRecorder::try_resume` 成员函数 — 0 = 没有可接续的记录
  - `MatchRecorder::rebase` 成员函数
  - `MatchRecorder::resync_tick` 成员函数
  - `MatchRecorder::begin` 成员函数
  - `MatchRecorder::end_kind` 成员函数 — 结束方式：败方总部估算血量 ≤ 0 → hq_destroyed
  - `MatchRecorder::finish` 成员函数
  - `MatchRecorder::visible_target` 成员函数 — 攻击 / 总部伤害 / 攻防变化
  - `MatchRecorder::hq_left` 成员函数
  - `MatchRecorder::hq_exact` 成员函数
  - `MatchRecorder::battle_events` 成员函数 — pre：场上单位的攻击（及其认领的总部伤害），排在本帧卡牌移动之前
  - `MatchRecorder::on_disconnect` 成员函数
  - `MatchRecorder::log_destroyer` 成员函数 — 战斗日志里最后一条消灭了 id 的条目（destroy / multipledestroy）的发起者
  - `MatchRecorder::log_events` 成员函数 — 战斗日志 → log 事件
  - `MatchRecorder::act_short` 成员函数 — 动作流 → action 事件（卡名只取玩家看得到的，同 log 事件）
  - `MatchRecorder::all_digits` 成员函数
  - `MatchRecorder::action_events` 成员函数 — cur：本帧的可见位置表（卡名取最新的
  - `MatchRecorder::mulligan_tick` 成员函数 — 调度汇总：调度中收集开局手牌（退回第一张之前出现在手里的牌，含发牌动画中陆续到的）
  - `MatchRecorder::action_attacks` 成员函数 — 动作流里的攻击 → attack 事件（by "action"）
  - `MatchRecorder::update` 成员函数
- `g_rec` 全局 — 只在轮询线程（持 g_app.mtx）里使用

## app_cpp/src/demo.hpp

- `fill_demo` 函数 — demo：布局预览（原版“示例布局”同义）——用合成对局数据填充界面，不连接游戏

## app_cpp/src/arena.hpp

**`// ---- arena ratings`**

- `ArenaRange` 结构体 — 竞技场评分（B-030）：给竞技场卡池（kDraftPool）的卡打分，按“这是选到的第几张”分区间：
- `ArenaRatings` 类型别名 — 卡牌内部名 → 区间（按 lo 排序）
- 全局：`g_arena`
- `ARENA_MAX_RANGES` 全局 — 每张卡最多几个区间（界面按钮编号用）
- 全局：`kNationKeys` `kNationZh`
- `kRarityKeys` 全局 — DraftCard.rarity 1..4
- 全局：`kRarityZh`
- `kRarityMaxCopies` 全局 — 一副竞技场卡组里同名卡的张数上限（按稀有度）
- `arena_is_nation` 函数 — 国家评分（选牌提示在选总部那一轮用）：存在同一张评分表里，键为 "nation:<国家>"（kNationKeys），只有一个区间 [1,…
- `arena_nation_id` 函数
- `arena_nation_of_id` 函数
- `arena_max_copies` 函数 — 这张卡最多能选几张：按竞技场卡池里的稀有度
- `arena_is_flat` 函数 — 只有一个区间且覆盖全部张数 = “不区分张数”的评分（快速评分写出的就是这种）
- `arena_sort` 函数
- `arena_overlap` 函数 — 区间有重叠时返回提示（区间本身总是 1 <= lo <= hi <= arena_max_copies）
- `arena_rating_of` 函数 — 第 n 张（从 1 起）这张卡的评分
- `arena_num` 函数

**`// ---- 竞技场选牌提示（B-033）：本轮每个候选按“再选它是第几张”（已选张数 + 1）取各启用评分方案的评分（一个方案一列）。`**

- `DraftScore` 结构体 — 读取层给的是选牌界面上本来就看得到的候选与已选的牌（Snapshot.draft），不涉及对局
- `DraftPick` 结构体
  - `DraftPick::kth` 成员函数 — 评分取哪一张：选完后手里是第几张（nth + copies - 1，超过上限按上限）
- `DraftHint` 结构体
- `draft_hq_nation` 函数 — 总部卡（选国家那一轮的候选）的国家（kHqNations）
- `draft_hint` 函数 — sets：每个启用方案的评分（nullptr = 读不到，整列未评分）
- `demo_draft` 函数 — 演示 / 测试用的一轮选牌（--render-overlay-png ... draft、--overlay-test）：已选过一张 Pa…

**`// ---- 最小 JSON 解析（只用于评分文件）：对象 / 数组 / 字符串（含 \u 转义，转 UTF-8）/ 数字 / true false null`**

- `JVal` 结构体
- `JVal::Type` 枚举
  - `JVal::get` 成员函数
- `JParser` 结构体
  - `JParser::ws` 成员函数
  - `JParser::fail` 成员函数
  - `JParser::put_utf8` 成员函数
  - `JParser::hex4` 成员函数
  - `JParser::str` 成员函数
  - `JParser::val` 成员函数
- `json_parse` 函数 — 解析整个文本

**`// ---- 评分文件 ↔ ArenaRatings`**

- `ArenaImportStats` 结构体
- `arena_name_index` 函数 — 中文卡名 → 卡池内部名（卡池内同名的不收，导入时算对不上）
- `arena_parse_range` 函数 — 一个区间：{"range": [A, B], "rating": C}
- `arena_parse` 函数 — 解析评分文件
- `arena_json` 函数 — 写出：卡池里每张卡一行（没评分的 ratings 为 []），按内部名排序

**`// ---- 评分方案（B-032）：可以有多套评分，切换使用。`**

- `ArenaSet` 结构体 — 用户方案：live/arena/<方案名>.json（用户数据，不在发布包里，更新程序不会覆盖
- `g_arena_sets` 全局 — 用户方案（按名字）在前，内置方案在后
- `g_arena_set` 全局 — 当前方案
- 全局：`g_arena_set_builtin`
- `g_arena_builtin_dir` 全局 — assets/arena_ratings（wmain 里按 exe 位置解析）
- `g_arena_loaded` 全局 — 当前方案文件读坏时为 false：不自动保存，免得覆盖掉（已另存一份 .broken）
- `g_arena_persist` 全局 — false = 不读写任何评分文件（演示渲染）
- `g_arena_recycle` 全局 — 删除方案时移到回收站（--arena-test 设 false：直接删临时目录里的文件）
- `g_arena_quick` 全局 — 快速评分：不区分张数，一张卡一个评分（存 live/arena.ini 的 quick）
- `g_arena_msg` 全局 — 竞技场页底部的状态提示
- 全局：`g_arena_msg_err`
- `arena_set_msg` 函数
- `arena_user_dir` 函数
- `arena_ini` 函数
- `arena_set_path` 函数
- `arena_file` 函数
- `arena_readonly` 函数
- `file_exists` 函数
- `DraftSetRef` 结构体 — 选牌提示启用的评分方案（按启用顺序成列，最多 DRAFT_SETS_MAX 个）：current = 跟随竞技场页的当前方案
- 全局：`DRAFT_SETS_MAX`
- `draft_sets_text` 函数
- `draft_sets_parse` 函数
- `arena_ini_save` 函数 — live/arena.ini 自己按 UTF-8 读写：WritePrivateProfileString 新建的 ini 是 ANSI …
- `arena_ini_read` 函数 — 读 live/arena.ini 的 [arena] 段：键 → 值（UTF-8，可带 BOM）
- `arena_quick_save` 函数
- `arena_name_error` 函数 — 方案名：去掉首尾空白
- `arena_set_exists` 函数
- `arena_free_name` 函数 — 没被占用的用户方案名：base、base 2、base 3…
- `arena_list_dir` 函数
- `arena_scan_sets` 函数 — 重新列出两个目录里的方案（当前方案即使还没写过文件也列出）
- `arena_save` 函数
- `arena_open_set` 函数 — 打开一个方案：读进 g_arena，记为当前方案
- `arena_load` 函数 — 启动：读开关与当前方案
- `arena_switch` 函数 — 切换到已有的方案（先保存不需要：每次修改都已即时保存）
- `arena_create_set` 函数 — 新建用户方案：from = 初始评分（空 = 空方案）
- `arena_rename_set` 函数
- `arena_delete_set` 函数 — 删除当前用户方案（移到回收站）
- `draft_set_ratings` 函数 — 选牌提示用的各方案评分：当前方案用内存里的 g_arena（编辑即时生效），其他方案读文件（按修改时间缓存）
- `draft_set_label` 函数
- `draft_hint_enabled` 函数
- `arena_import_msg` 函数
- `arena_read_import` 函数
- `arena_import` 函数 — 导入到当前方案：replace = 先清空当前方案
- `arena_import_new` 函数 — 导入为新方案：方案名取文件名（重名时加序号），导入后切换过去
- `arena_export` 函数

## app_cpp/src/draft_record.hpp

**`// ---- draft recorder`**

- `local_stamp` 函数 — 竞技场选牌记录（B-077）：轮询线程每帧看【已过滤】的 TrackerView.s.draft（选牌界面的候选与已选，玩家画面上本来就有…
- `is_hq_name` 函数
- `DRAFT_DECK_CARDS` 全局 — 卡组张数（不含总部）：游戏的 TotalCardCount 把第一轮选的总部也算在内（40 = 总部 + 39 张），未读到时按 39
- `draft_deck_total` 函数
- `DraftPickRec` 结构体 — 一轮选牌记录（jsonl 全文）→ 结构（选牌记录页、自检、接续都用）
- `DraftRun` 结构体
  - `DraftRun::count` 成员函数
- `draft_parse` 函数
- `DraftRecorder` 结构体
  - `DraftRecorder::emit` 成员函数
  - `DraftRecorder::t_now` 成员函数
  - `DraftRecorder::cards_json` 成员函数
  - `DraftRecorder::contains` 成员函数
  - `DraftRecorder::deck_count` 成员函数
  - `DraftRecorder::try_resume` 成员函数 — 记牌器重启：最近一个没选完、已选的牌都在 P 里的记录文件接着写
  - `DraftRecorder::begin` 成员函数
  - `DraftRecorder::update` 成员函数
- `g_draft_rec` 全局 — 只在轮询线程（持 g_app.mtx）里使用

## app_cpp/src/opp_decks.hpp

**`// ---- opp deck book`**

- `OppVariant` 结构体
- `OppDeck` 结构体
- `OppDeckBook` 结构体
- `OPPDECK_AWAY_FRAMES` 全局 — 对局进行中连续这么多帧（250ms 一帧）读不到对局才当作已离开（没读到结束就退出的对局）
- `trim` 函数
- `oppdeck_variant_total` 函数
- `g_oppdeck_persist` 全局 — false：演示 / 自检，不读写 opp_decks.json
- `g_opp` 全局 — 界面线程写卡组
- `oppdeck_parse` 函数 — 游戏卡组代码 → 国家与牌
- `oppdeck_demo_code` 函数 — 演示 / 自检用的一副卡组代码（B-089 / B-090）：从卡组代码标识表里从 skip 起顺次取 n 张非总部卡，

**`// ---- persistence`**

- `oppdeck_path` 函数
- `oppdeck_load` 函数 — 启动后由轮询线程（oppdeck_poll）第一次调用
- `oppdeck_save` 函数 — 界面线程和轮询线程都会调用：拼内容和写文件都在锁内，免得旧内容晚于新内容落盘

**`// ---- 编辑（界面线程；默认名称 oppdeck_default_name 在 page_oppdeck.hpp）`**

- `oppdeck_add` 函数 — 添加卡组：同一份代码（牌表与国家完全一致）已经存过时不重复添加，直接返回那一套的 id
- `oppdeck_add_variant` 函数 — 给已有卡组添加一个变种：主国与盟国必须与该卡组一致
- `oppdeck_remove_variant` 函数 — 删除指定变种（至少保留 1 个变种）
- `oppdeck_remove` 函数
- `oppdeck_set_active` 函数 — 设为唯一备选（id == 0 清空
- `oppdeck_add_active` 函数
- `oppdeck_toggle_active` 函数
- `oppdeck_clear_actives` 函数
- `oppdeck_set_keep` 函数
- `oppdeck_keep` 函数
- `oppdeck_all` 函数 — id 升序（拷贝，界面线程用）
- `oppdeck_active_ids` 函数
- `oppdeck_active_id` 函数
- `oppdeck_ver` 函数
- `oppdeck_poll` 函数 — 轮询线程（持 g_app.mtx）：第一次调用时读卡组文件

## app_cpp/src/board_log.hpp

**`// ---- leaderboard log`**

- `fnv_hex` 函数 — 排行榜记录（B-076）：读取层读到的排行榜（TrackerView.s.boards，游戏里打开过的天梯 / 锦标赛排行榜，公开信息）内…
- `board_hash` 函数
- `board_line` 函数
- `board_parse_line` 函数 — 一行排行榜记录 → LeaderBoard（统计页 / 自检用）
- `LeaderLog` 结构体
  - `LeaderLog::path_of` 成员函数
  - `LeaderLog::file_last_hash` 成员函数
  - `LeaderLog::update` 成员函数
- `g_lb_log` 全局 — 只在轮询线程（持 g_app.mtx）里使用

## app_cpp/src/poll.hpp

**`// ---- deck book io`**

- `deck_book_path` 函数 — 卡组本（g_decks，B-078）存在 live\decks.json：{"schema":1,"decks":[{id, name, …
- `deck_book_load` 函数
- `deck_book_save` 函数

**`// ---- poll thread`**

- `poll_loop` 函数

## app_cpp/src/ui_base.hpp

**`// ---- rendering`**

- `exe_dir` 函数
- `load_card_art` 函数

**`// ---- UI 风格`**

- `ui` 命名空间 — 布局沿用原版截图 verification/ui/*.png（无边框圆角窗口、左侧栏 + 标题区 + 圆角卡片 + 圆角列表行），
- 全局：`ui::FONT`
- `ButtonId` 枚举
- `AppPage` 枚举 — 侧栏“工作台”的页面：实时记牌（四个面板）/ 悬浮窗（各悬浮窗的开关、最小化、复位）/ 竞技场（卡池评分）/ 选牌记录（竞技场逐轮回看）/
- 全局：`g_page`
- `UiButton` 结构体
- `g_buttons` 全局 — 逻辑坐标
- `g_scale` 全局 — DPI / 96
- 全局：`g_topmost`
- `APP_VERSION` 全局 — 项目版本（发布包 Kards-Decktip-V2.x.zip）
- `g_overlay_on` 全局 — 游戏内叠加层开关（主窗口按钮 / Ctrl+Shift+K）
- `round_rect_path` 函数
- `fill_round` 函数
- `stroke_round` 函数
- `fill_round_grad` 函数 — 渐变圆角填充（默认上→下
- `with_alpha` 函数
- `soft_shadow` 函数 — 多层柔和投影（暗色主题下为黑色，alpha 按 3 倍放大），spread 为扩散半径，dy 为下移，alpha 为中心处累计不透明度的近…
- `hline` 函数
- `font_of` 函数 — 字体 / 排版格式缓存：GDI+ 每次新建 Font 很贵（每帧几百次文字）
- `format_of` 函数
- `text` 函数 — 文本：单行，超出省略
- `text_width` 函数
- `pill` 函数 — 胶囊标签，右对齐到 right
- `tag` 函数 — 标签两档：strong = 强调色淡底 + 强调色字
- `count_chip` 函数 — 数量徽章“×n”：n>1 时强调色淡底，n==1 时只显示淡色文字
- `doc_icon` 函数 — 原版的“文档”图标（圆角矩形 + 两条横线）
- `tile_bitmap` 函数 — 卡图圆角缩略图
- `card_tile` 函数 — scale：当前 Graphics 的“逻辑→设备”缩放（须为纯缩放、无平移）
- `hovered` 函数
- `to_rect` 函数
- `origin_label` 函数
- `card_label` 函数
- `src_text` 函数 — 衍生来源的说明：“由 X 转换” / “来自 X”（精确）/ “推测来自 X”
- `deck_src_note` 函数 — 我方牌库行的来源：开局套牌为空
- `cost_note_text` 函数 — 改了我方某张牌的花费、但不知道是哪张（雷暴等随机效果 / 日志没对上被选中的牌）
- `deck_cost_note` 函数 — 我方牌库行：费用被效果改过时注明（“花费 0（卡面 4）”）
- `weather_options_label` 函数 — 某系天气的可能选项：“暴雨 2 / 骤雨 4 / 季风雨 6”（with_cost = false 时只列卡名）
- `card_tip` 函数
- `panel` 函数 — 面板标题 + 右侧计数（外观见 panel_chrome）
- `panel_chrome` 函数 — 面板外观（投影 / 白底 / 描边 / 标题竖条 / 分隔线）：静态，烘焙进背景缓存位图
- `list_row` 函数 — 原版列表行：编号列 + 图标砖 + 名称/副行
- `add_button` 函数

**`// ---- 面板滚动`**

- `PanelId` 枚举 — 每个面板的内容区都可滚动：滚轮（悬停在面板上）或拖动右侧滚动条
- `ClickInfo` 结构体 — 点击卡牌 → 详情层
- 全局：`g_clicks`
- `g_detail` 全局 — 详情栈（卡牌 id），空 = 未打开
- `g_detail_stage` 全局 — 多段开发：详情层正在看第几段（换卡 / 返回时归零）
- 全局：`g_detail_box` `SCROLLBAR_W`
- `PanelScroll` 结构体
  - `PanelScroll::scrollable` 成员函数
  - `PanelScroll::max_off` 成员函数
  - `PanelScroll::clamp` 成员函数
- 全局：`g_scroll`
- `g_drag` 全局 — 正在拖动滚动条的面板
- 全局：`g_drag_y0`
- `Scroller` 结构体
  - `Scroller::Scroller` 成员函数
  - `Scroller::x` 成员函数
  - `Scroller::w` 成员函数 — 右侧留给滚动条
  - `Scroller::visible` 成员函数
  - `Scroller::hot` 成员函数
  - `Scroller::hover` 成员函数
  - `Scroller::click` 成员函数
  - `Scroller::section` 成员函数 — 分组小标题
  - `Scroller::note` 成员函数
  - `Scroller::finish` 成员函数
- `origin_short` 函数
- 全局：`WHY_LBL` `WHY_TIP`
- `text_height` 函数
- `first_line` 函数
- `stats_line` 函数
- `draw_detail` 函数 — 卡牌详情层：描述 + 数值
- `open_detail` 函数
- `stats_text` 函数 — 牌库里的身材（流星等）：“身材 4/4”
- `join_sub` 函数
- `face_note` 函数 — 明牌的卡面数值与卡面（详情数据）不同时注明（B-095）：“花费 2（卡面 4）”“攻 5 / 防 3（卡面 4 / 2）”，用 · 连接
- `deck_vals_text` 函数 — 牌库 / 衍生提示的花费与身材说明：身材变化时用 face_note 对比卡面，未变化但仍带出（如 1/1 流星）时用 stats_tex…
- `maybe_cost_text` 函数 — 可能改了这张明牌的费用、但不确定的来源：“可能被 X、Y 改费”

## app_cpp/src/main_view.hpp

**`// ---- 主窗口 / 游戏内叠加层共用的汇总`**

- `intel_copies_note` 函数 — 对方牌库情报（MatchTracker::intel）的说明：第几回合、由哪张牌看到
- `intel_sub` 函数
- 全局：`INTEL_TIP`
- `OppDeckSummary` 结构体 — 对方牌库：牌库顶（明牌 / 置顶，按顺序）+ 已知在库（洗入 / 曾公开放回，按卡名·原因·来源汇总）+ 未知张数
- `OppDeckSummary::InDeck` 结构体
- `opp_deck_summary` 函数
- `HandSlot` 结构体 — 对方手牌（按手牌顺序）：只有玩家能确定的牌才有卡名（明牌 / 曾公开后回手 / 卡面唯一指定的衍生牌）
- `opp_hand_slots` 函数
- `HandGroupKind` 枚举 — 对方手牌按“玩家能知道什么”分组显示：
- `HandGroup` 结构体
- `opp_hand_cost_notes` 函数 — 对方手牌受到的改费：“手牌中有 X 张牌受到 A 影响（改了什么）”，同一张来源合并（取并集）
- `group_hand` 函数
- `draw` 函数

**`// ---- 内容卡片 ----`**

**`// ---- 背景 + 静态外观：渐变底、柔光、侧栏、各面板投影与白底（大面积抗锯齿 / 多层投影很贵：`**

**`// ---- 侧栏 ----`**

**`// ---- 标题区 ----`**

- `save_png` 函数

## app_cpp/src/counters.hpp

**`// ---- 局内计数（悬浮窗用）`**

- `faction_zh` 函数 — EFactionEnum → 卡牌数据里的国家名
- `AllyInfo` 结构体 — 对方盟国：对局开始时不公开
- 全局：`ALLY_MAX`
- `opp_ally_info` 函数
- `BoardThreat` 结构体 — 场上能打到敌方总部的攻击力（side：Snapshot 下标）
- `board_threat` 函数
- `mine_has` 函数 — 我方手牌 / 牌库里有某张牌（按去掉变体后缀的内部名）
- `opp_played` 函数
- `opp_nation` 函数 — 对方主国 / 已公开的盟国是否为某国（盟国未公开时只看主国）

**`// ---- 反制提示：对方手牌里可能有、且对方剩余指挥点够触发的反制`**

- `CounterOpt` 结构体 — 实测（对局记录）：反制放下时不扣费，内存里仍在对方手牌区
- `CounterInfo` 结构体
- `is_counter_card` 函数
- `faction_of_zh` 函数 — 卡名对应的 EFactionEnum（faction_zh 的反查）
- `counter_pool` 函数 — 卡池里某国的反制（按卡名）
- `counter_cost` 函数 — 一张对方手牌如果是反制 cm（卡面 base），它当前可能的花费：
- `counter_info` 函数
- `UprisingInfo` 结构体 — 起义：“对所有单位造成等同于本局对战此前被消灭的波兰单位数的伤害”——双方被消灭的波兰单位都算
- `uprising_info` 函数
- `mine_on_board` 函数 — 我方场上（支援阵线 + 前线）有某张牌
- `kLastDeadCards` 全局 — 上一个被消灭的友方单位：荣誉称号 / 特殊增援 / KV-85 用“上 1 个被消灭的友方单位”，伊尔-10 用“上 1 个被消灭的友方陆…
- `is_ground_detail` 函数 — 陆军 = 步兵 / 坦克 / 火炮（空军 = 战斗机 / 轰炸机）
- `LastDeadInfo` 结构体
- `last_dead_info` 函数
- `CovertUnit` 结构体 — 隐蔽（B-061）：对方场上当前隐蔽中的单位（背面朝上，卡名看不到）
- `CovertInfo` 结构体
- `covert_info` 函数
- `pool_unit` 函数 — 乌拉尔类卡牌：消灭 1 个友方单位，随机加入 1 个花费相关的单位——乌拉尔工厂（+1 同国单位）/ 红色旗帜（+2 同国单位）/
- `upgrade_source` 函数
- `unit_type_zh` 函数 — ETypeEnum → 中文（0 = 任意单位）
- `upgrade_pool` 函数 — 国家 + 类型（0 = 任意单位）+ 花费 → 候选单位（按中文名排序）
- `UpgradeTarget` 结构体
- `UpgradeSection` 结构体
- `UpgradeInfo` 结构体
- `upgrade_info` 函数
- `upgrade_title` 函数 — 窗口标题：只列手牌里有的乌拉尔类卡牌（如“乌拉尔工厂”或“乌拉尔工厂 / 红色旗帜”）
- `active_lr` 函数 — 回合 turn 的行动方（左右下标）：先手方走奇数回合
- `DrLine` 结构体 — src 空 = 卡面自带
- `DrEntry` 结构体 — extra：额外触发次数（义重如山）
- `DrSummary` 结构体
- `deathrattle_summary` 函数

**`// ---- 坟场：一方已打出的指令 / 反制、阵亡的单位、弃置的牌、移出对局（含被转换掉）的牌，以及持续生效的总部能力 / 全局改费。`**

- `GraveCat` 枚举 — 弃牌区是公开区
- 全局：`GRAVE_CAT_ZH`
- `cost_aura_text` 函数 — 持续生效：只提示“使友方 / 敌方总部获得：“……””的指令（女武神的骑行、跳岛战术、洋基周刊、方面军等），打出后本局一直有效
- `hq_grant_card` 函数
- `GraveRow` 结构体
- `AuraRow` 结构体 — 持续生效：总部能力 / 全局改费
- `GraveInfo` 结构体
- `grave_info` 函数

**`// ---- 对手卡组（B-089）：导入的对手备选卡组（B-090：可多套、每套可含多变种）里，本局还没用过的牌。`**

- `nation_key_zh` 函数 — 只看玩家自己提供的卡组与公开信息：对方主国（总部）、对方盟国（opp_ally_info，绝不读 Snapshot.ally_factio…
- `opp_variant_compatible` 函数
- `OppImportRow` 结构体
- `OppImportInfo` 结构体
- `opp_import_info` 函数

## app_cpp/src/overlay.hpp

**`// ---- 游戏内悬浮窗`**

- `ov` 命名空间 — 三个独立的悬浮窗（分层窗口，按像素 alpha）：对方手牌条、我方牌库、对方牌库
- `ov::BASE_W` 全局 — ZOOM：在等比缩放之上整体放大，游戏里更易读

**`// ---- 悬浮窗的三种样式（尺寸 / 圆角统一由这里给出，绘制用 ov_counter / ov_card_begin / ov_list_begin）`**

- `ov::PANEL_W` 全局 — 计数器 COUNTER：单行胶囊，强调色竖条 + 左标签 + 右数值，状态用边框 / 数值颜色表示（场攻 / 疲劳）
- 全局：`ov::CARD_R` `ov::SIDE_W`
- `ov::SIDE_MARGIN` 全局 — 牌库窗默认位置：距左 / 右边缘、距顶
- `ov::GRIP_H` 全局 — 牌库窗底边调高区 / 最小高度
- 全局：`ov::ROW_H` `ov::HAND_PAD`
- `ov::HAND_NOTE_H` 全局 — 手牌条底部的改费提示：每行高度 / 至少留出的宽度
- 全局：`ov::STATUS_W`
- `ov::CNT_LINE` 全局 — 局内计数块：每行高 / 上下内边距 / 与下方间距
- `ov::DET_W` 全局 — 卡牌详情窗：宽 / 头部高 / 最小高
- `ov::MINI_W` 全局 — 最小化后的胶囊条
- `ov::DOCK_SNAP` 全局 — 贴边：松手时离左 / 右边缘多近算贴边 / 收起后露出的细条宽
- `ov::TUCK_DELAY` 全局 — 贴边：鼠标离开多久后收起（毫秒）
- `ov::SLOTS_W` 全局 — 炸槽计数（信息卡）：每行高
- `ov::ATK_W` 全局 — 场攻（计数器）
- `ov::FAT_W` 全局 — 疲劳（计数器）
- `ov::UP_W` 全局 — 起义（信息卡）：内容高
- `ov::D73_W` 全局 — 七十三联队（信息卡）：最高占画面比例
- `ov::LAST_W` 全局 — 上一个阵亡（信息卡）
- `ov::UPG_W` 全局 — 乌拉尔类卡牌（信息卡）：最高占画面比例
- `ov::CHIP_H` 全局 — 候选卡名小标签：高 / 间距
- `ov::GRAVE_W` 全局 — 坟场（列表面板）：默认最高占画面比例
- `ov::COV_W` 全局 — 隐蔽（信息卡）
- `ov::CM_W` 全局 — 反制提示（列表面板）：默认最高占画面比例
- `ov::OD_W` 全局 — 对手卡组（列表面板）：默认最高占画面比例
- `ov::DRAFT_ROW` 全局 — 竞技场选牌提示（信息卡）：本轮候选 A / B / C 各一行
- 全局：`ov::DRAFT_FALLBACK_STEP`
- `OvRow` 结构体
- `OvRow::Kind` 枚举
  - `OvRow::height` 成员函数
- `ov_section` 函数
- `ov_note` 函数
- `ov_rows_h` 函数
- `ov_top_row` 函数 — 牌库顶行（敌我共用）
- `OvCount` 结构体 — 一帧悬浮窗要显示的全部内容（加锁拷出，之后绘制不再碰共享状态）
- `OvData` 结构体
- `ov_counts_h` 函数
- `ov_collect` 函数

**`// ---- 绘制（设计坐标；k = 设计→设备缩放，卡图按设备像素 1:1 贴图）`**

- `ov_row` 函数
- `OvPanelId` 枚举 — 炸槽计数（双方失去过的指挥点槽）、场攻 / 疲劳（我方 / 对方各一个“友方 / 敌方场攻：X”+“下一次疲劳伤害：X”）是独立的小窗，可…
- `OVP_SAVED` 全局 — 详情窗之前的窗保存位置
- `ov_pill` 函数
- `ov_minimizable` 函数 — 场攻 / 疲劳只有一行、选牌提示附在卡牌上，不需要最小化
- `ov_dockable` 函数 — 选牌提示附在卡牌上、详情窗跟随点击处，不贴边
- `OvBtn` 枚举 — 点击区（设计坐标，窗口内）：打开卡牌详情（card 或天气系别 wx），或详情窗的按钮
- `OvItem` 结构体
- `OvClick` 结构体
- `OvWin` 结构体
- 全局：`g_ov`
- `g_ov_data` 全局 — 最近一次采集的内容（位置跟随时复用）
- `g_ov_game` 全局 — 游戏客户区（屏幕坐标）
- `g_ov_k` 全局 — 设计→设备缩放
- `g_ov_hand_sw` 全局 — 手牌卡位宽（随张数压缩）
- `g_ov_persist` 全局 — 测试 / 离屏渲染时不写 overlay.ini
- `g_ov_drag` 全局 — 正在拖动的窗
- `g_ov_resizing` 全局 — true = 拖底边调高
- `g_ov_grab` 全局 — 按下点：窗内偏移（设备像素）/ 屏幕坐标
- `g_ov_h0` 全局 — 调高开始时的窗口高度（设备像素）
- 全局：`g_ov_moved`
- `g_ov_sdrag` 全局 — 正在拖动滚动条的窗
- `g_ov_sgrab` 全局 — 按下点相对滑块上沿（设计坐标）
- `g_ov_detail` 全局 — 卡牌详情窗：详情栈（“返回”回到上一张）与锚点（打开它的窗、被点元素的位置，设计坐标、相对游戏客户区）
- 全局：`g_ov_det_from`
- `g_ov_det_stage` 全局 — 多段开发：正在看第几段（详情栈变化时归零）
- `g_ov_det_ax` 全局 — 被点元素：中心 x / 上沿 y
- `g_ov_det_content` 全局 — 详情内容总高（设计坐标
- `g_ov_d73_content` 全局 — 七十三联队窗（0 我方 1 对方）内容总高（每次采集后测量）
- `g_ov_upg_content` 全局 — 乌拉尔类卡牌窗内容总高（每次采集后测量）
- `ov_scrollbar` 函数 — 滚动条：轨道 + 滑块（拖动中高亮）
- `ov_scroll_to_thumb` 函数 — 把滑块上沿移到 y（设计坐标）对应的滚动位置
- `ov_min_button` 函数 — 标题栏上的最小化按钮（“–”）：画出来并登记点击区
- `ov_paint_mini` 函数 — 最小化后的胶囊条：强调色竖条 + 标题 + 张数 + 还原图标

**`// ---- 三种样式的公共绘制（见 namespace ov 开头的说明）`**

- `ov_frame` 函数 — 外框：面板底色 + 描边
- `ov_small_head` 函数 — 独立小窗的标题栏：强调色竖条 + 标题 +（可选）右侧小字 + 最小化按钮
- `OvTone` 枚举 — 计数器：单行胶囊（整条可拖动）
- `ov_counter` 函数
- `ov_card_begin` 函数 — 信息卡：外框 + 小标题栏（标题、右侧小字、最小化）
- `ov_list_begin` 函数 — 列表面板：外框 + 大标题栏（标题、张数胶囊、最小化）+ 底边调高手柄
- `ov_paint_slots` 函数 — 炸槽计数：双方本局因卡牌效果失去过的指挥点槽（与回合数无关，额外获得的槽不抵消）
- `ov_paint_atk` 函数 — 场攻：“友方场攻：X” / “敌方场攻：X”（够斩杀敌方总部时标红）
- `ov_paint_fat` 函数 — 疲劳：“友方下一次疲劳伤害：X” / “敌方……”（该方牌库已空时强调）
- `ov_paint_hand` 函数
- `ov_paint_side` 函数

**`// ---- 卡牌详情窗：描述 + 数值；来源卡列出衍生 / 开发的可能卡牌（点开可继续看，“‹”返回上一张）。`**

- `ov_paint_detail` 函数 — 天气牌（wx）列出该系三种可能
- `ov_detail_measure` 函数 — 打开 / 切换详情后重新量内容高度（与数据无关，只在详情栈变化时量）

**`// ---- 起义窗：本局双方被消灭的波兰单位数（= 现在打出起义的伤害）`**

- `ov_paint_uprising` 函数

**`// ---- 七十三联队窗（s：0 我方 1 对方）：窗口内被消灭的友方单位及其亡计。每条亡计标出来源：卡面自带，或由哪张牌授予。`**

- `ov_paint_d73` 函数 — measure = true 时只量内容高度，写 g_ov_d73_content[s]
- `ov_d73_measure` 函数 — 采集后重新量两个七十三联队窗的内容高度（布局按它定窗高）

**`// ---- 上一个阵亡窗（s：0 我方 1 对方）：上一个被消灭的友方单位；上一个陆军不是同一个时另起一行`**

- `ov_last_rows` 函数
- `ov_last_h` 函数
- `ov_paint_last` 函数

**`// ---- 隐蔽窗（B-061）：对方场上隐蔽中的单位（背面朝上，不显示卡名），每个一行：所在阵线第几个、已隐蔽几个回合`**

- `ov_covert_rows` 函数
- `ov_covert_h` 函数
- `ov_paint_covert` 函数

**`// ---- 对手卡组窗（B-089）：赛前导入的对手卡组里，本局还没用过的牌，每个一行（费用、卡名、张数）；`**

- `ov_oppdeck_right` 函数 — 全部用过时只剩一行说明
- `ov_oppdeck_rows` 函数
- `ov_oppdeck_h` 函数
- `ov_paint_oppdeck` 函数

**`// ---- 乌拉尔类卡牌窗：我方场上每个单位被指向时会随机变成的单位（候选点开看详情）。`**

- `ov_paint_upgrade` 函数 — measure = true 时只量内容高度，写 g_ov_upg_content
- `ov_upgrade_measure` 函数

**`// ---- 坟场窗（s：0 我方 1 对方）：生效中的持续效果 + 打出 / 阵亡 / 弃置 / 移出对局，段内按费用从低到高；`**

- `ov_grave_h` 函数 — 列表可滚动，拖底边调高（同牌库窗，高度存 fh）
- `ov_paint_grave` 函数

**`// ---- 反制提示窗：对方剩余指挥点够触发的、手里可能有的反制（counter_info）`**

- `ov_counter_right` 函数
- `ov_counter_h` 函数
- `ov_paint_counter` 函数

**`// ---- 竞技场选牌提示：每张候选卡上方一个标签，每行“方案名：分数”（该方案本轮最高分强调；各方案都最高的那张卡标签描边强调）。`**

- `g_ov_draft_lbl` 全局 — 卡牌本身的信息（卡名、张数）游戏里都看得到，这里只给评分
- `g_ov_draft_def` 全局 — 选牌提示窗的默认左上角（屏幕坐标）：拖动后记下相对它的偏移
- `ov_draft_label_h` 函数
- `ov_paint_draft` 函数

**`// ---- 布局：根据游戏客户区 G（屏幕坐标）与内容，算出各窗的屏幕矩形`**

- `OvLayout` 结构体
- `ov_layout` 函数

**`// ---- 每窗的离屏画布与上屏`**

- `ov_paint_tuck` 函数 — 贴边收起后的细条：面板底色 + 中间一段强调色竖条（没有按钮 / 拖动区，鼠标移上来即弹出）
- `ov_win_sig` 函数 — 单窗内容签名（FNV-1a 64 位）：每个悬浮窗只对自身渲染用到的数据做哈希，内容未变时跳过重绘与 UpdateLayeredWindow
- `ov_paint` 函数
- `ov_restack` 函数 — 各悬浮窗按固定次序叠放（id 大的在上，详情窗最上）：最上面那个重新置顶，其余依次插在上一个之下
- `ov_present` 函数
- `ov_hide` 函数
- `overlay_hide` 函数

**`// ---- 持久化（live/overlay.ini）`**

- `ov_ini` 函数
- 全局：`OV_KEY`
- `ov_save` 函数
- `ov_load` 函数

**`// ---- 跟随游戏窗口`**

- `g_game` 全局 — 缓存的游戏主窗口
- `g_demo` 全局 — demo：没有游戏窗口，悬浮窗铺在主窗口所在显示器上
- 全局：`HOTKEY_OVERLAY`
- `find_game_window` 函数 — 进程 pid 的主窗口：可见、无 owner、客户区最大的顶层窗口
- `ov_target` 函数 — 悬浮窗要贴合的区域（屏幕坐标）
- `g_ov_cur_fake` 全局 — overlay-test：用 g_ov_cur 代替真实鼠标位置
- 全局：`g_ov_cur`
- `ov_dock_update` 函数
- `ov_dock_snap` 函数 — 拖动松手：离左 / 右边缘 DOCK_SNAP 以内 = 贴到那一侧（先展开，鼠标离开后收起）
- `overlay_tick` 函数 — 定时调用：redraw=true 时重新采集内容并重画

**`// ---- 交互：拖动移动 / 拖底边调高 / 滚动 / 双击复位`**

- `ov_id_of` 函数
- `ov_drag_to` 函数 — 拖动中：由窗口新的左上角（屏幕坐标）反推比例位置
- `ov_resize_to` 函数 — 调高中：新高度（设备像素）→ 高度比例
- `ov_click_apply` 函数 — 单击（设计坐标，窗口内）：详情窗的按钮 / 候选卡
- `ov_click` 函数
- `ov_reset` 函数

## app_cpp/src/page_overlay.hpp

**`// ---- 主窗口“悬浮窗”页`**

- `draw_switch` 函数 — 开关：开 = 强调色底、圆钮在右
- `OvCat` 结构体 — 悬浮窗页左侧的分类栏：每类列出哪些窗（每个窗恰好属于一类，--filter-selftest 检查）
- 全局：`kOvCats` `OV_CAT_COUNT`
- `g_ov_cat` 全局 — 悬浮窗页当前选中的分类
- `draw_overlay_page` 函数
- `overlay_page_button` 函数 — 悬浮窗页的按钮：开关 / 最小化 / 复位（主窗口 UI 线程）
- `overlay_proc` 函数
- `overlay_create` 函数
- `overlay_destroy` 函数
- `overlay_toggle` 函数

## app_cpp/src/page_arena.hpp

**`// ---- 主窗口“竞技场”页（B-030）：左侧竞技场卡池列表（搜索 / 国家 / 稀有度 / 是否已评分），右上编辑选中卡的评分区间，`**

- `ArField` 枚举 — 右下评分文件（导入 / 导出）
- `ArNameOp` 枚举 — 方案名输入（新建 / 复制 / 改名）：输入框内容另存在 g_ar_name_buf，点“确定”前确认输入框不会丢掉它
- 全局：`g_ar_name_op` `g_ar_name_buf`
- `ArEdit` 结构体
- 全局：`g_ar_edit`
- `g_ar_sel` 全局 — 选中的卡（内部名）
- `g_ar_nation` 全局 — 筛选：0 = 全部
- `g_ar_rated` 全局 — 筛选：0 全部 1 已评分 2 未评分
- 全局：`g_ar_search`
- `g_ar_list` 全局 — 当前筛选结果（每帧重建），上一张 / 下一张用
- `g_ar_reveal` 全局 — 下一帧把选中行滚进可视区（键盘切换卡牌后）
- `ArCard` 结构体
- `ar_cards` 函数 — 卡池按 国家 → 费用 → 卡名 排序（key：小写的卡名 + 内部名，搜索用）
- `ar_card` 函数
- `ar_nations_text` 函数
- `ar_summary` 函数 — 列表行右侧的评分摘要：“1: 8.5 · 2-3: 5”
- `ar_field_btn` 函数
- `ar_clip_last_button` 函数 — 在 view 里画的按钮：命中区裁到 view（滚出可视区的部分不可点）
- `ar_field` 函数
- `ar_chip` 函数 — 筛选胶囊
- `draw_arena_page` 函数

**`// ---- 左：卡池列表`**

**`// ---- 右上：选中卡的评分区间`**

**`// ---- 右下：评分方案（切换 / 新建 / 复制 / 改名 / 删除 / 导入 / 导出）`**

**`// ---- 竞技场页的编辑 / 按钮（主窗口 UI 线程）`**

- `ar_ranges` 函数
- `ar_value_text` 函数
- `ar_readonly_msg` 函数
- `ar_begin` 函数
- `ar_commit` 函数 — 确认正在编辑的输入框
- `ar_select` 函数
- `ar_name_begin` 函数 — 方案名输入：开始（op = 新建 / 复制 / 改名，name = 预填的名字）/ 确定 / 取消
- `ar_name_cancel` 函数
- `ar_name_apply` 函数
- `ar_switch_set` 函数 — 切换方案（胶囊 / 更多菜单）
- `ar_step` 函数
- `ar_file_dialog` 函数
- `arena_char` 函数 — 输入：可打印字符进输入框（数字框只收数字 / 小数点 / 负号，全角转半角）
- `arena_key` 函数 — 按键：Enter / Tab / Esc 作用于输入框
- `arena_page_button` 函数 — 按钮

**`// ---- 主窗口命中测试（wndproc 用）`**

- `button_at` 函数
- `logical` 函数

## app_cpp/src/page_history.hpp

**`// ---- 对局记录页（B-039）`**

- `HistCard` 结构体 — live\matches\*.jsonl（MatchRecorder 写的对局记录）→ 列表（胜负 / 开局时间 / 时长 / 回合 / …
- `HistKind` 枚举
- `HistEvent` 结构体
- `HistMatch` 结构体
- `hist_nation` 函数
- `hist_factions` 函数
- `hist_time` 函数 — "2026-11-15T13:36:46" → "11-15 13:36"
- `hist_duration` 函数
- `hist_side_text` 函数
- `hist_round` 函数 — 记录里的 turn 是游戏的回合计数（双方各行动一次各算一个）
- `kHistModes` 全局 — 对局模式（B-058）：筛选按钮的顺序与名字
- 全局：`HIST_MODE_N`
- `HIST_MODE_TOUR` 全局 — 筛选“锦标赛”（全部赛事）：g_hist_mode 取这个值
- `HistPeriod` 枚举 — 时间筛选（B-097）：对局记录页与统计页各自一份，可与模式筛选叠加
- 全局：`kHistPeriodZh`
- `hist_period_from` 函数 — 时间段的起始日期 "YYYY-MM-DD"（今天为 d）
- `hist_period_now` 函数 — 按当前本地日期的起始日期（每秒最多重算一次，跨过零点后自动换天）
- `hist_in_period` 函数
- `hist_is_tour` 函数 — 锦标赛一族（B-078）：各赛事 tour_* 与认不出赛事的 tournament，界面上都作为“锦标赛”的子项
- `hist_mode_zh` 函数
- `hist_tour_sub_zh` 函数 — 锦标赛子项的名字：认不出赛事的叫“其他赛事”
- `hist_mode_full` 函数 — 带上所属大类的模式名：钢铁赛 → “锦标赛 · 钢铁赛”
- `hist_mode_label` 函数 — 列表 / 概要里的模式文字：竞技场带上本轮第几局与结算后的战绩
- `hist_parse` 函数 — 一局记录（jsonl 全文）→ HistMatch
- `hist_rank_text` 函数 — 可读战报（B-038）：一局记录 → 纯文本（概要、双方卡组、按回合的每条记录），复盘 / 分享用
- `hist_report` 函数
- `hist_write_report` 函数 — 战报写成 UTF-8（带 BOM，记事本直接认）文本文件
- `g_hist` 全局 — 新的在前
- `g_hist_sel` 全局 — 选中的对局（文件名）
- `g_hist_scan_on` 全局 — false：演示 / 自检数据，不扫描目录
- `g_hist_mode` 全局 — 模式筛选（B-058）：-1 全部，否则 kHistModes 下标
- `g_hist_period` 全局 — 时间筛选（B-097）：HistPeriod
- `hist_shown` 函数
- `hist_fix_sel` 函数 — 选中的对局不在筛选结果里时，改选筛选结果的第一局
- 全局：`g_hist_scanned` `g_hist_ver`
- `hist_dir` 函数
- `hist_scan` 函数 — 扫描对局记录目录：文件大小 / 修改时间没变的沿用上次的解析结果（正在进行的一局每次都会重读）
- `hist_selected` 函数
- `hist_deck_name` 函数 — 我方套牌名（B-078）：记录里有就用
- `hist_badge` 函数 — 胜负徽章（列表行左侧 / 概要）
- `deck_code` 函数 — 卡组代码（与游戏内“复制卡组”相同）：%%{主国}{盟国}|{1 张};{2 张};{3 张};{4 张}，每张卡写 2 字符 impor…
- `copy_to_clipboard` 函数
- `g_hist_copy_btn` 全局 — 刚点过的复制按钮：按钮上显示结果 2 秒
- 全局：`g_hist_copy_ok` `g_hist_copy_at`
- `hist_deck_col` 函数 — 卡组一列（标题 + 每张一行：费用 / 卡图 / 卡名 / 张数），点击看详情
- `draw_history_page` 函数

**`// ---- 左：对局列表`**

**`// ---- 右上：概要 + 双方卡组`**

**`// ---- 右下：详细记录（按回合）`**

- `history_page_button` 函数

## app_cpp/src/page_draft.hpp

**`// ---- 主窗口“选牌记录”页（B-077）`**

- `g_drafts` 全局 — 新的在前
- `g_draft_sel` 全局 — 选中的记录（文件名）
- `g_draft_round` 全局 — 正在看第几轮（picks 下标）
- `g_draft_scan_on` 全局 — false：演示 / 自检数据，不扫描目录
- 全局：`g_draft_scanned`
- `g_draft_msg_btn` 全局 — 刚点过的按钮：按钮上显示结果 2 秒
- 全局：`g_draft_msg_ok` `g_draft_msg_at`
- `draft_dir` 函数
- `draft_scan` 函数
- `draft_selected` 函数
- `draft_nations` 函数 — 构筑的国家：主国 = 总部的国家
- `draft_deck_upto` 函数 — 选到第 upto 轮（含）为止的卡组（不含总部），按费用排序
- `draft_deck_code` 函数
- `draft_option_rating` 函数 — 某一轮候选的分数（当前评分方案）：第 n 张 = 这一轮之前已有的张数 + 1
- `draft_status` 函数
- `draft_title` 函数
- `draft_file_dialog` 函数
- `draft_import` 函数 — 导入：校验是选牌记录（有 draft_header 和至少一张牌），复制进记录目录（重名加序号），返回新文件名
- `draft_option_tile` 函数 — 一张候选卡（逐轮回看用）：卡图 + 卡名 + ×N + 分数
- `demo_draft_lines` 函数 — 演示 / 自检：用竞技场卡池合成一轮选牌（苏联总部 + 美国盟国），逐帧喂给 DraftRecorder，返回它写出的记录行
- `demo_draft_run` 函数
- `draw_draft_page` 函数

**`// ---- 左：选牌记录列表`**

**`// ---- 右上：逐轮回看`**

**`// ---- 右下：卡组（选到这一轮为止）+ 全部轮次`**

- `draft_page_button` 函数

## app_cpp/src/page_oppdeck.hpp

**`// ---- 主窗口“对手卡组”页（B-089）`**

- `g_od_sel` 全局 — 选中的卡组 id
- `g_od_var` 全局 — 当前查看的变种下标（0 起）
- `g_od_edit` 全局 — 正在输入的框：0 无 / BTN_OD_NAME / BTN_OD_CODE
- `g_od_code` 全局 — 两个输入框的内容（点进框时带进 ArEdit 风格的编辑状态）
- `g_od_err` 全局 — 添加失败的原因（成功后清空）
- `g_od_msg_btn` 全局 — 刚点过的按钮：按钮上显示结果 2 秒
- 全局：`g_od_msg_ok` `g_od_msg_at`
- `g_od_del_at` 全局 — 第一次点“删除卡组”的时刻（3 秒内再点才删）
- `g_od_vdel_at` 全局 — 第一次点“删变种”的时刻（3 秒内再点才删）
- `oppdeck_default_name` 函数
- `oppdeck_title` 函数
- `oppdeck_variant_label` 函数
- `oppdeck_cards` 函数 — 按费用、卡名
- `oppdeck_find` 函数
- `oppdeck_page_open` 函数 — 进入这一页：读卡组文件（演示 / 自检只标记为已读）
- `oppdeck_end_edit` 函数
- `oppdeck_char` 函数 — 输入：可打印字符进输入框，Ctrl+V 粘贴（只取第一行）
- `oppdeck_add_from_fields` 函数 — 添加新卡组
- `oppdeck_add_variant_from_fields` 函数 — 添加为当前选中卡组的新变种
- `oppdeck_page_button` 函数 — 按钮
- `oppdeck_key` 函数 — 按键：Enter = 添加并加入备选，Esc = 放弃输入
- `od_field` 函数 — 输入框
- `draw_oppdeck_page` 函数

**`// ---- 左：卡组列表`**

**`// ---- 右上：添加`**

**`// ---- 右下：选中的卡组`**

## app_cpp/src/page_stats.hpp

**`// ---- 主窗口“统计”页（B-069）`**

- `StatRow` 结构体 — 左上：各模式胜率（点一行 = 下面两块只统计这个模式）
  - `StatRow::rate` 成员函数
- `g_st_mode` 全局 — 模式筛选：-1 全部，否则 g_st_modes 下标
- `g_st_period` 全局 — 时间筛选（B-097）：HistPeriod，三块对局统计都按它，和模式筛选叠加
- `g_st_modes` 全局 — 上一帧列出的模式（按钮序号 → 模式键
- `g_st_pairs` 全局 — 对阵：false 按主国家，true 按国家组合（主国 + 盟国）
- `g_st_board` 全局 — 排行榜页签：g_st_tabs 下标
- `g_st_tabs` 全局 — 上一帧列出的页签（排行榜种类，最后一个是 "me" 我的排名）
- `st_in_period` 函数
- `st_in_mode` 函数
- `st_mode_title` 函数 — 筛选范围的名字：锦标赛的子项带上“锦标赛 · ”
- `st_add` 函数
- `stats_by_mode` 函数 — 各模式：第一行是全部
- `stats_by_deck` 函数 — 套牌：记下或认出了套牌（hist_deck_name）的按套牌编号分组（改过卡组也算同一套），否则按卡组代码（没有代码时按国家 + 总部）
- `stats_matchups` 函数 — 对阵：我方 vs 对方（主国家，或主国 + 盟国）
- `BoardSnap` 结构体 — 排行榜记录（live\leaderboards\<kind>.jsonl）：每种按时间先后的快照
- `BoardFile` 结构体
- 全局：`g_boards` `g_boards_scanned`
- `g_boards_scan_on` 全局 — false：演示 / 自检数据，不扫描目录
- `board_dir` 函数
- `board_snapshots` 函数
- `board_scan` 函数
- `board_kind_zh` 函数
- `board_score_zh` 函数
- `board_trend` 函数 — 名次变化：与上一份内容不同的快照比
- `rank_history` 函数 — 我的结算段位变化（对局记录里的 rank_result），新的在前
- `st_rate_bar` 函数 — 胜率条（行右侧）：底色 + 胜率部分
- `st_rate_text` 函数
- `st_row` 函数 — 一行统计：[卡图] 标题 / 小字
- `stats_cache_key` 函数 — 统计页汇总缓存键：只依赖对局扫描版本号、卡组本版本号与列表摘要，不依赖 vector 地址（hist_scan 未变化时不失效）
- `draw_stats_page` 函数

**`// ---- 左上：各模式`**

**`// ---- 左下：套牌`**

**`// ---- 右上：对阵`**

**`// ---- 右下：排行榜与我的排名`**

- `stats_page_button` 函数

## app_cpp/src/wndproc.hpp

**`// ---- wndproc`**

- `wndproc` 函数

## app_cpp/src/selftest.hpp

**`// ---- filter selftest`**

- `run_filter_selftest` 函数 — 合成快照逐帧推进，用 check(bool, "描述") 累计失败数

**`// ---- 牌库顶方向识别 ----`**

**`// ---- 局内计数：对方盟国（打出第一张盟国牌前不公开）/ 场上可打总部的攻击力 ----`**

**`// ---- 局内计数：起义（被消灭的波兰单位）/ 步兵第七十三联队（窗口内被消灭的友方单位的亡计，含授予）----`**

**`// ---- 授予亡计的目标：战斗日志的 customability 条目（对方出牌没有 CurrentTarget）/ 接入前的授予 ----`**

**`// ---- 上一个阵亡 / 乌拉尔工厂 · 红色旗帜 ----`**

**`// ---- 隐蔽（B-061）：对方场上隐蔽中的单位背面朝上——卡名 / 身材不进视图与对局记录，隐蔽窗只给位置与回合数；揭示后可见 ----`**

**`// ---- 坟场：类别（打出 / 阵亡 / 弃置 / 移出）、按费用排序、合并计数、来源、持续效果；对方不认得的牌不列出 ----`**

**`// ---- MatchTracker：复制 / 来源 / 去向 / 换局 ----`**

**`// ---- 换局复用 GameState 地址（match_key 不变）：上局的置顶记录不得按 id 套到新一局的牌上 ----`**

**`// ---- 流星：牌库里的复制按身材显示；对方未知的牌不带出身材 ----`**

**`// ---- 流星：刚生成的复制只在 DeckCardIDs 里 / 先出现在牌库区 / 卡名晚一帧 ----`**

**`// ---- 战斗日志：局内生成的牌 → 生成它的牌 ----`**

**`// ---- 对方牌库情报：巨人计算机 / 直布罗陀巨岩看到的对方卡组 ----`**

**`// ---- 多段开发：分段候选（贝克街分队：先特种单位，再英国指令）----`**

**`// ---- 效果置顶（DeckWatch）----`**

**`// ---- 起手换牌：初始手牌回到牌库（中段 / 顶端）不算洗入、不算置顶 ----`**

**`// ---- 对方衍生牌归因 ----`**

**`// ---- 生成者字段：精确归因，优先于时间窗口 ----`**

**`// ---- 转换：新牌归执行转换的卡，被转换的原卡不是来源 ----`**

**`// ---- 我方牌库：从低费到高费；被效果改过的费用（信使队开发的牌为 0）按实例费用显示、单独计数 ----`**

**`// ---- 我方牌库里的衍生牌：显示来源；与同名的开局套牌分行 ----`**

**`// ---- 出牌顺序 × id 序号对齐 ----`**

**`// ---- spawnCardChosen 时机：同帧两张来源卡，按“刚完成开发 / 选择”的那张归因 ----`**

**`// ---- 天气：系别公开、卡名隐藏；下回合入手仍归因到预报来源 ----`**

**`// ---- 中途接入：id 规则下来源仍精确 ----`**

**`// ---- 卡牌数据：拼写容错 / 垃圾卡名 / 同 stem 串号 ----`**

**`// ---- 对局记录（MatchRecorder）：事件与信息隔离 ----`**

**`// ---- 对局模式：主菜单没建时用对局关卡参数；开局没读到、之后读到时补一条 mode 事件 ----`**

**`// ---- 竞技场战绩（B-070）：header 带开局战绩；结算后战绩更新（footer 之后、离开对局也算）补一行 arena_result ----`**

**`// ---- 淘汰赛（钢铁赛，B-072）：match_type knockout_8 → 锦标赛；header 带开局进度，结算后进度变化补 knockout_result ----`**

**`// ---- 我方套牌名（B-078）：出战选卡组界面的当前套牌，国家与本局我方一致才写进 header（my_deck）；竞技场不写 ----`**

**`// ---- 对局记录页：总部剩余血量只写精确值（伤害条目配对），对不上不写 ----`**

**`// ---- 对局记录：header 的版本 / 模式字段，每回合局面快照（state） ----`**

**`// ---- 对局记录第二阶段：攻击 / 总部伤害 / 攻防 / 胜负 / 国家 / 行动方 ----`**

**`// ---- 费用估算：费用槽增长 / 出牌 / 单位行动 / 对方疑似反制 / 界面值 ----`**

**`// ---- 反击推断：攻击那几帧被跳过，只看到攻击者吃了反击 ----`**

**`// ---- 反击推断的误判防护 / 半写入条目 / 结束方式按精确血量 ----`**

**`// ---- 对局记录：短暂断开不拆分对局 ----`**

**`// ---- 战斗日志 → 对局记录 log 事件：对方被抽到的牌只给 id；被效果消灭的单位记消灭者 ----`**

**`// ---- 战斗日志：弃牌（discard）与打出分开；转换（multipletargets）认执行转换的卡；战争财（target） ----`**

**`// ---- 动作流（B-040）：过滤（卡牌代码 / 对方开发选项 / 对方隐藏牌的卡名不带出）与对局记录（action 事件、攻击去重、序号缺口）----`**

**`// ---- 调度汇总（mulligan 事件）：开局手牌 / 退回 / 换上 / 留下；先手第 1 回合的抽牌（动作流）不算换上的；调度后才接入 = 未知 ----`**

**`// ---- 对局记录页：整理一局记录（胜负 / 时长 / 双方卡组 / 按回合的事件；对方的牌不拿之后公开的卡名回填）----`**

**`// ---- 对局记录页：模式筛选（B-058）/ 开发与预报的选项（B-059）/ 洗入与加入（B-060）/ 出牌先于效果（B-062）/ 隐蔽单位 ----`**

**`// ---- 对局记录页：对方抽到已知的牌只写“抽取 A”，不写是谁放进牌库的 ----`**

**`// ---- 卡组代码：%%主国盟国|1 张;2 张;3 张;4 张（2 字符 import_id 拼接，澳新写 a，不含总部）----`**

**`// ---- 记牌器重启后接着记同一局：崩溃（没有 footer）/ 正常关闭（app_exit footer）都接着写原文件；`**

**`// ---- 重新同步（B-052）：游戏重连后换了对局对象、快速回放重建局面，接着写原文件；回放期间的牌区变化不记 ----`**

**`// ---- 对方完整卡组：只在对局结束（MatchFinished）后进入视图；被转换掉、之后读不到的原卡也算 ----`**

**`// ---- 中途接入：按整局战斗日志回放接入前的弃牌 / 改费（选中、整片手牌和卡组）/ 转换 ----`**

**`// ---- 对方手牌受到的改费：手牌条“手牌中有 X 张牌受到 A 影响”；离开手牌去掉；有筛选条件 / 随机的只给上限 ----`**

**`// ---- 对方明牌的卡面数值（B-095）：明牌带出当前花费与卡面攻防；费用按改费记录修正；未明牌的不带 ----`**

**`// ---- 反制提示：我方回合、对方国家卡池里剩余指挥点够触发的反制；卡组减费扩大范围；对方手牌真名不影响结果 ----`**

**`// ---- 反制排除：我方回合内的操作（部署 / 指令）时对方费用够却没触发 → 排除；触发了 → 这次不用，触发的那张排除；换回合清空 ----`**

**`// ---- 我方手牌 / 牌库的改费：前线与家乡 / 标准弹药 / 主动声呐 / 观察团（日志选中）/ 雷暴（只提示）/ 回手重置 ----`**

**`// ---- 生成进对手卡组的牌（解放把 3 张“抵抗”洗入敌方卡组）：来源、卡名可见性、我方的后备推测 ----`**

**`// ---- 出牌顺序对齐：张数取决于对局的来源（武装抵抗洗入张数 = 溢出伤害）不按序号猜 ----`**

**`// ---- 不在对局 / 枚举 ----`**

**`// ---- 竞技场评分：评分文件的解析 / 导出、稀有度张数上限（不读写磁盘）----`**

**`// ---- 竞技场选牌提示：候选按“再选它是第几张”取评分，最高分强调；不在对局时视图保留选牌信息 ----`**

**`// ---- 竞技场选牌记录（B-077）：每选一张写一行（上一帧的候选 + 选了第几张），选满写最终构筑；读数短暂不全不另起一轮 ----`**

**`// ---- 对手卡组（B-089）：卡组代码解析、还没用过的牌、对局结束后清除当前对手（不读写磁盘）----`**

**`// ---- B-090：多套备选、变种筛选与信息隔离 ----`**

**`// ---- 排行榜（B-076）：视图保留（公开信息）；内容变化才写一行；记录行可读回 ----`**

**`// ---- 结算段位（B-076）：footer 之后 EndDetails 变成新值时补一行 rank_result；记录页 / 战报读出 ----`**

**`// ---- 战报（B-038）：概要 / 双方卡组 / 按回合的记录，信息与记录页相同 ----`**

**`// ---- 统计页（B-069）：各模式 / 套牌 / 对阵的汇总；胜率只算分出胜负的局 ----`**

**`// ---- 悬浮窗设置页：每个悬浮窗恰好属于一个分类 ----`**

**`// ---- 变体去后缀（strip_variant，B-093） ----`**

**`// ---- 快照输出（B-091）：中文路径、JSON 转义、内容未变不重复写盘 ----`**

**`// ---- 悬浮窗内容签名（B-093）：按窗精准检测变化 ----`**

**`// ---- 明牌与牌库数值可靠性审查修复（B-095） ----`**

## app_cpp/src/cli.hpp

**`// ---- command line`**

- `run_cli_console` 函数 — run_cli_console：不需要 GDI+ 与数据目录的分支（自检、--diag-*、--attach-test、--dump-* …
- `run_cli_gdi` 函数

## app_cpp/main.cpp

- 全局：`WINDOW_TITLE`
- `POLL_MS` 全局 — 原版 refresh_interval_ms
- `READ_FAIL_GRACE` 全局 — 已连接时一帧读取出错（游戏回收对象时偶发）：进程还在就保留连接与上一帧，连续这么多帧（约 5 秒）才断开重连
- `UNSTABLE_SHOW` 全局 — 连续这么多帧读数不稳定才提示（8 × 250ms = 2 秒）
- 全局：`WAITING`
- `init_data_dirs` 函数 — 内置评分方案目录（assets\arena_ratings）与快照输出目录（live）：独立部署（exe 旁有 assets）用 exe …
- `wmain` 函数

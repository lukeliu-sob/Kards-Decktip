# 维护手册：读取层的关键事实

记牌器读取 KARDS（UE5）客户端内存时依赖的事实，都已经写在 `app_cpp/reader.hpp` 里。
这里集中记录，供游戏更新或读数异常时排查。

## 1. 客户端门禁（`kProfiles`，reader.hpp）

每个受支持的客户端构建一条配置：

| 字段 | 含义 |
| --- | --- |
| `id` | `official` / `steam` |
| `sha256` | 游戏 EXE **磁盘文件**的 SHA-256（`MODULEENTRY32W.szExePath` 指向的文件，不是进程内映射映像；两者因节对齐不同而不相等） |
| PE TimeDateStamp、SizeOfImage | 远程映像身份校验 |
| 脚本解释器 / ProcessEvent RVA | 原版用，记牌器只读不调用 |
| GObjects RVA、FNamePool RVA | **记牌器真正依赖的两个基址** |

当前配置：

```
steam(1.62) 9373c561e6840c522e3135f2ec8235a6f71e72e69942e3e505de4e9d433b4391
            SizeOfImage 0x09CF4000  GObjects 0x09228EE0  FNamePool 0x091453C0
official    b6f4b6af2af3f9a596182df82abc4e87a2cb51abaff417f558d68e7bbb201305
steam(旧)   eecda7efaba911a62c56aac0a5f1084513798ace726a6296664caf72abf82fe1
旧版共用    SizeOfImage 0x09CC1000  GObjects 0x091F91E0  FNamePool 0x091156C0
```

### 游戏更新后：特征码自动定位

哈希不在 `kProfiles` 里时，读取层不再直接拒绝，而是走 `locate_by_signature()`：

1. 扫描游戏进程镜像的可执行节，匹配引擎代码里引用这两个全局对象的 RIP 相对指令
   （`kSigGObjects` / `kSigNamePool`），按目标地址投票。
2. 按票数从高到低逐个候选做活进程校验：`FName[0] == "None"`、对象数组 sanity。
   之后正常流程还要求反射找到核心类、定位到 `BP_Logic_C`，任何一步失败都不会读数。
3. 成功后客户端显示为 `steam（新版本·自动定位）`（或 official），结果按 EXE 哈希缓存在进程内。
4. 全部候选都失败时才显示“未知客户端构建 — 已停止连接”。

特征码（UE5 引擎通用代码形态，当前 steam 构建实测：GObjects 834 票、FNamePool 24 票，全部指向正确地址，
除 1 票离群值外无误命中）：

```
GObjects   48 8B 05 ?? ?? ?? ?? 48 8B 0C C8      mov rax,[GObjects.Objects]; mov rcx,[rax+rcx*8]
           48 8B 05 ?? ?? ?? ?? 48 8B 14 C8
FNamePool  48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B C0 C6 05 ?? ?? ?? ?? 01   构造 + bNamePoolInitialized=1
           4C 8D 05 ?? ?? ?? ?? EB ?? 48 8D 0D ?? ?? ?? ?? E8
           48 8D 05 ?? ?? ?? ?? EB ?? 48 8D 0D ?? ?? ?? ?? E8
```

验证命令：

- `--diag-scan <游戏exe路径>`：离线扫描磁盘上的 EXE，打印候选和票数，并与内置 steam 配置对比。
  游戏更新后可以先跑这个，看票数是否依然集中在单一地址。
- `--diag-scan`（不带路径）：连接运行中的游戏，即使哈希已知也强制走特征码定位，打印结果与内置配置是否一致。

自动定位只解决两个基址。若更新改动了 FField 布局（第 2 节）或类/属性名，反射阶段会失败，
需要人工排查（`--diag-layout` / `--diag-props`）。确认新版本稳定后，可以把新的哈希、
TimeDateStamp、SizeOfImage 与定位结果写成一条新的 `kProfiles` 配置，省去每次启动的扫描（约 0.6s）。

## 2. 引擎的自定义 FField 反射布局

KARDS 的引擎**不是**标准 UE5 FField 偏移（用标准偏移会导致属性遍历全部失败）：

```
UClass/UStruct:  SuperStruct @+0x40   ChildProperties(FField*) @+0x50   PropertiesSize @+0x58
FField:          ClassPrivate(FFieldClass*) @+0x08（类型名 = fname(u32@*ptr)）
                 Next @+0x18   NamePrivate FName @+0x20(index) / +0x24(number)
FProperty:       ElementSize @+0x34   Offset_Internal @+0x44
FBoolProperty:   ByteOffset @+0x71    FieldMask @+0x73
FProperty:       ArrayDim @+0x30   PropertyFlags u64 @+0x38；+0x70 / +0x78 为子类字段（结构体 / 对象类 / 数组元素等）
BaseCardObject:  攻击 / 防御（当前血量）/ 费用及加成加密存放在 0x55C 起（反射里没有），见 SIMULATOR.md 第 1.6 节
UFunction:       Script TArray @+0x60   FunctionFlags @+0xB0   NumParms u8 @+0xB4   ParmsSize u16 @+0xB6   ReturnValueOffset u16 @+0xB8   原生入口 @+0xD8
UObject:         flags 含 0x18000（Unreachable）时拒收
```

属性名区分大小写：`Name` / `CardID` / `Location` 首字母大写，其余小写
（`side` / `locationNumber` / `cardSeen` / `isRevealed`）。

属性偏移运行时反射，下列常量只作兜底（`--diag-layout` 可对比两者）：

```
BaseCardObject:         Name=80 CardID=612 cardSeen=608 Location=629 side=630 locationNumber=632
BP_GameState_Battle_C:  AllCardsInBattle=1336 DeckCardIDs_L=1184 DeckCardIDs_R=1168
                        CurrentTurnNumberInBattle=1668 MatchFinished=1672
BP_Logic_C:             GameStateRef=2640 LocalPlayerSide=1489
```

`isRevealed` 没有兜底常量，只能靠反射。

明牌语义（`--diag-revealed` 核对）：情报揭示的对方手牌明牌置的是 `cardSeen`，`isRevealed` 保持 0；
记牌器对对方手牌按 `isRevealed || cardSeen` 判定明牌（`src/tracker_view.hpp` 的 `opp_hand_shown`）。

隐蔽（Covert）：`BaseCardObject.hasCovert`（BoolProperty，与 `hasGuard` / `hasAlpine` 等同列，`--dump-card-data` 的属性表里有），
仅反射（`Layout.c_covert`，反射不到时 `Snapshot.covert_supported = false`、`ZoneCard.covert = -1`）。卡牌蓝图用 `IsUnrevealedCovertCard`
判定“未揭示的隐蔽单位”；记牌器按 `hasCovert && !isRevealed` 认，本回合攻击过的（攻击会揭示）也算已揭示（`covert_hidden`）。
隐蔽单位在对方画面上背面朝上，所以对方场上隐蔽中的单位在 `make_tracker_view` 里抹掉卡名 / 身材。
**待实测**：揭示后游戏是清 `hasCovert` 还是置 `isRevealed`（两种都按“已揭示”处理）；移至前线是否也会揭示（移动前线的单位若仍被判为隐蔽，
在这里补条件）；“处于隐蔽的回合数”游戏是否另存计数（目前按部署后已结束的对方回合数推算）。

### 对局状态 / 战斗字段（对局记录用，仅反射，无兜底常量）

2026-11-11 用 `--diag-battle 1800` 观察两局真实对局确认的语义（偏移为当时的反射值）：

```
BP_Logic_C:   winnerSide(Enum)=1280        MatchFinished 置位的同一帧写入胜方（ESideEnum）；回菜单清零
              PreGameState(Byte)=1488      1 菜单 · 2 开场 · 3 调度 · 4 对战
              activeSide / mySide / enemySide 也存在；kreditsValidate_* 在菜单里是无意义值，不用
BP_GameState_Battle_C:
              IsLocalClientTurn(Bool)=1664 与回合号同帧翻转，作为 turn 事件的 active
              startingSide(Enum)=1640      先手方；第 1 回合属于先手方（调度也在第 1 回合内）
              Left/RightMainFaction=1643/1644, Left/RightAllyFaction=1641/1642（EFactionEnum）
              HQ_DamagedThisTurn_Left/Right=1200/1204   本回合该方总部累计受伤，回合开始清零
              DestroyedCardsIDs_Left/Right=1128/1144    TArray<int32>，按归属方的被摧毁卡牌 id
BaseCardObject:
              maxAttack=676 maxDefense=680  卡面攻防上限，随增益 / 减益变化
              attack=108 defense=116        基础值：单位或总部受伤都不变（总部卡 defense 恒为 20）
              attackCountThisTurn=644       攻击时 +1，回合开始清零 → 攻击事件
              CurrentTarget(Object)=688     我方瞄准时反复设置 / 清空，攻击那一帧指向目标；对方攻击时始终为空
```

费用（2026-11-11 `--diag-find-prop kredit` 找到、待对局实测）：
`BP_Widget_Battle_HUD_C.myLastKreditVisuals / enemyLastKreditVisuals`（界面显示的双方费用，读取层随 Logic 扫描找实例）；
`W_BattleKredit_C.KreditsValue / maxKreditsValue`（每方一个控件）；原生结构体 `MatchState.kredits_left/right、
max_kredits_left/right`（只见于结构体定义，未找到持有它的对象）。`BaseCardObject.kredits` 是手牌里的当前费用，
进场后实测为 0，所以出牌费用要取上一帧手牌里的值。`GS.OperationKreditsSpentThisTurn` 是行动方本回合单位行动费用。
**卡牌效果改过的费用**：`BP_CardFunctions_C.ChangeKreditCost` 一方面用原生的
`setAndEncryptKredit` / `setAndEncryptKreditBuff` 写入加密字段（`kredits` 只保留创建/重置或打捞压到 3 时的基础值），另一方面实时把改动同步进明文反射映射
`BaseCardObject.buffsFromCards`（`TMap<int32, CardBuffData>`，内层 `BuffMap` 为 `TMap<FString, int32>`，键为 `kredit_SetValue` / `kredit_permBuff` / `kredit_tempBuffGive`）。
读取层（`Reader::read_eff_cost`）仅对我方牌及对方已揭示明牌（`isRevealed || cardSeen`）由 `kredits + buffsFromCards` 还原与 `getTotalKreditCost()` 一致的精确花费 `eff_cost`（`num == 0` 时直接复用卡对象缓冲，零额外系统调用；未揭示的对方牌不读取 `buffsFromCards`）。
当未反射到 `buffsFromCards`（或推算对方未知手牌反制的费用区间）时，回退使用规则修正：`MatchTracker::my_cost_fix` / `MatchTracker::opp_cost_fix`，规则见下。

**改费规则**（`kCostRules` / `kCostSrcRules`，`MatchTracker::track_costs`）。`ChangeKreditCost(牌, CardID, 数值, 模式, …)` 的模式：
0 = 临时增益（`ApplyTheBuff`）、4 = 清除增益（`RemoveTheBuff`）、1 = 加减基础花费、2 = 设为数值。只建模 1 / 2 作用于手牌 / 卡组的：
2026-11-13 扫描 `card_data.json` 全部调用，逐张对照卡面文字，分为
打出时（标准弹药、前线与家乡、国民服役、你的勇气、空中侦察、丰桥联队、对方的主动声呐）、亡计（骑兵第四十联队、摩托化步兵第 175 团）、
在场光环（第 27 燧发枪兵团：德国单位入手）、选中 1 张（观察团、瓦拉孟加号、第 4 空降猎兵团、戈登高地人团、扩大优势：被选中的牌取
战斗日志里这张牌的 choosecard 条目）、亡计抽出（T-34-76D：drawcard 条目）、打中总部（对方的兰开斯特 B.III：attack / damage 条目）、
按衍生来源（信使队 / 7075 铝 / 皇国二号兵器为 0，异乡之翼 -1，供应链为 1，航母战 / 先发制人 +1）。随机命中的（雷暴、ORP 鹰号）
只在牌库窗提示“不知道是哪张”。回到手牌 / 牌库时（从场上 / 弃牌区）卡牌重置，记录清除；打出到场上后这类改动不影响乌拉尔类结算。
协力牌按 `ability.bond` 标签（卡面文字里没有关键词），名单写在 `kBondCards`。接入前的改费（读不到改后的花费，只能还原）：指定了牌的（选中 1 张、亡计抽出）按战斗日志回放；打出 / 亡计作用于整片牌的，开局套牌（id < 1000）里现在还在手牌 / 牌库的当时一定也在手牌或牌库，所以“手牌和卡组”都改的（标准弹药、第 175 团）精确、只改卡组的对牌库里的精确；局内生成的牌：来源也是生成的（标准弹药只能由苏联军事研发开发得到）时，id 比来源小的生成牌当时已存在，同样精确；只改手牌的、手里可能是之后才抽的、比来源晚生成的牌只提示（`cost_notes`）。坟场窗“生效中”同时列出这类全局改费指令（`cost_aura_text`），注明还有几张受影响；受影响的牌都离开手牌 / 牌库后不再列（对方牌库数不清，一直列）。只改我方手牌的不提示（游戏里手牌显示改后花费，`cmod` 只给对局记录用）。作用于对方手牌的（我方主动声呐 / 兰开斯特 / 雷暴 / 鹰号，对方自己的空中侦察 / 丰桥联队……）由 `track_opp_hand_costs` 记下当时在对方手里的 id，在手牌条底部提示“手牌中有 X 张牌受到 A 影响”。日志里之后上过场（攻击 / 移动 / 行动 / 受伤）的牌已重置，不补（drawcard 不能当重置依据：效果从牌库抽牌也记 drawcard）。打中总部（兰开斯特）不补。
不建模的：模式 0 的临时减费（光环、本回合内），以及卡牌按局面改自己花费的效果。
`find_class` 现在也认 `WidgetBlueprintGeneratedClass`（控件类只在进入对局后加载）。

费用实测（两局）：`myLastKreditVisuals` / `enemyLastKreditVisuals` 与界面一致、包含加费效果；回合开始时先是 0，
2~4 秒后才跳到满费（动画），回合结束时归 0。对局记录用规则推算补这段延迟，界面值稳定后校正。

**反制的费用与位置**（2026-11-12 对局记录 `20261112-223540`）：放下反制时不扣费（界面费用不变），
内存里这张牌仍在手牌区（`Hand_*`，对局记录看不到手牌张数变化）；触发时才从剩余指挥点里扣它当前的花费，直接从手牌进弃牌区（对局记录是 hand → discard）：
第 23 回合对方 HMS 权杖号触发时对方费用 4 → 2；第 27 回合对方只剩 1 费时 2 费的权杖号照样触发、费用不变
（第 26 回合对方打出过戈登高地人团：选中 1 张指令设为 0 费，应是选中了它）；第 37 回合国家消防局触发时 2 → 0。剩余指挥点不够就不触发——反制提示（`counter_info`）据此只列
“当前花费 ≤ 对方剩余指挥点”的。
我方回合内按操作排除（`kCmRules`，按卡面触发文字整理，未逐张实测）的前提：反制只能在对方回合放下；同名反制不能同时放两张；
触发后约 3 秒内进对方弃牌区（权杖号触发到对方费用变化约 2 秒）。待实测：隐蔽单位部署是否触发部署类反制、对方支援阵线满时
加牌类反制是否触发、同一时机多张反制是否都触发（现在都按保守处理：不排除）。对局记录的费用估算（`MatchRecorder::spend_play`、放下反制扣费）还是按“放下时付费”写的，与此不符，未改。

血量：`BaseCardObject.defense` / `maxDefense` 受伤都不变。当前血量在显示层：
`BP_BoardCard_C`（场上每张牌一个，含总部卡；`CardID`、`damage queue`）的伤害队列元素 `damageQueueStruct`
（UserDefinedStruct，字段名带 GUID 后缀，按前缀匹配）：

```
DisplayTime_2(double)@0  Amount_5(int)@8  bPositive_8(bool)@12  NewValue_11(int)@16  damageTime_14(double)@24
type_17(FString)@32  skipSetDefense_19(bool)@48  attackerID_22(int)@52  wasShock_24(bool)@56   结构体大小取 +0x58
```

实测条目在受伤动画时出现、约 5 秒后清空，`NewValue` 是结算后的血量，`attackerID` 是造成伤害的卡牌。
`type` 实测三种：`damage`（受伤）、`gain`（加血 / 防御增益，如指令 +1 防御、总部维修）、`set`（防御被设为某值）；
`bPositive` 在 gain 时也是 0，不可靠。

HUD 实例：内存里可能同时有上一局残留的 `BP_Widget_Battle_HUD_C`（实测一局全程读到 0 就是读到了旧实例），
读取层保留所有实例、每帧都读，取数值最近变化过的那个。

读数稳定性：一局里约 40% 的帧因“两次读数不一致”被跳过（动画期间卡牌对象在变）。攻击计数在回合开始清零，
回合末的攻击可能整段落在不稳定帧里，对局记录用反击伤害（`hp` 的 `by_id`）补推断。
`BP_BoardCard_C` 与卡牌 id 没有映射，读取层扫对象表找实例（约 0.25s）：场上出现没见过的 id 时重扫（≤ 每 2 秒），
另每 20 秒兜底重扫一次；`tmpBeforeDefense` 实测不变，没用。原生结构体 `MatchState`
（`kredits_*`、`max_kredits_*`、`fatigue_damage_*`、`Cards` 字符串）只见定义，未找到持有它的对象。

尚未找到：玩家当前 Kredits 的逻辑层字段（目前用界面值）（受伤不改 defense / maxDefense，可能存在 `buffsFromCards` 或界面层对象里）、
玩家当前 Kredits。`FatigueDamageLeft/Right`（1500/1496）是该方下一次疲劳伤害，受到一次疲劳后 +1；
除了牌库抽空，有卡牌效果会让自己受疲劳伤害，所以牌库未空时也会变化（对局记录的 `fatigue` 事件）。
总部满血取总部卡（card_location_*）的 `maxDefense`（开局 20），剩余血量只能按 `HQ_DamagedThisTurn_*` 的增量估算。
闪击单位（如喀秋莎）打出后立刻攻击时，位置变化和 `attackCountThisTurn` 增加会落在同一帧，这是真实的攻击。
打出指令 / 带部署效果的单位时，`CurrentTarget` 是所选目标（实测：指令的增益目标、对方指令的摧毁目标）。
完整的动作与目标后来在 `BP_OnlineMatch_C.AllMatchActions` 找到（见下文“对局动作流”）；`BP_PlayerMoves_C` 只是播放队列。

### 卡牌自定义计数（`BaseCardObject.customJson`）

卡牌蓝图用 `JSON_SetInt` / `JSON_GetInt` 把自定义计数存在 `customJson`（@1304，`BlueprintJsonObject` 结构体，反射里没有成员；
实际是 `TSharedPtr<FJsonObject>`：对象指针 @+0）。`FJsonObject.Values` = `TMap<FString, TSharedPtr<FJsonValue>>` @+0，
元素 40B（键 FString @0，值 TSharedPtr @16）；`FJsonValue`：vtable @0、`EJson` 类型 @8（2 字符串 3 数字 4 布尔）、值 @16（double / FString / bool）。
读取层 `json_each` / `json_number`，`--diag-json` 查看。

豹式坦克 A 型 防磁装甲型：每次行动后 `operationCount + 1`（`JSON_SetInt`），`ChangeKreditCost(自身, +operationCount)`，
`AddNumberToText` 把加费显示在卡面上。改过的费用加密存放读不到（见 B-008），所以读 `operationCount` → `Card.op_count`。
乌拉尔类卡牌按场上单位的花费结算：手牌 / 卡组里获得的减费（前线与家乡、标准弹药等）打出后不再保留，场上按卡面花费算；
只有豹式防磁在场上行动的加费会带进结算，所以目标花费 = 卡面 + n(n+1)/2。别的牌改它的行动花费（`ChangeOperationCost`）
不影响 `operationCount`，也不影响这个花费。
2026-11-13 主菜单实测：4039 个卡牌实例都有 `customJson` 对象且都为空（结构读取正常）；对局里非空时的键值 2026-11-16 实测：豹式防磁行动后 `operationCount` 正常读出（B-018）。

### 战斗日志（`BP_History_C`，衍生牌的精确来源）

2026-11-12 两局实测（`--diag-dump BP_History_C ...`）。每局一个 `BP_History_C` 实例（进入对局后才有，`Logic` 字段指向当前
`BP_Logic_C`；旧局实例可能还没回收），存的是画面左侧战斗日志的数据，整局累计：

```
BattleLog_Instigator(TArray<F_BattleLog_Instigator_Entry>, 48B)
    BattleLogInstigatorEntryIndex@0  InstigatorID@4  CardImage@8  EntryType(FString)@16  OwnedByME@32  instigatorSnapshot@40
InstigatorToAffectedCardsMap(TMap<int32 条目序号, struct{TArray<F_BattleLog_AffectedCard>}>，元素 32B)
    F_BattleLog_AffectedCard(56B)：battleLogInstigatorIndex@0  cardID@4  InstigatorID@8  SnapShot@16 ...
```

（蓝图结构体字段名带 `_数字_GUID` 后缀，读取层按前缀反射；本引擎 FField 里 ArrayProperty 的 Inner @+0x78，
MapProperty 的 KeyProp / ValueProp @+0x70 / +0x78。）`EntryType` 实测取值：`drawcard`、`playfromhand-location`、
`choosecard`、`customability`、`abilitybuff`、`AddToBattleLog`、`damage`、`gaindefense`、`gainattack`、`attack`、`move`、
`multipletargets`、`destroy`、`multipledestroy`、`operation`。

会生成牌的条目把新牌列为受影响的牌，`InstigatorID` 就是来源：`drawcard`（第 46 突击队加入 BLAST / 计划）、
`choosecard`（开发：贝克街分队两段各一条、警察辅助信使队、闪击战法……）、`customability`（巨人计算机洗入的 3 张复制）、
`abilitybuff`（HMS 光辉号加入剑鱼）。双方都有（对方的开发也列出新牌 id），对方被抽 / 被开发的牌的快照对象是隐藏信息。

读取层（`read_history` / `history_sources`）：没有生成者字段时，每帧增量读日志（新条目读类型；最近几条每帧、全部每 20 帧
重读受影响的牌），对局内生成的牌（id ≥ 1000）的来源：**时机规则优先**——这张牌第一次出现在卡牌表的帧与某条目第一次列出它的帧
相差不超过约 2 秒（`SPAWN_WINDOW`），取最早的这样一条，不看类型（同一张牌的几个动作会并成一条：实测对方“解放”把 3 张“抵抗”
洗入我方卡组，记在它的 gaindefense 条目里；只看类型会被跳过，并把下一回合恩尼格玛抽到其中一张的 drawcard 误认成来源）。
接入时已有、没有时机可比的，才按旧规则：取**最早**一条把它列为受影响、发起者不是它自己、类型不是伤害 / 攻击 / 移动 /
攻防增益 / 消灭 / 行动之类的条目（名单 `NOT_CREATE` 按下面的类型对照补全），且该条目第一次读到时的回合是这张牌的生成回合
（或下一回合）；`multipletargets` 只在发起者与这张牌同属一方时算生成（一次生成多张；压制的是敌方单位）。结果写进 `Card.spawner`，
`Snapshot.spawner_prop = "battlelog"`。下游沿用生成者字段的路径：对方只给 id（`opp_spawner`），来源卡名只取玩家见过的。
整份日志（不含快照）同时以 `Snapshot.battle_log` 传给下游，对局记录写成 `log` 事件。

两局完整日志（约 110 条）核对出的语义（`OwnedByME` 是条目归属方）：

| 类型 | 发起者 → 受影响的牌 | 备注 |
| --- | --- | --- |
| `drawcard` | 效果卡 → 加入 / 返回手牌的牌 | 第 46 突击队的 BLAST / 计划、计划抽牌、小国征服、ANZAC 精神把场上的牌弹回手牌；**普通抽牌不记**。对方的这类条目快照里是对方被抽到的牌（隐藏信息） |
| `choosecard` | 开发卡 → 开发得到的牌 | 一段一条；结果可能晚几帧写入 |
| `customability` | 能力的发起者 → 获得能力的牌 | 卡牌蓝图调 `CustomAbilityAdd` 时记（争夺学说 → 总部、巨人计算机 → 洗入的复制）；部分条目受影响列表为空。授予亡计的牌（远大目标、惩戒、丛林战、波斯走廊、大和号……）都用它，记牌器据此认授予目标 |
| `abilitybuff` | 能力的发起者 → 新牌 | `SpawnCardOnBattlefield`（HMS 光辉号的剑鱼） |
| `attack` | 攻击者 → 被攻击的单位 / 总部 | 不是每次攻击都记成 attack：有的攻击只出现一条 `damage`（攻击者 → 目标）加一条反击 `damage` |
| `multipletargets` | 攻击者 → 多个目标 | 带溅射的攻击 |
| `damage` | 伤害来源 → 受伤的牌 | 指令伤害、反击伤害都记 |
| `destroy` / `multipledestroy` | 消灭效果 → 被消灭的单位 | 战斗中阵亡不记 |
| `gainattack` / `gaindefense` | 增益来源 → 目标 | 总部加防也是 gaindefense |
| `move` | 单位自己，受影响列表多为空 | |
| `operation` | 单位自己 | |
| `playfromhand-location` | 打出的牌，受影响列表为空 | 只有部分出牌记这条 |
| `AddToBattleLog` | 牌自己 | 反制等 |

日志不是完整的动作记录（普通抽牌、部分出牌、部分攻击不单独记），只能当“效果关系”的精确来源，不能替代逐帧的牌区比对。
**条目类型的权威来源**：`BP_History_C.ActionToBattleLogs` 把服务器发来的子动作转成日志条目（主菜单里类已加载，
`--diag-script BP_History_C 96 hex` 可导出字节码）。它对动作名做字符串 switch，每个分支只把 `EntryType` 设成一个字符串，
再跳到公共处理（公共处理里还会改写成 `playfromhand-location` / `playfromhand-force` / `showcardback` / `destruction` 等）。
2026-11-13 解出的对应：

| 服务器动作 | EntryType |
| --- | --- |
| DrawCardFromDeck | drawcard |
| PlayCardFromHand / PlayOrderCardFromHand | playfromhand / orderplay |
| MoveCardToNewLocation | move |
| AttackCard | attack |
| DamageCard、FatigueDamage | damage |
| DestroyUnit | destroy |
| Give{Guard,Ambush,Fury,Blitz,Smokescreen,Immune,Mobilize,Salvage,Alpine}、HealCard、AddHeavyArmor、AddKreditsTax | abilitybuff |
| Remove{Guard,Smokescreen,Ambush,Salvage,Alpine}、PinUnit、SetHeavyArmor | abilitydebuff |
| GainDefense / LoseAttack / GainAttack / SetDefense | gaindefense / loseattack / gainattack / setdefense |
| **DiscardCard** | **discard** |
| SpawnCard | spawn |
| GotchaTriggered | gotcha |
| HandTargetSelected、CardToDrawSelected | choosecard |
| DestroyMultipleUnits / DamageMultipleCards | multipledestroy / multipledamage |
| AddToBattlelog | AddToBattleLog |
| ChangeUnitOwnership | ChangeUnitOwnership |
| RemoveCardFromBoard | removeunit |
| **TriggerDestruction**（战争财） | **target** |
| MakeVeteran | makeVeteran |
| SuppressMultipleUnits、SpawnMultipleCards、RemoveMultipleCardsFromBoard、SalvageMultipleUnits、**ConvertCard** | **multipletargets** |
| ChangeOperationCost | operation |
| CustomAbilityAdd | customability |
| PassiveEffect、GiveShock | （不设类型） |

公共处理用到的字段名：`instigatorID`、`cardID`、`cardIDs`、`newCardIDs`、`attackerID`、`defenderCardID`、`destroyerID`、
`discarderID`、`giverID`、`triggerCardID`、`damageReceiverIDs`、`cardsToDestroy`、`skipAddToBattlelog`（为真时不记）等。
同一发起者的后续动作可能并进前一条（样本里 HMS 光辉号的剑鱼记在 abilitybuff 下），所以条目类型是“这条开始时的动作”。

卡牌蓝图调用的函数（`card_data.json` 的 `names`）与条目类型的对应：`DrawCardsFromDeckBySide` / `DrawSpecificCardFromDeckBySide` /
`SpawnCardInHandBySide` → drawcard，`selectCardToDraw` → choosecard，`CustomAbilityAdd` → customability，
`SpawnCardOnBattlefield` → abilitybuff，`DestroyCard` → destroy，`DamageCard` → damage，`ChangeAttack` / `ChangeDefense` →
gainattack / gaindefense，`AddToBattleLog` → AddToBattleLog（卡牌自己写）。类型字符串不在卡牌字节码里（在对局逻辑蓝图里写）。
记牌器用到的：`discard`（坟场 / 对局记录把从手牌弃掉的指令与打出分开）、`multipletargets`（转换配对：发起者是转换牌、
受影响的牌含原卡或新牌时优先认它）、`target`（战争财的目标）、`customability`（授予亡计的目标）。`multipletargets`
也用于压制 / 回收等作用于已有单位的动作，所以 `history_sources` 只在发起者与新牌同属一方时把它算作生成。
**中途接入回放**：日志整局累计，接入时已有的条目（`turn = -1`）用来补逐帧比对看不到的事：授予亡计的目标、坟场里从手牌弃掉的
单位（`discard`，否则来历未知的单位按阵亡算）、改费（见“改费规则”）、转换配对（发起者是转换牌，受影响的牌里接入时仍在的
局内生成牌且卡名符合转换结果）。条目没有回合，接入前的这些记录回合仍未知。
生成进对手手牌 / 卡组的牌：字节码 `SpawnCardIn{Hand,Deck}BySide` 的第 1 个参数（归属方）是 `GetOppositeSide` 时，
`kismet_pools.spawn_info` 记进 `enemy_hand` / `enemy_deck`，`extract_generators.py` 对只生成给对手的卡写 `"enemy": true`
（2026-11-13：解放、武装抵抗、全国抵抗委员会、远征军、抵抗测试卡 → “抵抗”；航母战、先发制人 → 自身复制）。
洗入卡组的张数参数不是常量时 `count` 记 0（取决于对局）：武装抵抗 = 溢出伤害（5 − 目标当前防御，≤ 0 不洗入），第 4 阿尔卑斯团、征召兵按计数算。出牌顺序对齐遇到这类来源时不按序号猜：卡名看不到的牌不归给它，卡名看得到的牌照样定位。
两局样本里有生成没进日志（我方复制的对方单位 7001 / 11003 / 11004 没有任何条目），这些牌仍按出牌顺序 / 时间窗口推测。

### 对局动作流（`BP_OnlineMatch_C.AllMatchActions`，完整的玩家操作）

2026-11-16 三局实测（`--diag-dump BP_OnlineMatch_C AllMatchActions`，加 `KARDSTIP_DUMP_DEPTH=8` 展开子动作）。
`BP_OnlineMatch_C`（每局一个实例，`Logic` 字段指向当前 `BP_Logic_C`；旧局实例可能还没回收）的 `AllMatchActions`
是整局的玩家操作，**从开局起全部保留**（第一条是 `XStartOfGame`），中途接入也能读到接入前的全部操作。
`myMatchActions` 只有自己的操作；`subActions` / `actionsQueue` 是正在播放的队列（播完清空）；
`BP_PlayerMoves_C` 的 `subActionBatchQueue` 等也是播放队列，不保留历史。原生类 `MatchControllerV2.myReceivedActions`
实测一直为空。

```
Action2（原生结构体，64B）：action_id(int)@0  action_type(FString)@8  player_id(int)@24
                            action_data(TArray<键值>)@32  sub_actions(TArray<SubAction>)@48
键值：Name(FString) Value(int，-1 = 无) Text(FString)       SubAction：Name(FString) Values(TArray<键值>)
```

（读取层 `resolve_actions` 按名字反射，键值结构体从 `action_data` 数组的内层属性取；`--diag-layout` 打印
`BP_OnlineMatch_C actions: ok ...`。）

- **动作类型**：`XActionNamesCompactToFull` 映射（游戏里只有 12 种）：PC = XActionPlayCardFromHand、AC = XActionAttackCard、
  ML = XActionMoveCardToLine、HT = XActionHandTargetSelected、CS = XActionCardToDrawSelected，另有 XStartOfGame、
  XActionStartOfTurn、XActionEndOfTurn、ActionEndMatch、XActionMulligan、XActionCheat、ActionNewDeck。
  自己发出的用完整名、`action_id = -1`；收到的（对方的操作、对方回合开始 / 结束、结束对局）用缩写、`action_id` = 它在数组里的下标
  （实测全部吻合，对不上即缺了动作，对局记录写 `gap`）。`player_id`：自己发出的那几条的玩家 id 就是我方。
- **动作参数**（键名是 "0" "1" …）：PC 0 = 卡牌 id、1 = 位置号、2 = 目标 id（0 = 无）、3 = 0、4 = 两位卡牌代码；
  AC 0 = 攻击者、1 = 目标（总部是总部卡 id）、2 / 3 = 双方卡牌代码；ML 0 = 卡牌、1 = 位置号、2 = 代码；
  HT 0 / 1 = 发起的牌 / 选中的手牌（实测一次）；CS 0 = 来源卡、1 = 选了第几个、2 = 选中的卡牌代码；
  回合开始 / 结束有 side（left / right）、reason（endTurnButton）；ActionEndMatch 有 reason（surrender ……）、winner_side。
  另有一个键名每局不同的两位数（= `Match_ID_AsTwoDigits`），值像是回合剩余秒数，不用。
  **卡牌代码是隐藏信息**：同一种卡代码相同（实测对方 CS 选中的代码 1V 与随后打出的那张牌的代码一致），能还原对方开发选中了哪张，
  所以 `filter_actions` 不带出任何代码，对方的 CS 也不带“选了第几个”。
- **子动作**：只有自己发出的动作带（服务器结算后才补上，先进数组的动作那时还没有子动作）；收到的动作（含对方回合开始）子动作为空，
  对方操作的结果由客户端自己播放、不在这里。实测的子动作：ChangeKredits（费用，side / old / new / max / triggerCardID）、
  PlayCardFromHand（`enterPlayOnTurn` = 回合号，与按回合开始动作计数一致）、MoveCardToNewLocation（old / new 位置、`moveReason`
  PlayCard_playerMove / Advance_playerMove）、DrawCardFromDeck（`instigatorID` 0 = 回合开始抽牌、`cardType`、`spawnInHand`）、
  CreateNonVisualCard / SpawnCard（局内生成，`card_type` / `cardType`）、AttackCard（双方伤害、是否消灭、攻后血量、是否震撼）、
  DamageCard、GainAttack / GainDefense（`changeType` permBuff / veteranSet）、MakeVeteran、UnpinUnit、CardsSeen、AddToBattlelog、
  SelectHandTargetPending / HandTargetSelected、PersistCustomFields（`customJson` = 卡牌自定义计数的 JSON 文本）。
  我方效果作用到对方隐藏牌时（让对方抽牌、生成到对方手里），子动作里会有对方的 `cardType`，`filter_actions` 按本条 `cardID`
  是否玩家看得到清空卡名 / `customName*` / `customJson`。
- **用法**：对局记录的 `action` 事件；攻击以动作流为准（`action_attacks`）：动作在发起时进数组，早于 `attackCountThisTurn` 增加，
  目标是服务器给的。实测对方单位打出时部署效果选了己方单位，之后攻击时 `CurrentTarget` 还停在那个己方单位上，逐帧比对的目标是错的，
  动作流的目标正确。回合号按 XActionStartOfTurn 计数，与 `GS.TurnNumber` 一致。
- 调度：对局记录按我方手牌比对（开局手牌 vs 退回 / 换上，`mulligan` 事件），用动作流里我方的 DrawCardFromDeck 排除回合开始抽牌。
- 未实测：XActionMulligan（实测几局调度都没有进动作流）、XActionCheat / ActionNewDeck、HT 在对方操作里的参数。

## 3. 枚举（运行时从 UEnum 读出，`--diag-enums` 可查看）

```
ESideEnum:          NotAvailable=0 left=1 right=2
EFactionEnum:       NotAvailable=0 Germany=1 Britain=2 Japan=3 Soviet=4 USA=5 France=6 Italy=7
                    Poland=8 Finland=9 Anzac=10 Allies=11 Neutral=12
ECardLocationEnum:  NotAvailable=0 Deck_Left=1 Deck_Right=2 Hand_Left=3 Hand_Right=4
                    Board_HQLeft=5 Board_HQRight=6 Board_Frontline=7 Discard=8 Deck=9
```

## 4. 读取路径与坑

- 路径：GObjects 找 `BP_Logic_C` → `GameStateRef` → `BP_GameState_Battle_C.AllCardsInBattle`
  （TMap<cardID, BaseCardObject*>，`--diag-map` 可观察：key=cardID，value@+8=UObject*）。
  不要遍历全部 BaseCardObject：菜单和卡组编辑器里残留大量实例。
- 在菜单里启动时 `BP_GameState_Battle_C` 等对局蓝图类可能还没加载，`resolve_layout` 反射不到 `AllCardsInBattle`。
  `take_snapshot` 在布局不完整（`gs_map` / `gs_cls` / `card_cls` / `logic_cls` 缺失）时每 `LOGIC_RESCAN_FRAMES` 帧重新解析；
  这期间 `read_match` 保留上一帧、不读卡牌（旧版兜底遍历全部对象并追加到上一帧，导致每帧每张牌多一份）。组装 `Snapshot` 时按卡牌 id 去重。
- `BaseCardObject.Name`（+80，FName）是卡牌内部名 `card_xxx`，不是 UObject 实例名。
  CDO（`Default__*`）要排除。
- 卡牌对象是蓝图子类 `card_xxx_C`：判定要沿 SuperStruct 继承链做 instance-of，
  比较类指针相等会全部被拒。
- 换局后旧 GameState 可能残留，同时存在多个。按“未结束优先 + 回合数最大 + 对象较新”打分选取。
- 新一局的 GameState 可能复用上一局的对象地址（`match_key` 不变），而卡牌实例 id 每局从小号重编，残留的置顶 / 洗入
  记录会按 id 套到新局的牌上。`MatchEdge`（`DeckWatch` / `MatchTracker` 共用）在对局帧上另看：回合倒退、我方换边、
  上局已结束而这一帧回到开局回合，任一成立即视为换局。
- 对局中卡对象会随出牌/死亡/GC 变化：单卡失效只跳过；整帧连读两次一致才采用；
  整帧失败时保留上一帧（不闪空）。
- `LocalPlayerSide == NotAvailable` 表示不在对局中，此时不显示任何牌。

## 5. 卡牌数据

- `app_cpp/data/cards.json`：卡牌 id → 中文卡名，最初提取自原版助手内嵌表。
  `gen_data_inc.py` 由它生成 `card_titles.inc`。
- `app_cpp/assets/cards/*.png`：卡图。游戏加入新卡后，新卡会显示内部名、没有卡图，
  需要补充这两处数据。卡图可用 `python app_cpp/tools/fill_card_art.py` 从 `assets/cards_by_set`
  （网站卡面 AVIF，需 Pillow ≥ 11.3）自动补齐：裁出插画区域缩成 128×128，只写缺失的，不覆盖已有。
  先用 `--dry-run` 看匹配、`--check` 估计中文名匹配的准确率。仍缺图的多为战役 / 教程 / AI 专用卡，网站上没有。

## 6. 生成候选池（蓝图字节码）

开发 / 随机 / 三选一的候选不是静态数据：卡牌蓝图里的 `possibleCards` 等数组在类默认对象和实例里都是空的，
出牌时才由蓝图函数（多数叫 `GetChooseSpawnCards`）遍历 `BP_CardFunctions_C.GetAllActiveStaticCards` 逐张筛选。
筛选规则在字节码里，`tools/extract_generators.py` 离线解释它生成 `data/generators.json`：

```
UStruct:    Children(UField*) @+0x48   Script TArray<uint8> @+0x60（内存里：对象 / 属性引用为 8 字节指针）
UField:     Next @+0x28
FArrayProperty::Inner 未定位（--diag-array 探测到的 +0x48 不可靠，只作参考）
```

- `--dump-card-data <json>` 导出全部 `card_*` 蓝图类：类默认对象上的卡牌属性（Type / faction / kredits / attack /
  defense / rarity / cardSet / isReserved / GameplayTags 等，即静态卡池）、父类、每个函数的字节码与其中的 FName 常量、
  字节码引用的指针符号表。只读类与类默认对象，不读对局实例。
- `tools/kismet.py` 反汇编（UE5 EExprToken），`tools/kismet_pools.py` 对每张静态卡执行循环体：任一路径能
  `Array_Add` 进数组即为候选。离线不可知的条件（来源方主国 `GetMainNationForSide`、JSON 字段、对局状态）
  两条分支都走，结果为上界，记 `dynamic`。卡名常量按数据流追到 `SpawnCardIn{Hand,Deck}BySide` 的卡名参数。
- `BaseCardObject.IsTank` 等是原生函数，语义按 `ETypeEnum`（location=1 order=2 tank=3 fighter=4 bomber=5
  infantry=6 artillery=7 antiair=8 antitank=9 tankdestroyer=10 gotcha=11）实现；`getTotalKreditCost` /
  `getAndDecryptKredit` 取类默认对象的 `kredits`（类默认对象上不加密，cipher 基本为 0）。
- `GetAllActiveStaticCards(includeNotAttainable, includeReserved)`（字节码实测）：卡组 1 / 8–10 / 12 / 13 / 15–21
  收录；2–7 只在 includeNotAttainable 时收录（调用处都传 false）；0 / 11 / 14 / 22 不收录。reserved 的牌只在
  includeReserved 时收录，调用处传的是来源卡自己的 `IsCardReserved`。类默认对象的 `isReserved` 与网站数据一致
  （1238 张里只有 6 张不同，都是 stem 对错卡）。
- 老兵卡（`*_vet`）的类没有函数，沿用本体的结果。只放到战场的生成不收录（战场是公开区）。
- 例外：乌拉尔类卡牌的结果落在战场，但候选取决于被指向的单位，记牌器在出牌前预览候选。字节码（随机函数 + `CanPlayFromHand`）：
  | 卡 | 目标 | 候选 |
  | --- | --- | --- |
  | 乌拉尔工厂 `Random Card` | 任意友方单位 | `FactionToSpawn = 目标.faction`、花费 = 目标 + 1、`IsUnit` |
  | 红色旗帜 `Random Card` | 任意友方单位 | 同国、花费 + 2、`IsUnit` |
  | 改装 `RandomChooseA_Tank` | 友方坦克（`IsTank`） | 同国、花费 + 3、`IsTank` |
  | 同仇敌忾 `RandomlyChooseTank` | 友方步兵（`IsInfantry`） | `FactionToCheck = 4`（苏联）、花费 = 目标、`IsTank` |

  都遍历 `GetAllActiveStaticCards(false, IsCardReserved(自己))`（改装、同仇敌忾本身 reserved，所以含 reserved 的单位），
  `GetRandomCard` 等概率取一张；`CheckHasUnitToSpawn` 为假时不能指向该单位。`tools/extract_unit_pool.py` 按这个模式识别来源卡
  （侵扰是转换手牌，不是这个模式，不收）并导出单位表（`data/unit_pool.json`）。
  目标花费取卡牌原始花费：手牌里的减费 / 光环减费不影响结算（场上实例的 `kredits` 读出来也是 0，不用它）。
  唯一例外是豹式坦克 A 型 防磁装甲型（`card_unit_panther_a_zimm`）：`OnAfterAttack` / `OnMoveToFrontline` 后
  `operationCount + 1` 并 `ChangeKreditCost(自身, +operationCount)`，`OnCardReset` 清零，所以行动 n 次后花费 = 3 + n(n+1)/2。
  记牌器在 `MatchTracker.track_ops` 里数我方场上这张牌的行动：支援阵线 → 前线记一次移动，`attackCountThisTurn` 增加记攻击，
  回到手牌 / 牌库清零；中途接入时已在场上、或读不到攻击次数时标“可能偏少”。没有候选时卡牌无法指向该单位（`CheckHasUnitToSpawn`）。
- 实测例：闪击战法 = 德国坦克且总花费 ≤3，竞争战法 = ≥4（4 费坦克归竞争战法）；贝克街分队第一次开发 =
  英国且带 `subtype.commando` 标签或 6 张指名伞兵，第二次 = 英国指令；PZL.37 = 波兰流亡牌（`IsExile`）。
- **多段开发**（贝克街分队、直布罗陀巨岩、英国太平洋舰队）：`GetChooseSpawnCards` 开头读 JSON `oneChosen`，
  `if not found jump X`——没找到（第 1 段）走偏移 ≥ X 的部分，找到（第 2 段）走前半部分。`develop_stages()` 按
  语句偏移把候选池循环 / `GetStaticCard` 指名的牌分到两段，`stage_labels()` 按“开发”拆卡面得到每段说明，写入
  `generators.json` 的 `stages`（`[{label, cands, rcands}]`，`count` 至少为段数）→ `card_details.inc` 的
  `kCardGenStages`。界面（`gen_stages`）分段查看；合并的 `cands` 仍用于归因。直布罗陀巨岩开发的是对局中卡组里的牌
  （`GetAllCards`），只有说明、没有候选。
- 规则说明（note）与段说明以**出牌方**为主语（“出牌方对手卡组”），因为双方都可能打出同一张牌。

### 预备模式

客户端的 `IsCardReserved`（`NotifyCheckCardReserved` → `BP_Logic_C.HandleCheckCardReserved` →
`UtilityFunctions.IsCardReserved`）不看对局模式：先查 `KardsSession.cards_reserve_changes`（服务器下发的轮换计划，
`to_be_reserved` / `coming_back` + `activation_date`），没有命中就取静态卡的 `isReserved`
（`BP_Logic_C.LoadAllStaticCards` 用 `SpawnObject` 从卡牌类生成静态卡，不改写该字段）。
但预备模式的对局里，服务器下发的开发 / 随机结果会有 reserved 的牌，与来源卡是否 reserved 无关，所以：

- `extract_generators.py` 对非 reserved 的来源卡再按“静态卡池收录 reserved”算一遍，多出来的记为 `rcands`；
  全部 reserved 卡名写入 `data/reserved.json` → `card_details.inc` 的 `kReservedCards`。
- 记牌器（`MatchTracker.reserve_mode`）：我方开局牌（id < 1000，含总部）里出现 reserved 的牌即判定为预备模式
  （标准模式的卡组不能带 reserved 牌），本局保持，换局重判；`g_reserve_mode` 为真时 `gen_cands` 并入 `rcands`
  （界面标注“预备”，`snapshot.json` 输出 `reserve_mode`）。我方卡组没有 reserved 牌时按规则池显示。
- 对局模式：`WBP_NUI_Playbar_C.SelectedGameMode`（ByteProperty，枚举 `E_GameMode`，UserDefinedEnum，0–8，打包后只剩
  `NewEnumeratorN`，显示名是 FText）。2026-11-16 在主菜单逐个点选实测：1 训练（人机）、2 对战（天梯 / 经典在对战里切换，
  经典 = 预备模式，按 `reserve_mode` 区分）、3 竞技场、4 战役、6 战斗代码（好友对战；点按钮只弹输入框，建房 / 进房后才变成 6）、8 锦标赛；0 / 5 / 7 未见。
  **有两个实例**：控件蓝图 `WBP_NUI_BaseLayout_C` 的 WidgetTree 里的模板（从包加载，`RF_WasLoaded` 0x80000，值恒为 2）和
  游戏实例下真正的界面（outer 链 `WidgetTree < WBP_NUI_BaseLayout_C_… < BP_KardsGameInstance_C_…`）；`Reader::read_mode_raw`
  跳过带 `RF_WasLoaded` 的。`--diag-dump` 会打印每个实例的标志与 outer 链。`KardsGameInstance2.MatchType` 对局中也为空，没用。
  **主菜单还没建时没有运行时实例**（2026-11-17 实测：游戏启动约 30 秒就直接重连进天梯对局，`SelectedGameMode=` 为空）。
  这时退而用 `BP_LevelParameters_C.GameModeParameters`（`PlayParameters` 结构体，`CurrentGameMode` 同为 `E_GameMode`；
  实例在 `/Game/Maps/StartingLevel` 的 PersistentLevel，菜单里实测与 `SelectedGameMode` 一致 = 2）。对局中该实例是否还在、
  重连进对局时是否已赋值尚未实测：记录 `mode.raw` 里会带上它的原值，下次遇到时核对。解析见 `game_mode_from_raw`
  （`SelectedGameMode` 优先）。开局没读到时 `take_snapshot` 在对局进行中约每 5 秒重读，读到后记录补一条 `mode` 事件。
  `BP_MatchData_C`（同在 StartingLevel）另有 `unranked` / `isSinglePlayerMatch` / `TournamentID` / `isChallenge` / `inMatch`，
  菜单里都是默认值，暂不用。
  对局记录 header：`mode.selected` / `mode.name`（`MatchRecorder::game_mode_key`）/ `mode.raw`。
- `BP_Logic_C.LoadAllStaticCards` 有一套服务器开关的热修机制：配置 `use_bal_edits` 为真且存在 `<卡名>_bal` 类时，
  静态卡改用该类生成（再把 `Name` / `cardSet` 设回本体，玩家看不到区别）。2026-11 的客户端里没有任何 `_bal` 卡牌类
  （旧卡名表里的 166 个 `_bal` id 是早期版本的），这条分支不生效。将来若再出现 `_bal` 类，`--dump-card-data`
  会把它们一起导出，届时候选池的费用等条件应改用 `_bal` 类的数值。（2026-11-26 读到的服务器配置里没有 `use_bal_edits` 键，即为假。）

### 服务器配置（`ConfigSubsystem`，B-054）

引擎子系统 `ConfigSubsystem`（原生，唯一反射属性是 `OnConfigReady_BP` 委托）保存服务器下发的 JSON 配置，蓝图经
`GetEngineSubsystem(ConfigSubsystem).GetString / GetBool / GetInt …` 读取（`UtilityFunctions_C."Get Is Server Config"` 等）。
2026-11-26 反汇编 `GetString` 得到的原生布局（`Reader::sim_config_json` 按此读，`--dump-sim-data` 的 `server_config`）：

- `+0x70` 就绪标志（u8）；`+0x78` `TSharedPtr<FJsonValue>`，Type 为 6（对象）。
- `FJsonValue`：`EJson Type` @+8（2 字符串 / 3 数字 / 4 布尔 / 5 数组 / 6 对象），载荷 @+0x10（`FString` / `double` / `bool` /
  `TArray<TSharedPtr<FJsonValue>>` / `TSharedPtr<FJsonObject>`）。
- `FJsonObject.Values` = `TMap<FString, TSharedPtr<FJsonValue>>` @+0，元素 40 字节（键 @0、值指针 @16），布局同反射的 TMap。

当时 148 个键，含各卡组系列的上线日期 `<系列蛇形名>_date`（如 `oceania_storm_date` = `2026.06.11-08.00.00`）和 `reserve_changes`
（与会话的 `cards_reserve_changes` 同一份轮换计划）。系列蛇形名由 `FunctionLibrary.ConvertCardSetEnumToSnakeCase` 从 `ECardSetEnum`
项名转换（大写且前一个不是大写时加 `_`，全转小写）。

候选池 `BP_CardFunctions_C.GetAllActiveStaticCards` 按卡组系列过滤：`IsChinaISBN` 为真时只收基础系列（1）；系列 2–7 只在
`includeNotAttainable` 时收；8–10、12、13、15–20 直接收；21（`OceaniaStorm`）要 `DeckAndCollectionUtilityFunctions_C.isCardSetConfigActive`
（服务器时间晚于配置里该系列的 `_date`）；11、14 与 22 以上不收。之后再过 reserved 与禁用卡。

## 7. 竞技场（draft）

2026-11 实测（B-028）。记牌器运行时不读这些字段：卡池用手工维护的名单（`assets/arena_pool.json` →
`tools/build_draft_pool.py` → `data/draft_pool.json` → `kDraftPool` / `draft_of`），`--diag-draft-pool` 拿游戏筛选结果核对。
卡池以开发端为准，发布端不读也不保存卡池。发新版前：收藏界面只勾“竞技场卡池”（“显示全部卡牌”可开）→
`KardsTip.exe --dump-draft-pool app_cpp/live/draft_pool_game.json`（其余筛选没清空时报错不写）→
`python app_cpp/tools/build_draft_pool.py --from-game app_cpp/live/draft_pool_game.json`（重写 `arena_pool.json` 并生成 `draft_pool.json`，
列出新进 / 移出的卡；新进卡只有游戏里的单一国家，波兰 PL 等双国家卡手工补 `nations` 后不带 `--from-game` 再跑一次）→ 构建 → 提交。
只想看差异用 `--diag-draft-pool`。
不进收藏界面也行（B-087）：卡池能由服务器配置推出（下面“卡池”），`build_draft_pool.py --from-config <--dump-sim-data 的导出或对局记录>`
代替 `--from-game`（其余步骤相同）；加 `--check` 只对比内置卡池、不写文件。

### 卡池

- **能读到完整卡池**：收藏 / 组牌界面只勾“竞技场卡池”筛选时（`BP_CollectionDisplayController_C.currentFilters.showDraftPool = true`，
  其余筛选为空），`CardLibrary.filteredCardsOrdered`（`TArray<结构体>`，元素 `{deck_id, card_type, count, gold_card_count, …}`，
  `card_type` = 内部卡名）就是卡池。实测 936 张，开“显示全部卡牌”（`showAllCards`）结果不变（测试账号拥有全部卡牌）。
  `--diag-draft-pool` / `--dump-draft-pool` 读的就是它（`Reader::read_collection_filter`）；
  `currentFilters` 字段（实测）：`cardSetFilters` / `factionFilters` / `typeFilters` / `rarityFilters` / `kreditFilter`（数组）、`searchString`、
  `showAllCards` / `showOnlyReserved` / `showAlsoReserved` / `showOnlyNew` / `showDraftPool` / `showOnlyAltArt` / `showOnlyPermamentPool`；原始导出：`KARDSTIP_DUMP_MAX=5000` + `--diag-dump CardLibrary filteredCardsOrdered`。
- 中文卡名对内部名的坑（`build_draft_pool.py` 已处理）：网站数据里有游戏已改名的旧 id（登记在 `data/card_aliases.json`）；
  同名的只能生成的副本（如 `card_unit_t_34eot`，卡组 3）；收藏卡的内部名可能带看似变体的后缀（He 115 是 `card_unit_heinkel_he_115_inv`），
  所以不按后缀猜，按游戏导出里是否存在、是否在可获得卡组（`kismet_pools.ATTAINABLE_SETS`）筛。
- 这个数组随界面筛选变化，离开收藏界面后保留最后一次筛选的结果，不能在对局 / 选牌时直接当卡池用。
- 筛选在原生代码里：`BP_CollectionDisplayController_C.UpdateFilteredCards` 把 `showDraftPool` 传给原生
  `CardLibrary.UpdateFilteredCards`，蓝图里没有判断逻辑。
- **卡池由服务器配置决定**（B-087，2026-11-27）：服务器配置（`ConfigSubsystem`，下面“服务器配置”）的
  `draft_card_limits = {blacklist: [内部名…], whitelist: [内部名…]}`（实测 117 / 92 张）加卡池轮换计划（会话 `cards_reserve_changes`）：
  **可获得卡组（`kismet_pools.ATTAINABLE_SETS`）的卡 − 总部 − 此刻被轮换收起的卡（同 `IsCardReserved`）− 黑名单 + 白名单**。
  2026-11-27 用 `--dump-sim-data` 的导出与一份对局记录 header 推算，都是 936 张，与 `--dump-draft-pool` 逐张一致；白名单全在卡池里
  （92 张里 89 张此刻被轮换收起），黑名单一张都不在（117 张里 105 张本来没被收起）。实现：`build_draft_pool.py` 的 `pool_from_config`。
  只看卡牌属性推不出（下一条），B-028 时还没导出服务器配置。
- 只按卡牌属性推不出：按 `cardSet` × `isReserved` × `isInPermanentPool` 分组都是部分收录
  （如基础系列非 reserved 的常驻卡 184/195）；`isReserved` 是区分度最高的单个字段，也只有 85% 准确。
  卡牌对象（类默认对象与静态卡实例）前 0x900 字节里没有能区分卡池的位。
- `BaseCardObject.draftBaseWeight` / `draftAllyWeight` 是出牌权重（0.6–2，大部分 1），**全部 2019 张卡都 > 0**，不是卡池标记；
  静态卡实例与类默认对象的值相同。
- 导出的全部蓝图字节码里没有函数读 `draftBaseWeight` / `draftAllyWeight` / `draft_card_limits`：卡池筛选在原生代码里，
  选牌候选由服务器下发（`DraftMakePickResponse.next_picks`，下面“选牌过程”），客户端不生成候选。

### 选牌过程（选牌提示读取，2026-11-14 在选牌界面实测）

选牌提示（B-033，悬浮窗 `OVP_DRAFT`）。进选牌界面后可用 `KardsTip.exe --diag-draft` 核对（两个类的全部字段原值、相机、
`read_draft` 的解析结果、每张候选的画面位置和按启用方案给出的评分）。

- `find_logic` 的 GObjects 扫描顺带找 `BP_DraftDeckCreation_C` / `BP_DraftingCard_C` 类（`BlueprintGeneratedClass`，只在选牌场景加载；
  类对象不再是原名时重新找）与它们的实例（类指针相等、非 `Default__`），以及类名含 `CameraManager` 的实例（相机）。
  不在对局时 `find_logic` 每帧都扫，进入选牌界面约 0.25 秒内找到。
- `BP_DraftDeckCreation_C`（实测）：`CurrentCards` = 本轮候选（`TArray<BP_DraftingCard_C*>`，数组顺序 = 界面上从左到右）；
  **`PickedCards` = `TMap<FString 卡名, BP_DraftingCard_C*>`**（第一项是选的总部，如 `card_location_stalingrad`），张数取值对象的 `CardCount`；
  `TotalCardCount` = 40；`CanPick`；`LastStatus` = `"drafting"`；`CardSize` = 卡牌世界尺寸（实测 88.2 × 124.5）；`viewportSize` = 游戏视口像素
  （实测 3120 × 1939，与客户区一致）；另有 `PreviousCards` / `PickedCardIndex` / `Slots`。
- `BP_DraftingCard_C`（实测）：`cardName`（FString）、`CardIndex`、`bHasBeenPicked`、**`CardCount` = 选它得到几张**（“×2”的候选为 2）、
  `GoalLocation`（就位后的世界坐标，实测三张候选 X = −161 / −59 / 43，Y = −5.7，Z = 50）、`GoalScale`（候选 0.862，已选的总部 1.144）。
- 卡名按值类型通用地找（`draft_collect`）：字符串 / FName 以 `card_` 开头即卡名；对象取它第一个以 `card_` 开头的字符串 / FName 字段；
  映射的键是卡名时，值为整数就是张数、值为对象就取对象的 `CardCount`（`obj_card_count`，按类缓存偏移）。
  `CurrentCards` 读不出卡名时退回 `BP_DraftingCard_C` 实例（`bHasBeenPicked` 为假的按 `CardIndex` 排序）。
- **卡牌在画面上的位置**（`draft_geometry`）：相机 = `PlayerCameraManager.CameraCachePrivate.POV`（实测 Location (0, 0, 444)、Rotation
  Pitch −90 / Yaw −90（正上方俯视）、FOV 73.12、AspectRatio 1.778、不限制宽高比）。按 UE 的 FRotationMatrix 取相机前 / 右 / 上三轴，
  **KARDS 保持竖直视角**：像素焦距 = (视口高 / 2) / (tan(FOV / 2) / AspectRatio)（按水平视角算会差约 10%）。
  卡牌中心 = 投影 `GoalLocation`，大小 = `CardSize × GoalScale` × 焦距 / 深度；与截图比对误差在几个像素内
  （A 卡中心 x 611 px、上沿 620 px，截图 607 / 620）。没找到相机时 `DraftOption.cx = -1`，悬浮窗按比例横排。
- 总部（选国家那一轮）的国家：`data/hq_nations.json`（`tools/extract_hq_nations.py` 由 `--dump-card-data` 的导出取 `faction`）→ `kHqNations`。
  `card_details.json` 里总部卡没有国家。
- 2026-11-16 补测：选总部那一轮与选满 40 张后的状态正常（B-033 关闭）。

- `DraftMakePickResponse`（服务器回包）：`card_type` / `faction` / `card_count` / `total_cards` / `next_picks`（下一轮候选，数组）/ `draft_status`。
- `DraftStatus`：`Status`（字符串）/ `wins` / `Cards`；`MatchControllerV2.DraftStatus`、`draftDeck_Widget_C.DraftStatus` 持有一份。
- 选牌场景 `/Game/Maps/DraftDeck`：`BP_DraftDeckCreation_C`（`CurrentCards` / `PreviousCards` / `PickedCards` / `TotalCardCount` / `CanPick`），
  每张候选牌是 `BP_DraftingCard_C`（`cardName`、`CardIndex`、`bHasBeenPicked`）。
- 竞技场对局：原生符号 `isDraftMatch`（kards-reverse `analysis/02-native-symbols.md`）。

### 竞技场对局（对局记录的战绩，B-070，2026-11-17 打两局实测）

读取在 `reader.hpp` 的 `// ---- match info` 分节（`find_match_ctrl` / `read_match_info`），结果进 `Snapshot.match_type` / `match_id` /
`arena_wins` / `arena_losses`。菜单里也读（每秒一次）：结算后的战绩要等离开对局之后才到。

- **对局控制器** `MatchControllerV2`（蓝图子类 `MatchController_C`，常驻 `/Game/Maps/StartingLevel`，一个运行时实例）：
  - `match`（结构体，服务器下发的对局信息）：`match_type` 竞技场为 `"draft"`；`match_id`；`Status` 依次为 `pending` → `running` → `finished`；
    `winner_id` / `winner_side` 结束后仍是 0 / 空，不能用来判胜负。另有双方 `player_id_*` / `deck_id_*`、`match_url` 等，不读。
    下一局开始前保留上一局的值。
  - `DraftStatus`（`MatchDraftStatus {wins, losses}`）：本轮竞技场战绩。实测结束（`Status = finished`）约 7.7 秒后从 0/0 变 1/0，
    第二局后变 2/0；对局进行中保持开局时的值。
  - `DraftStatus_0`（`DraftStatus {Status, wins, losses, Cards}`）与 `EndDetails`（`EndOfMatchDetails`：段位 / 星 / 经验等结算）
    两局都没变过（`EndDetails` 全是 -1），竞技场不用。
- **竞技场开始界面** `W_DraftStartScreen_C.wins` / `losses`（游戏实例下的运行时控件；`W_MatchDeckSelectionLayout_C` 的 WidgetTree
  里另有一个从包加载的模板，值恒为 0，跳过 `RF_WasLoaded`）：与 `DraftStatus` 同一时刻更新。读取时优先用它（界面上显示的战绩），
  没有时用 `DraftStatus`。
- 未核对：游戏刚启动、还没打过竞技场时 `DraftStatus` 是否已是服务器上的战绩（实测那次本轮本来就是 0/0）；输掉一局时 `losses` 的变化；
  打满一轮（结算奖励）后的值。
- `BP_MatchData_C`（`unranked` / `isSinglePlayerMatch` / `TournamentID` / `isChallenge` / `inMatch`）竞技场对局里一直是默认值，没用。
- 主菜单 `WBP_NUI_Playbar_C` 有两个运行时实例时（实测一个 2、一个 3），`read_mode_raw` 取的是游戏实例下的那个（3），对。

### 对局模式的原生字段（B-072，2026-11-17 反汇编 + 菜单实测）

主菜单的 `SelectedGameMode` 只是“选中了哪个页签”，不一定是这一局。游戏自己判断对局类型用的是原生 `MatchControllerV2` 上
**两个没有反射信息的字节**：

| 偏移（本版本） | 类型 | 谁写 | 谁读 |
| --- | --- | --- | --- |
| `0xC28` | `EAIMatchType`：0 NotAvailable 1 Training 2 Tutorial 3 Battle 4 Draft 5 Campaign 6 Unlocking | `EnterAILobby(MatchType, deckID, extraData, battleAIinstead)`；对战匹配超时转人机时（标志 `0xC0D`）原生代码直接写 3 | `isAIMatch`：`!= 0` |
| `0xC29` | `EPVPMatchType`：0 NotAvailable 1 Battle 2 Draft 3 Challenge 4 Tournament 5 MiniSitNGo | `EnterPVPLobby(MatchType, deckID, opponentID, extraData)` | `isDraftMatch`：`== 2`；另一个导出函数 `== 1` |
| `0xC2C` | int `deckID` | 上面两个入口 | — |

另有 `0xC09`（对局阶段，`inMatch` = `>= 2`）、`0xC0B`（`isFindMatchInProgress` 一起看）。某处原生代码用一条 16 位写把 `0xC28` / `0xC29` 一起清零
（离开大厅 / 对局后菜单里实测都是 0）；**对局进行中两个字节是否保持、重连进对局时是否有值，待各模式实测**（`--attach-test` 打印）。

- 函数名 ↔ 原生实现：exe 里有一张 `FNameNativePtrPair` 表（函数名字符串指针 + exec 函数指针，MatchControllerV2 的在 `0x147e25xxx`）；
  kards-reverse `native_symbols.json` / `02-native-symbols.md` 的 impl / exec 配对**错位一项**（`isDraftMatch` 列出的 exec 实为 `isAIMatch` 的），以注册表为准。
- 读取（`Reader::native_cmp_offset`）：不写死偏移。在 GObjects 里找 outer 为 `MatchControllerV2` 的 UFunction `isAIMatch` / `isDraftMatch`，
  在它 `+0x80..+0x180` 里找指向模块代码、以 `48 8B 42 20`（`mov rax,[rdx+20h]`，exec 函数开头）开始的指针，解析其中的
  `80 B9 disp32 imm8`（`cmp byte ptr [rcx+disp32], imm8`），并校验常数（`isAIMatch` 为 0、`isDraftMatch` 为 2）。每次连接解析一次。
- UFunction 参数可用 `--diag-props` 列出的前提是 `find_class` 接受 `Function`（研究时临时改过，现在不接受）。
- 服务器对局类型字符串（`match.match_type`）：exe 里与 `EAIMatchType` 同序的 `training` / `tutorial` / `battle` / `campaign`，另有 `minisitngo`；
  竞技场实测 `draft`。新一局开始前保留上一局的值，所以排在大厅类型之后。
- 模式判定（`MatchRecorder::mode_key`）：大厅类型 → `match_type` → 主菜单。PVP 1 → 标准 / 经典（按预备模式），2 → 竞技场，3 → 好友对战，
  4 / 5 → 锦标赛；AI 1 / 2 → 训练，3 → 标准 / 经典且 `vs_ai`，4 → 竞技场（人机），5 / 6 → 战役（6 Unlocking 是国家解锁关卡，归战役是推测）。

### 锦标赛相关字段（2026-11-17 菜单里读到的值）

- `BP_MatchData_C`（StartingLevel）：`TournamentID`（记录 header 的 `tournament_id`，> 0 才写）、`wasTournamentMatch`、`onlyTournamentDecks`、
  `tournamentRoundMatchup`（`player1/2_id`、`player1/2_name`、`player1/2_score`、`last_match_end`）、`tournamentForfeitTime`；菜单里都是默认值。
- `KardsSession.current_knockout_tourney`：当前开放的淘汰赛，实测 `{ID=255068, Name="Iron Tournament - November 2026", start_date, end_date, Rules, hasWon}`；
  `all_knockout_tourneys` 为列表。
- 淘汰赛（8 人对阵表，蓝图里 `Knockout8`）走 `MatchControllerV2.EnterKnockoutTournamentLobby(deckCode, extraData)`，不经 `EnterPVPLobby`；
  `MatchController_C` 的 `S_KnockoutStatus`（`currentTournamentID` 等）、`knockoutID` / `knockoutRound` 是蓝图局部 / 结构体字段，不是成员。
  断线重连回调 `MatchReconnected(unranked, knockoutRound, current_tourney_id)` 带锦标赛编号与轮次。
- **钢铁赛（Iron Tournament，8 人淘汰赛，3 胜夺冠 / 输 1 局出局）实测（2026-11-17，1 胜 1 负出局）**：
  - 两个大厅类型字节全程都是 0（不经 `EnterPVPLobby`）；`0xC09`（对局阶段）进大厅后 3、对局中 4、结束回到 0；`0xC08` 结束前短暂为 1。
  - `match.match_type` = **`knockout_8`**（进对局前约 18 秒就已更新），`match_id` 每局不同；`Status` running → finished。
  - `BP_KardsSession_C.KnockoutStatus`（`S_KnockoutStatus`）：**`status`** 是进度，`currentTournamentID` 出局后为 -1，`matchRewards`
    （出局后为本次奖励，`Reason = "knockout_8_reward"`）、`players`、`waitingForKnockout`、`paymentCurrency`、`reconnectingToLobby`。
    `status` 的取值来自蓝图字节码里的字符串常量（`W_KnockoutBracket_C` / `MatchController_C.SetKnockoutStatus`）：`in_lobby`、
    `round_one` / `round_two` / `round_three`、`champion`、`loss_1` / `loss_2` / `loss_3`。实测出局后为 `loss_2`。
  - 对阵表在 `W_KnockoutBracketPlayer_C."Knockout Player"`（`playerID` / `name`(FText) / `slot`；slot 0–7 首轮、8–11 半决赛、12–13 决赛、冠军另一个），
    含其他玩家 id，不读。
  - `BP_MatchData_C.TournamentID` / `wasTournamentMatch` / `tournamentRoundMatchup` 全程默认值（另一种锦标赛用的），`EndDetails` / `DraftStatus` 不变。
  - 主菜单 `SelectedGameMode` = 8，关卡参数 `CurrentGameMode` = 8。
- 蓝图里出现的其他 `match_type` 字符串（字节码常量）：`battle`、`draft`、`knockout_8`、`mini_sit_n_go`（另有 `minisitngo`）、`campaign`、`tutorial`、
  `unlocking`、`npe_battle_*`（新手引导对战）。对战另有休闲开关（`W_MatchDeckSelectionLayout_C.CheckCasual` → `ToggleIsRankedMatch`，
  `BP_MatchData_C.unranked`），记录在 `mode.unranked`，休闲局实测前不用于显示。
- **区分赛事（B-073）**：`KardsSession.all_knockout_tourneys`（`{ID, Name, start_date, end_date, Rules, hasWon}`）是当前开放的淘汰赛，
  2026-11 实测 4 个：255068 `Iron Tournament - November 2026`（钢铁赛）、255072 `Blitz …`（闪击赛）、255070 `Boot Camp …`（练兵赛）、
  255071 `Classic …`（经典赛）；乱斗赛这期没开（按惯例应为 `Brawl …`，未见）。`Name` 是服务器给的英文，不随游戏语言变；`Rules` 为空映射。
  `current_knockout_tourney` 是界面上当前选中 / 进入的那个。读取：对局中按 `KnockoutStatus.currentTournamentID` 在列表里找，找不到（出局后为 -1）
  用 `current_knockout_tourney`；种类按名字关键词（`MatchRecorder::knockout_kind`），认不出的归“锦标赛”。
- **我方套牌名（B-078）**：出战选卡组界面 `W_MatchDeckSelectionLayout_C` 的侧栏 `W_DeckSelectedSideBar_C.userDeck` 是一个
  `W_UserDeckSelection_C`，其 `DeckHeader` 实测 `{ID=253783113, Name="Propaganda", main_faction="germany", ally_faction="france", card_back, deck_invalid,
  skirmish_invalid, knockout_invalid, …, last_played, favorite, contains_reserved, deck_code}`（另有同值的 `deckID` / `deckName` 成员）。控件挂在 GameInstance 下，
  离开界面后仍在。编辑卡组界面（`W_EditDeckSelectionLayout_C`）也有同类控件，读取（`Reader::find_user_deck`）按外层链只取出战界面那个；
  `Snapshot.my_deck_*` 保留最后一次读到的值。对局控制器的 `deckID`（`0xC2C`，无反射）没用来核对；淘汰赛走 `deckCode`，界面上留的可能是别的套牌，
  所以这只是退路：对局记录先按开局卡组的内容在卡组本里认（见下条）。
- **全部套牌（B-078）**：出战选卡组界面每套卡组一个 `W_MatchDeckSelectionDeckButton_C`（2026-11-18 实测 23 个，其中一个空位 `ID=-1`），
  各带同一个 `DeckHeader`（含 `deck_code` 与 `last_played`）；控件挂在 GameInstance 下，离开界面后仍在。`KardsGameInstance2.DeckHeaders`
  看着像全部卡组但实测为空数组，不用。读取（`Reader::read_user_decks`）只在不在对局时、约每 10 秒扫一次对象。
- 主菜单页签名（`WBP_NUI_Playbar_C` 字节码）：Training、Battle、Draft、Campaign、Battle Code、World Championship、Tournament——E_GameMode 7 多半是 World Championship（未实测）。
- 字节码里的字符串常量：`--diag-script <类> 96 hex` 导出各函数的字节码，`EX_StringConst`（`0x1F` + ASCII + `\0`）即字符串常量。

## 8. 排行榜与结算段位（B-076）

读取在 `reader.hpp` 的 `// ---- leaderboards ----` 分节；`KardsTip.exe --diag-leaderboard` 打印候选、字段对应、每个榜的前 5 行，以及类名像排行榜的各类上的结构体数组（元素结构体名与字段，不需要界面实例）。

### 实测（2026-11-18，Steam 客户端）

**排行榜数据只在界面打开期间存在**：数据存在排行榜界面控件上，关掉界面后运行时控件很快被回收，只剩 WidgetTree 里从包加载的模板
（`RF_WasLoaded`，数组为空）。所以必须在记牌器运行时打开排行榜，记牌器读到后写进 `live/leaderboards/*.jsonl`，统计页显示的是记下的内容。

| 排行榜 | 入口 | 对象.属性 | 元素结构体（字段@偏移） | 记录种类 |
| --- | --- | --- | --- | --- |
| 军官俱乐部（天梯前 100） | 个人资料 → 军官俱乐部 → 显示排行榜 | `W_OfficerClubLeaderboard_C.officers`（`W_ProfileOfficersClub_C.OfficerLeaderBoard`） | `Officer` 56 字节：`player_id` Int@0、`player_name` Str@8、`officer_elo` Int@24、`field_marshals` Array@32、`faction_most_played` Enum@48 | `ladder` |
| 锦标赛排行 | 锦标赛界面的排行榜按钮 | `W_TournamentLeaderboard_C.Leaders` | `Leader` 32 字节：`player_id` Int@0、`player_name` Str@8、`win_count` Int@24 | `tourney` |
| 世界锦标赛 | 世界锦标赛页 | `championshipLeaderBoard_Widget_C.Entries` / `.officers`、`W_PlayChampionship_C.TournamentInfo.leaderboard` | `TourneyLeaderboardEntry` 24 字节：`rank` Int@0、`score` Int@4、`player_name` Str@8 | `championship`（这期为空，未见数据） |

- 军官俱乐部实测：`officers` 一次 100 名（按分数降序，没有名次字段，按数组顺序编名次），`Season ID` = 94（记录行的 `season`），`page` / `OfficersIndex` / `MaxIndex`（99）是界面翻页状态；
  `Player`（自己的 `Officer`）不在俱乐部时全是 0；`Rows` 是 100 个行控件（`W_OfficerClubLeaderboardRow_C`：`Username` / `elo`(Double) / `rank`），与 `officers` 重复，不读。
  `field_marshals` / `faction_most_played` 实测为空 / 0。
- 锦标赛实测：`Leaders` 100 行（`win_count` 179、171……）。同一控件的 `DebugData`（`S_KnockoutLeaderboardEntry`：`playerName` Text、`cups`）是界面自带的测试数据（“Smári 100000”），按属性名含 debug 排除。
- 玩家名都是 FString；`ftext_raw` 只在 `S_KnockoutLeaderboardEntry` 这种 FText 名字时用到，实测能读出。
- 淘汰赛对阵表 `KnockoutPlayer`（`W_KnockoutBracket_C.tournamentPlayers` 等）是 8 人对阵、含其他玩家 id，不是排行榜，不读（元素名不匹配）。
- 原生侧：`KardsSession.GetLeaders` / `GetOfficers` / `GetKnockoutLeaderboard` 的回调（`OnFetchLeaders` / `OnFetchOfficers` / `OnFetchKnockoutLeaderboard`）把结果交给界面；
  `OfficerClubData`（`officers` / `current_season` / `world_cup_qualifiers` / `ranked_leaderboard` 映射）没有常驻实例。

### 通用读取（`Reader::read_leaderboards`）

不在对局时约每 10 秒扫一次对象（`lb_scan`）、每 2 秒读一次，对局中沿用上次结果：

1. 运行时对象（跳过类默认对象与 `RF_WasLoaded` 模板），类名含 `leader` / `officer` / `knockout` / `tourn` / `ranked` / `kardssession` / `championship`。
2. `lb_props_of`（按类缓存）：数组元素结构体名含 `leader` / `officer` / `tourneyplayer` / `tournamentplayer` / `ranked`，或结构体里包着这种数组；属性名含 debug 的跳过；
   同一类上的 `Season ID` / `seasonID`（Int）作赛季号。
3. `lb_row_layout`：按字段短名取名次（`position` / `rank` / `leaderboard_index` / `place`）、玩家名（`player_name` / `name` / `username` …，可在嵌套的 `player` 结构体里）、
   分数（`officer_elo` > `elo` > `club_elo` > `total_score` > `score` > `cups` > …）、胜场（`win_count` / `wins`）。名次最小为 0 时加 1，没有名次按数组顺序。
4. 种类：名字含 knockout → `knockout`，championship → `championship`，tourn → `tourney`，其余 → `ladder`。同内容只留一份。

### 结算段位

`MatchControllerV2.EndDetails`（`EndOfMatchDetails` 112 字节）的 `old_rank` / `new_rank` / `old_stars` / `new_stars` / `old_club_rank` / `new_club_rank` /
`old_club_elo` / `new_club_elo` / `season_wins`，`find_match_ctrl` 里按短名反射、`read_match_info` 每秒读（`Snapshot.rank_end`）。菜单里与竞技场后实测全是 -1；
**排位对局结算后的值待实测**。对局结算界面另有 `W_EndOfMatch_OfficerClubScreen_C.oldOfficerClubRank` / `newOfficerClubRank`、
`W_OfficerClubEndOfMatchRanked_C.Old Officer Elo` / `New Officer Elo` / `LeaderboardEntries`（`S_RankedLeaderboardEntryEOM`），EndDetails 不更新时可改读这些。

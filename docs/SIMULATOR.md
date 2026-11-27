# 离线对局模拟器（B-054）

目标：在本地离线运行 KARDS 的对局规则，用于对局记录的重放校验、卡牌 / 卡组强度评估、赛后复盘，以及之后的自我对局训练。
本文是需求、调研结论和路线；状态以 `BACKLOG.md` 的 B-054 为准。

## 0. 边界

- **完全离线**：模拟器不连接游戏进程、不调用游戏函数，只读本仓库的导出数据（`--dump-card-data` 等）和 `live/matches/*.jsonl`。
- **独立于记牌器**：放在独立目录（暂定仓库根 `sim/`），不进 `KardsTip.exe`，也不进记牌器 `main.cpp` + `src/*.hpp` 这个单翻译单元。
- **产出只用在离线和赛后**：强度评估、复盘分析、选牌评分参考。不做对局中实时的“下一步怎么出”建议，那属于外挂性质的辅助。
- **随机种子按隐藏信息处理**：如果将来从游戏里读到随机流的种子，它只能用于离线重放，绝不能进入记牌器的任何输出（界面、`snapshot.json`、对局记录），
  与对方手牌、牌库顺序同级（CLAUDE.md“约束”）。

## 1. 调研结论（M0，2026-11-16）

数据：`app_cpp/live/card_data.json`（`--dump-card-data`，只含 `card_*` 类），以及用 `--diag-script <类>` 列出的核心类函数表。
M1 起用 `--dump-sim-data`（卡牌类 + 核心规则类及其引用到的蓝图类：属性布局、类默认对象、函数签名与字节码、原生函数签名、结构体布局；格式见 DATA_FORMATS.md 第 3 节）。
复现：`python app_cpp/tools/sim_api_survey.py app_cpp/live/card_data.json <funcs 目录>`（用法见脚本开头）。

### 1.1 卡牌逻辑全部在蓝图字节码里

- 2019 个卡牌类，1709 个带函数，共 5587 个函数，约 2 MB 字节码（每张卡中位数约 800 字节）。`tools/kismet.py` 能反汇编其中 5586 个，
  唯一失败的是一个不认识的操作码 0xB3。
- 函数都是事件钩子：`OnPlayedFromHand`（993 张）、`CanPlayFromHand`（439）、`OnEndOfTurn`（188）、`OnStartOfTurn`（155）、
  `GetPlayFromHandDamage`（129）、`OnOtherCardPlayedFromHand`（129）、`OnEnterPlay`（92）、`OnDestroyed`（78）……
- 卡牌逻辑调用 268 个游戏接口（不算卡牌自己的函数和 UE 通用库）。按使用卡数排序，实现前 N 个后，用到的接口已全部实现的卡：

  | 前 N 个接口 | 10 | 20 | 40 | 60 | 80 | 100 | 150 | 200 | 268 |
  | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
  | 卡数（/1709） | 73 | 249 | 458 | 661 | 859 | 1054 | 1402 | 1633 | 1709 |

### 1.2 游戏接口大多也是蓝图，原生部分很薄

| 实现方式 | 接口数 | 内容 |
| --- | --- | --- |
| 蓝图（`BP_CardFunctions_C` 等，可以解释执行） | 171 | 伤害、攻防增减、生成、抽牌、摧毁、关键字增减、费用 / 费用槽、前线移动…… |
| 原生 C++（`BaseCardObject`） | 75 | `IsUnit` / `IsTank` / `IsLocatedOnBoard` / `getTotalDefense` / `GetOppositeSide` 等判断与取值 |
| 原生 C++（`FunctionLibrary`） | 7 | `EnumCompareFaction` / `EnumCompareSide` / `GetStaticCard` 等 |
| 没找到 | 15 | 多是卡牌自己的辅助函数，每个只有 1 张卡用到 |

核心类的规模（`--diag-script` 列出的函数数 / 字节码总量）：

| 类 | 函数 | 字节码 | 例 |
| --- | --- | --- | --- |
| `BP_CardFunctions_C` | 295 | 约 300 KB | `AttackCard` / `ExecuteAttackCard`（各约 4.8 KB）、`MoveCardToFrontline`、`UpdateFrontlineIfNeeded`、`ChangeKreditsBySide`、`ExecuteOnAfterAttackEvents` |
| `BP_Logic_C` | 182 | 约 120 KB | `StartTurnBySide`、`DecrementPinnedTurnsEndTurn`、`RunStartOfGameEffects` |
| `BP_GameState_Battle_C` | 96 | — | 费用槽、前线归属、前线人数限制 |
| `BaseCardObject` | 261 | 0（全部原生） | 卡牌钩子的基类实现与判断函数 |

核心蓝图再往下调用的原生函数：`kardsGameState` 约 10 个（读写费用和费用槽、取对方）、`CombatHelperFunctions` 约 5 个、
`BlueprintJsonLibrary` 约 15 个（卡牌自定义计数 `customJson`），加上 UE 通用库（`KismetMathLibrary` / `KismetArrayLibrary` /
`KismetStringLibrary` 等，约 80 个，大多一两行）。其余是界面和动画（`Notify*`、窗口控件、`AddMoveToPlayerMoveQueue`、`GameplayStatics`
找 Actor），模拟器里写成空函数。

### 1.3 对局是确定性的（强证据）

1. 动作流里对方的操作只有操作本身、没有结算结果（README“对局记录”`action`），客户端却能算出正确的伤害和消灭：**规则在客户端运行**。
2. 随机用的是带种子的随机流 `RandomIntFromRangeWithStream`（25 张卡），另有 `ResyncMatch`、`StartEvaluatingActionsForReconnect`
   这类“重放动作流重建局面”的接口。
3. 实测（B-052，2026-11-16 战斗代码一局）：游戏重连后换了新的对局对象，**1.3 秒内只靠动作流把第 14～37 回合重建出来**；
   重建前后的战斗日志（186 条）和动作流（235 条）同序号的条目完全一致。

结论：游戏本身就是“动作流 → 局面”的确定性模拟器。按游戏字节码搭的模拟器，理论上可以逐步复现真实对局。

### 1.4 随机数：按对局编号播种的随机流（M1，2026-11-19）

- 开局时 `BP_OnlineMatch_C` 的事件图调用 `BP_CardFunctions_C.SetRandomStreamByMatchID(match.match_id)`：
  `cardsRandomStream = MakeRandomStream(MatchID)`，并把它复制一份给 `encryptionStream`（加密用，与卡牌随机无关）。
- 卡牌的全部随机（`GetRandomCard` 182 处、`GiveRandomCombatKeyword`、`DiscardRandomCardFromHand`、`ShuffleDeckBySide` 等）
  都从 `cardsRandomStream` 取：`RandomIntFromRangeWithStream(min, max)` 先取 `RandRange(1, 10)` 次数 N，空取 N 次 `RandRange(0, 1)`，
  再取 `RandRange(min, max)`；洗牌用 `Array_ShuffleFromStream`。`SetRandomStreamWithActionID` 在这个版本里是空函数。
- 实测（一局完整对局，每秒采样 `cardsRandomStream`）：`InitialSeed` = `match.match_id`（1346269535），
  其后每个 `Seed` 都恰好落在 UE `FRandomStream` 的线性同余序列上（`Seed = Seed × 196314165 + 907633515`，全局第 4 → 293 步）。
- 对局记录 header 已有 `match_id`，所以**重放时随机结果可以按种子逐步复现**，前提是取数顺序与游戏完全一致（包括上面的空取）。
  `RandRange` 到具体结果的换算（`FRandomStream::RandHelper`）还没拿真实随机效果对过，留给 M1 的重放校验。
- 种子按第 0 节处理：只用于离线重放，不进记牌器任何输出（它连同牌库内容能推出抽牌顺序）。

### 1.5 延迟节点只在流程控制里（M1，2026-11-19）

卡牌类与 `BP_CardFunctions_C` 的字节码里没有 `Delay` / `DelayUntilNextTick` 等延迟（latent）调用；
`Delay` 只出现在 `BP_OnlineMatch_C` / `BP_Logic_C` 的事件图里（等动画队列、等会话、界面计时、AI 出牌间隔）。
模拟器直接按动作调用 `ReceiveActionX*` / `Handle*` 这一层，卡牌效果同步执行，虚拟机不需要支持“暂停后继续”。

### 1.6 原生函数的实际语义（M1，2026-11-19 反汇编，game_build eecda7efaba911a6）

方法：`python app_cpp/tools/native_disasm.py <sim_data.json> <类> [函数…]`（游戏运行中；UFunction 原生入口 @+0xD8 是参数解析 thunk，
实现体是 thunk 调用的非共用函数），对象偏移标成属性名、rip 相对地址的字符串常量读出。实现在 `sim/kards_sim/card_natives.py`。

- **攻防与费用加密存放**：攻击 / 攻击加成 / **防御（= 当前血量）** / 费用 / 费用加成都在 `BaseCardObject` 尾部（0x55C 起，反射里没有），
  值 = `(明文 × key1 + key2) ^ 对象密钥`，另有校验和，校验失败经 `cardFunction` 上报。蓝图只用 `getAndDecrypt*` /
  `setAndEncrypt*(值, key1, key2, FrameCount)` 读写（`provideKeysAndFrameCount` 给 key）。`CreateCardObject` 里 `InitializeEncryption` 初始化；
  未初始化时读出攻击 -100、防御 / 费用 100。`getTotalAttack` / `getTotalKreditCost` = clamp(值 + 加成, 0, 99)，`getTotalDefense` = clamp(防御, 0, 99)，
  `IsDamaged` = 防御 < `maxDefense`。记牌器一直没找到的“当前血量”就是这个加密防御。
- **类型判断不读 `Type`**：比较 `hash("1939_" + 类型名) ^ 对象密钥` 与加密存放的类型；等价于按 `Type` 判断。`IsUnit` = {3..10}、
  `IsGroundUnit` = {3,6,7,8,9,10}、`IsAirUnit` = {4,5}；`IsTank` / `IsInfantry` / `IsArtillery` / `IsFighter` / `IsBomber` 另认
  `customName1`（`;` 分隔、不区分大小写）里的 `isAlsoTank` 等。
- **关键字**：`getHasGuard` 等 = 卡面布尔字段，或 `receivedAbilitiesFromCards["guard"]` 的给予者数组非空（键：guard / blitz / ambush / alpine /
  fury / shock / smokescreen / immune）。`IsVeteran` 看 `customJson` 的 `veteran` 键（参数为假且被压制时为假）。
- **牌区**：`IsLocatedOnBoard` = Location ∈ {5,6,7}，手牌 {3,4}，牌库 {1,2}。`GetOppositeSide` 1↔2。
- **`kardsGameState`**：双方费用 / 费用槽各自加密（同上）；本地方 / 对方 / 行动方各一个字节（+0x38C / +0x38D / +0x38E）。
  `BaseCardObject.IsSideActive` / `IsOwnedByClientSide` 经 `cardFunction` 调蓝图 `GetPlayingSide` / `GetClientSide`。
- 战役专用的 `Campaign*` 在天梯里用不到，按空函数处理。没核对的：`ShouldGotchaTrigger`、`HasBond`、`getMaxPossibleKredits` 的值（暂按 12）。

### 1.7 对局对象与动作处理路径（M1，2026-11-19 反汇编）

- **对象互相查找**：`UtilityFunctions_C.GetCardFunctions` / `GetOnlineMatch` 用 `GetAllActorsOfClass` 取第一个实例；`GetGameState` 是引擎的
  `GameplayStatics.GetGameState`（`BP_GameState_Battle_C`）；`GetLogic` 是 GameMode（`BP_Logic_C`）；`GetMatch` = `MatchController.match`。
  模拟器只要提供一个“世界”，按类放好这几个对象。
- **开局牌库顺序由服务器给**：`StartingMatchData.deck_left/right` 逐张 `CreateCardObject(名字, id, 牌库位置, side, locationNumber, …)` +
  `GameStateRef.AddCardToDeckBySide`，客户端不洗。重放时牌库顺序用研究记录里的。
- **每条动作**（`ExecuteUbergraph_BP_OnlineMatch`：`SetRandomStreamWithActionID`（空函数）→ 按 `XActionNameCompactToFull` 后的类型分派）：
  `ExecuteXActionsWithLocalSubActions` = `MatchController.bUseLocalSubActions || 动作.player_id == 我方玩家 id`。
  - 我方动作：`OpponentActionsPlayCard` / `…AttackCard` / `…MoveCardToLine` / `…StartTurn` / `…EndTurn` / `…HandTargetSelected` /
    `…CardToDrawSelected` / `…StartGame`（名字有误导，是“本地执行”）：解析参数 → 调规则（`PlayCardFromHand`、`Logic.StartTurnBySide`、
    `ExecuteEndOfTurnEvents` + `Logic.SwitchPlayingSide` + `GameStateRef.IncrementTurnNumber` …）→ 生成子动作 → `DoSubActions`。
    记录里我方动作的子动作就是客户端当时这样生成的，可以拿来逐条比对。
  - 对方动作：`ReceiveActionXAction*(参数, 子动作, …)`；服务器下发的对方动作不带子动作，结果也由客户端本地算（对方回合的随机取数发生在这里）。
  - `ActionNewDeck` → `ReceiveActionNewDeck`，`ActionEndMatch` → `ReceiveActionEndMatch`。
- 现状（`sim/kards_sim/world.py`）：建出上述对象并按属性类型互连、按 `match_id` 播种，用游戏自己的 `CreateCardObject` 字节码按研究记录的局面建卡
  （第三局开局 80 张，建卡路径上没有缺失的原生函数）。
- **重放（`sim/kards_sim/replay.py`，`sim/tools/replay_run.py`）**：线上对局里 `MatchController.bUseLocalSubActions` 实测为 true（类默认值 false），
  所以双方动作都走本地执行路径（`OpponentActions*`）。起点取第一条真实动作之前的最后一条局面（研究记录的第一条局面可能在调度换牌之前），
  回合数照抄，缩写动作名用导出的 `XActionNamesFullToCompact` 换算。**2026-11-19 第三局（1346295327）前 20 条动作（约 10 回合：抽牌、
  出牌、移动、升老兵、手牌目标选择）之后逐张卡与记录一致**；整局能跑完，第一处分歧在 #21 攻击：
  卡牌事件 `OnCardDealDamage_ModifyDamageDealt` 没有蓝图覆盖时要走 `BaseCardObject` 的原生默认实现（BlueprintNativeEvent，应原样返回伤害），
  模拟器里还没有。
- **2026-11-19 进展：第三局（88 条动作）、第五局（66 条）整局零分歧**，包括全部随机事件（随机生成、随机弃牌）；第一局对到 #42、第二局对到 #14、
  第四局对到 #46。补上的关键点：
  - **BlueprintNativeEvent 默认实现**：`--dump-sim-data` 导出原生类的函数表（签名 + UFunction 地址），`native_disasm.py` 经虚表取
    `_Implementation` 反汇编。`BaseCardObject` 的 24 个里，`OnCardDealDamage_ModifyDamageDealt` 原样返回伤害、`OnOtherCardAttackSwitchTarget`
    目标不变、`OnBeforeOtherCardGainDefense` 加值不变、`CanPlayFromHand` / `CanBeTargetted` 等默认为真，其余输出清零。
    纯蓝图事件（无 FUNC_Native）没覆盖时什么也不做。
  - **卡牌映射的遍历顺序决定随机选牌的候选顺序**（`GetAllCards` → `GetRandomCard` 按下标取）。开局建卡顺序（`HandleStartingData`）：
    左方起手手牌 → 右方起手手牌 → 左方总部 → 右方总部 → 左方牌库 → 右方牌库，各按服务器给的数组顺序；取研究记录最早的局面（调度前）。
  - **调度换牌模型**（不进动作流）：换出的牌回牌库，换进的是调度前牌库顶同样数量的牌，占用换出那几张的位置号（五局十个样本全部符合）；
    换哪几张取记录里第一次有牌从手牌回到牌库的局面，调度后的牌库顺序也取那条局面。
  - 总部要 `SetLocationCardBySide`；动作参数里的卡名用两字母卡组代码标识（`CardLibrary.TryGetCardTypeFromDeckCode`）。完整表是 `CardLibrary`
    实例 +0x5B0 的 `TMap<FString, FString>`（2483 项，含局内衍生的变体卡），`tools/dump_deck_codes.py` 从游戏读出到 `live/deck_codes.json`；
    没有时退回 `data/import_ids.json`（1629 项，缺变体卡）。
  - 通知器（`U_CardFunctionsNotifier_C`）经接口属性 `OnlineMatchReceiver` / `BP_Logic_Receiver` 把子动作交给 OnlineMatch / Logic，世界要连上；
    静态卡库要在开局执行 `BP_Logic_C.LoadAllStaticCards`（`CardsClassList` 用导出的全部 `card_*` 类构造），候选池（`GetAllActiveStaticCards`）靠它；
    `SortCardsByName` = 按 FName（不区分大小写）升序。
- **2026-11-19 五局现状**：第三、四、五局整局零分歧（第四局随机流也全程一致）；第一局对到 #42；第二局对到 #59，随机流从 #2 起少 5 步。
- **2026-11-26 进展：第一、三、四、五局整局零分歧**（`sim/tests` 的整局重放用例覆盖这四局），补上的点：
  - **调度后重编牌库位置号**：`BP_OnlineMatch_C.HandleMulliganResponse` 把服务器给的新牌库逐张设 `locationNumber = 数组下标`，换进手牌的牌用
    服务器给的 `location_number`；之后重洗牌库（`ZActionNewDeck`）不再改位置号。手牌已满时从牌库直接进弃牌堆的牌（`BP_Deck_C` 抽牌动画里
    `DiscardOnDrawingWithFullHands`）带的就是这个位置号。第一局 #43 的分歧即此。
  - **我方选手牌目标走界面层路径**：我方的 `XActionHandTargetSelected` 在客户端由 `BP_PlayerMoves_C` 执行（`ExecuteUbergraph_BP_PlayerMoves` @8750 起：
    `CreateAction_HandTargetSelected_Start` → `OnHandTargetSelected` → `HandleExtraPlayTriggersAfterSelectHandCard` → `AddSubActionHandTargetSelected` →
    `AfterWaitCardPlayFromHand` → `ExecuteAutoPlayCards` → `CreateAction_HandTargetSelected_End`），比 `OpponentActionsHandTargetSelected` 多
    `HandleExtraPlayTriggersAfterSelectHandCard`：B-26 掠夺者（“友方非指向部署触发两次”，`OnDeploymentEffectTriggered` 返回 `TriggerMultiple = 1`）
    遇到要选手牌目标的部署（`waitWithOnOtherCardPlayedUntilHandTargetSelected`，如霹雳师）时，`CardPlayedFromHand` 只 `SetExtraPlayTriggers(n)`、
    执行一次部署，选完目标后在这里补上欠着的那次。重放里我方这类动作照界面层路径执行（`Replayer.player_hand_target`）；其余动作类型
    走 `OpponentActions*` 与记录一致。第一局 #66 的分歧即此。
  - **界面预览卡**：动作停在“从几张里选一张生成”（最后一条子动作 `ZActionSelectCardToDrawPending`）时，界面为候选建的预览卡会短暂出现在
    记录的局面里（`CardCreatedForChooseToSpawn`），选完消失；比对时不算分歧（`Replayer.choice_previews`）。第四局 #55 即此。
  - **卡池轮换计划**（第二局）：`IsCardReserved` 先在会话 `BP_KardsSession_C.cards_reserve_changes`（`{activation_date, to_be_reserved, coming_back}`）里
    取服务器时间（`server_time_on_logon` + 游戏运行秒数）之前最近一次生效、含这张卡的轮换，没命中才看卡面 `isReserved`；禁用卡
    `BP_Logic_C.blacklistedCards` 开局时由 `cards_blacklist` 抄来。`--dump-sim-data` 的 `session` 段与研究记录 header 的 `session` 字段导出这三项
    （`Reader::sim_session_json`），`World.set_session` 装进模拟器（服务器时间取 header 的 `unix_ms`）。
  - **服务器配置**（第二局 #2 的真正原因）：开发候选池过 `GetAllActiveStaticCards` 的卡组系列过滤，系列 21（大洋洲风暴）要
    `isCardSetConfigActive`，读 `ConfigSubsystem` 里服务器下发的 `oceania_storm_date`（MAINTENANCE.md“服务器配置”）。模拟器原来读不到，
    PAMS 的“花费不大于 4 的英国指令”候选池少了该系列的 5 张，`Array_ShuffleFromStream` 每个元素消耗一步，随机流因此少 5 步。
    `--dump-sim-data` / 研究记录 header 的 `server_config` 导出整份配置（`Reader::sim_config_json`），`World.set_server_config` 装进占位的
    `ConfigSubsystem` 对象，`ConfigSubsystem.Get*` 按 JSON 取值。另外导出的传递闭包原来不跟随字节码里引用的类默认对象
    （`obj(Default__X_C).F()`），漏掉了 `DeckAndCollectionUtilityFunctions_C` 等 15 个蓝图函数库，现已补上（多 39 个类）。
  - **2026-11-26 五局整局零分歧**（随机流全程一致）。2026-11-19 的研究记录 header 里没有会话数据与服务器配置，用的是 2026-11-26 登录状态下的导出
    （同一游戏版本：两份导出的 9067 个函数解码后逐条相同、类默认值相同）；之后录的研究记录 header 自带对局当时的两份数据。
- **费用（2026-11-26，研究记录重放加了费用比对后发现）**：① 开局双方费用 / 费用槽要先设成 0（游戏由开局数据设，没设时原生读出 -100），
  否则一直少 1；② 出牌扣费在 `BP_CardFunctions_C.PayCardCost`，先判 `ErrorText` 为空文本才扣——模拟器的 `EqualEqual_TextText` 原来恒为假，
  出牌从不扣费；③ `kardsGameState.getMaxPossibleKredits` 返回 GameState +0x338，类默认值 24（回合开始自然增长到 `MaxKreditsConst` 12 为止，
  效果最多到 24），原来按 12。`Replayer.diff_kredits` 用我方子动作的 `ChangeKredits.newKredits` 比对，五局全部一致。
- **客户端只维护自己的单位**：`BP_Logic_C.DoOnStartOfTurn` 只给 `IsOwnedByClientSide` 的单位重置攻击 / 行动次数，对方单位的次数在本地客户端不准
  （以服务器动作为准）；对方的连续开发（英国太平洋舰队第二次）也不在本地建待选（`IsSideActive` 只对本地方为真）。
- **待选队列**：界面层提交选牌时 `resolveSelectCardToDrawPendingQueue` 移除队首（本地执行路径没有这步，重放在选牌动作后补上，只在队首正是这张来源卡时）。

### 1.8 自我对局接口（M3 基础，2026-11-26，`sim/kards_sim/game.py`）

`Game(prog, 左方卡组, 右方卡组, seed)`：每方总部 + 39 张，牌库按 seed 洗，先手起手 4 张、后手 5 张，不调度。`legal_actions()` 全部用游戏的判断函数：
出牌 `BP_Logic_C.CanPlayCardFromHand`，要选目标的牌（`selectTargetOnPlayedFromHand`，418 张）用 `cardsCheckFunctions_C.CanSelectAsTarget`，
攻击 `cardsCheckFunctions_C.CanAttack`，移动按 `CanCardDoAnything` 的条件；待选（开发 / 预报选牌、选手牌目标）时只给对应的选择。
判断函数以 `Logic.mySide` 为视角，执行时也把本地客户端（`SetupSidesInBattle` + `mySide`）切到行动方，相当于双方各用自己的客户端。
`step(动作)` 执行（回合结束自动开始下一回合），返回胜方。`game.legal_for(重放对象, side)` 对研究记录 / 对局记录的重放也能枚举。

校验：`sim/tools/legal_check.py` 在五局研究记录上检查本地玩家的 154 条真实动作全部在当时的合法动作里（指令牌与移动的位置号不比：
指令的位置号是弃牌堆位置，移动的位置号客户端不受前线张数限制）。随机对随机能下完整局（约 30 秒一局，还没优化）。

### 1.9 性能（B-081，2026-11-26）

先在 Python 里优化（结论：解释器还有余量，暂不移植 C++ / Rust）。随机对随机一局约 80～100 条动作：**45 秒 → 7～9 秒**（每条动作约 85 ms），
对局深拷贝 `Game.fork()` 0.24 秒 → 约 30 ms；22 份普通记录批量重放 10 分钟以上 → 约 2 分钟。改动全部保持结果逐条一致
（`sim/tools/perf_check.py --compare` 对照关掉快速实现的结果；22 份记录的 `record_all.py` 汇总与优化前完全相同）。

- **写时复制**（`vm.py` VM 类说明）：值语义原来是每次赋值 / 传参都深拷贝，静态卡库（约 2000 张）与全场卡表一局被拷几百万次，
  占解释时间一半。现在容器共享，只在写数组元素 / 结构体成员时把沿途父容器换成浅拷贝；原生函数按引用收到的结构体先浅拷贝
  （随机流会被就地推进）。约定：存进变量 / 属性的容器不就地修改（原生函数建新容器写回）。
- **继承判断 / 按类找对象**：`ClassInfo.isa` 用祖先名集合；`GetAllActorsOfClass` 等走 `VM.actors_of` 增量索引（world 只追加）。
- **符号缓存**：静态调用的函数解析、对象常量、原生函数表查找按符号缓存。
- **热点纯查询函数的原生实现**（`fast.py`）：`GetAllCardInBattle`、`FetchCardsByLocation`（蓝图循环里每一步都重新取一次全场卡表，
  一局 40 多万次）、`FetchCardsByLocationSorted`、`GetAllCardsOnBoard`、`GetDSession`，语义逐条对照反汇编；`KARDS_SIM_NO_FAST=1` 关掉。
- **fork**：静态卡库在对局里只读（4 局随机对局前后逐字段比对不变），深拷贝时共用；`UObj.__deepcopy__` 绕开 copyreg。

剩下的开销主要是 `eval` / `do_call` 的逐节点分派。下一步可选：把字节码预编译成 Python 闭包（预计再快 2～3 倍），
或给更多热点函数（`CanCardDoAnything`、`getActiveEffects` 等）加快速实现；MCTS 每步几百次模拟仍需要移植，等 M3 基线定了再定。

## 2. 路线

**选定：核心规则和卡牌效果都交给字节码虚拟机解释执行，手写的只有虚拟机和薄薄一层原生函数。**

| 路线 | 做法 | 结论 |
| --- | --- | --- |
| A 全部手写 | 回合、战斗、前线、费用和每张卡的效果都手写 | 1700 张卡写不完，每次平衡更新都要手动跟。不选 |
| B / C 解释执行 | 字节码虚拟机 + 原生函数表；必要时个别卡手写覆盖 | 1.2 节说明核心规则也在蓝图里，原生部分约 100 个函数 + 约 80 个通用库函数。**选这条** |

组件：

```
sim/
├─ data      读 --dump-card-data 导出（类默认对象 + 字节码 + 符号表）；需要扩展到核心类（见 M1）
├─ vm        Kismet 字节码解释器（复用 / 移植 tools/kismet.py 的反汇编）、对象与属性模型、委托 / 事件派发
├─ natives   原生函数表：BaseCardObject 判断与取值、kardsGameState、CombatHelperFunctions、JSON 库、UE 通用库；界面调用为空函数
├─ state     局面：双方牌区、卡牌实例（攻防 / 伤害 / 行动次数 / 关键字 / customJson）、费用与费用槽、前线归属、
│            实例 id 计数（沿用游戏规则：回合 × 1000 + 本回合序号）
├─ rng       随机源接口：重放模式从记录读结果（或按种子复现），自我对局模式采样
├─ observe   观测过滤：完整局面 → 某一方看得到的信息（思路同记牌器的 make_tracker_view），智能体只拿过滤后的观测
└─ replay    重放校验：读 live/matches/*.jsonl，逐动作 / 逐回合比对（第 3 节）
```

语言：原型用 Python（直接复用 `tools/kismet.py`），跑通 M2 后按性能需要移植到 C++ 或 Rust。
自我对局需要每秒几百到上千局，届时局面用定长数组，常用卡的字节码可预编译成闭包。

## 3. 重放校验（用对局记录当测试依据）

依赖的记录字段（B-048～B-052）：

- `state`：每回合开始的完整可见局面（双方场上单位攻防血量、我方手牌与费用、各类张数、指挥点）。
- `action`：整局的玩家操作；我方操作带服务器结算的子动作（`ChangeKredits` / `DamageCard` / `AttackCard` / `DrawCardFromDeck` ……）。
- `header`：`game_build` / `card_data`（按版本筛选记录）、`mode`（按模式筛选）。

做法：

1. 用第 N 回合的 `state` 初始化模拟器；对方手牌里没见过的牌先留空，本回合打出时再填进去。
2. 依次喂入这一回合的 `action`；随机结果先从子动作和 `move` 事件里取。
3. 每个我方动作结算后与子动作比对（伤害、消灭、费用变化）；回合结束后与第 N+1 回合的 `state` 比对。
4. 第一次分歧时记下涉及的卡和钩子，按卡汇总失败排行。

指标：**动作级一致率**、**回合级一致率**、**按卡覆盖率**。修复顺序按失败排行（先修出场多、错得多的卡）。

已知的记录局限：

- `state` 里的费用：约 87% 的快照估算与界面一致；第 1 回合（调度期间界面值不可靠）和界面补满动画超过 5 秒时不一致，
  界面后来显示的值可能多出加费效果。比对费用时以子动作 `ChangeKredits` 为准。
- 对方攻击未摧毁的单位时目标为 null（游戏不给），只能靠 `hp` 事件的 `by_id` 补。
- 中途接入或记牌器重启的局，接入前没有 `state`。

### 3.1 用普通对局记录重放（2026-11-26，`sim/kards_sim/record_replay.py`）

对局记录只有可见信息，研究记录才有的隐藏部分按“和观察一致”补齐（确定化），只比对可见局面。
`record.py` 把记录的 `action` 还原成原始动作（键位见该文件开头；五局研究记录对照：393 条一致，剩下 5 条都是对方的隐藏选择）。
确定化与推断（细节见 `record_replay.py` 开头）：

- 卡名：记录里出现过的 (id, 卡名)，其余按卡组清单补（我方 = 开局手牌 + `header.me.deck`，对方 = `opp_deck`）；开局卡每方 40 个 id，从总部 id 起连续。
  同一套我方卡组在不同对局里 id ↔ 卡名的对应相同（按卡组定义顺序分配），对方的没有规律。
- 牌库顺序：我方按抽到的先后，每条动作前把这条动作要抽的挪到牌库顶；对方按第一次露面排。对方普通抽牌不带 id，带 id 抽到手里的
  是按卡名找牌 / 自己抽自己（“在第四回合抽取”），开局放牌库底、动作前挪到这条动作的普通抽牌之后（张数由 `opp_hidden.deck_delta` 推出）；
  手牌满进弃牌堆的（`discard_from_deck`）是普通抽牌，挪到牌库顶。对方出牌时那张不在模拟器手牌里就和一张之后不露面的手牌对调（repairs）。
- 推断（`search_order`，反复重放）：建卡顺序（= 随机选牌的候选顺序，跟着调度前的牌库顺序走，隐藏）在第一处“同方同区记录有 X、模拟器有 Y”
  或“打出的单位攻防与记录不同”的分歧上对调；对方牌库张数比记录少（模拟器多抽，如按卡名找到一张早被抽走没露面的牌）就把那张放进开局手牌。
  随机取数的步数与候选顺序无关，随机流不受影响。
- 回合开始 / 结束的归属按回合奇偶 + `header.first`：2026-11-26 之前的记录 `side` 在对方超时 / 掉线的回合里会错标成我方（B-080，之后的记录已修正）。
- 卡池轮换计划与服务器配置：记录 header 有 `session` / `server_config`（B-082 起）就用对局当时的，否则用 `sim_data.json` 里的。

工具：`sim/tools/record_run.py <记录>`（一局）、`sim/tools/record_all.py`（批量；只跑 schema 3、有 `match_id`、同游戏版本、
从第 1 回合记起且有 `opp_deck` 的记录——2026-11-17 晚之前的记录没有 `match_id`，拿不到随机流种子）。

2026-11-26 结果：与研究记录配对的五局全部整局一致；22 份可重放记录里 10 份整局一致，回合开始局面 232 / 334 一致。
同日 M2 修完后（3.2 节）：原来的 22 份里 **19 份整局一致**；加上当天新打的 2 份经典模式记录共 24 份，比对点 332 / 414 一致
（比对点含回合开始局面，以及打出单位的攻防、我方每条动作的抽牌 / 压制目标、每条动作的伤害与摧毁对不上时的那条动作）。
剩下的：161202 第 12 回合我方“抵抗”随机压制的目标不同（候选顺序与记录一致，疑似随机流此前已错开，待查）、162726 第 7 回合生成牌的卡名；
原来的三局：104635 第 15 回合“暴雨”随机分配防御（对调建卡顺序无效，疑似更早的随机取数次数不同）；160041 沙利文兄弟号
“牌库顶的单位 +1+1 再抽一张”要同时反推两处对方牌库顺序（一次只对调一对的搜索找不到）；163207 第 19 回合对方总部防御。

### 3.2 M2 全卡覆盖（2026-11-26）

- `sim/tools/card_sweep.py`：每张卡（总部除外，1839 张）从合成基准局面深拷贝后放进手牌，按每种目标打出、处理待选、被攻击、攻击 / 移动、过四个回合；
  收集异常（带字节码调用链）、运行时缺的原生函数、空上下文调用。全量结果：0 异常，缺的只剩平台 / 存档类函数（已按空函数处理）。
- 反汇编补齐（`card_natives.py` 末段）：`HasCantAttack` / `HasCantAttackType` / `HasCantBeAttackedBy`（customName1 属性或别的卡给予的同名能力）、
  `HasIntel`（cipher &gt; 0）、`HasCampaignUpgrade`、`SortCardsByLocationNumber`（原地升序）、`GetFactionEnum`、`GetStatic*`、`CopyData`（几乎全部字段）、
  阵营效果 `ApplyGameplayEffect` 等、GameplayTag 库、`GetEnumeratorValueFromIndex`、集合与字符串零散函数。
- 普通记录重放的推断修复（`record.py` / `record_replay.py`）：对方选牌是效果类选择（选中的牌生成后进弃牌堆）时补键 3；对方选中的牌取同一时刻公开的
  `move created`；手牌满烧牌时模拟器烧错的牌与记录的对调（`_fix_opp_burn`）；对方抉择牌在深拷贝上逐项试，取生成的牌与记录一致的下标（`_choose_one_index`）；
  同一方场上多张攻防不对时两两对调建卡顺序（随机分配的候选顺序）。实验确认这些局里随机流是同步的，分歧都来自隐藏顺序 / 选择。
- 同日继续（结果见 3.1 节末）：
  - **集合的遍历顺序**：UE 的 TSet 按稀疏数组下标遍历（插入顺序，删除留空位、后加入的先填最近空出的位置），Python 的 set 按哈希排序。
    触发顺序（`FetchAllCardsWithEventTrigger` 取 `CardFunctionTriggers` 的整数集合 `Set_ToArray`）、随机候选（`GiveRandomCombatKeyword`）
    都取它。虚拟机里的集合改成 `vm.USet`（两张薄雾同一回合开始各给一张天气牌，顺序因此反过）。映射（TMap）删除后再加的顺序同理，还没改（没见到影响）。
  - **我方抽牌按子动作的先后**：move 事件的先后不一定对（抽到即打出的“抵抗”会先记后抽的那张）；子动作里的抽牌也算记录的抽牌
    （move 可能排在下一条动作之后）。每条动作之后比对我方从牌库拿走的牌，不同时（按条件随机找牌，如阿拉多 Ar 196“随机抽一张命令”）
    把这对交给建卡顺序推断。
  - **对方手牌位置**（`_infer_hand_position`）：“打出时是手牌最左 / 最右”（`SetRightLeftMostWhenPlayed`：位置号 0 / 最大）效果不同的牌
    （第 44 特混舰队最左时 3 点伤害，否则 2 点）在深拷贝上试放最左 / 最右 / 中间，取防御变化与摧毁和记录一致的。确定化的对方手牌
    按第一次露面排，出的总是位置号最小的那张，所以不推断时一律当成“最左”。
  - 对方选牌的候选可能有空位（汉普郡团第一项为空）：取第一张有效候选，选项下标跟着对上；待选本地不建时在深拷贝上调用来源卡的
    `GetChooseSpawnCards` 取一张。动作缺卡名（对方回合开始生成的牌）时取别的事件里的卡名。
  - 随机分配的单位攻防不对时也和本方总部对调建卡顺序试（总部防御不参与比对）；对方打出的单位攻防不对时也试对调两张的初始牌库位置
    （`deck_swaps`）。修了深拷贝试算复用 memo 的问题（第二次试算拿到第一次改过的对象）。
  - 每条动作之后再比对伤害与摧毁（记录的 hp / move destroyed；不看总部与加防御）和我方子动作 `PinUnit` 的压制目标：
    记录里是 X、模拟器打到 / 压制的是 Y 时交给建卡顺序推断（随机选目标，如雷暴“随机一个敌方单位 5 点伤害”）。
  - **UE 的零值语义**：读空对象的属性（Accessed None）给该属性类型的零值（`VM.prop_zero`，如 `targetCard.CardID` → 0），
    `Array_Get` 越界、`Map_Find` 找不到时输出初始化成零值（原来都给 None，后面比较就报错）。
  - `card_sweep.py` 也有复用 memo 的问题：原来第二张卡起都在同一份（被前面的卡改过的）局面上跑。修好后重扫 1839 张：
    只剩大规模部署（`card_event_mass_deployment`）死循环——它查的数据表 `kreditCombinationsUSUnits`（各费用的单位组合）导出里没有，
    要 `--dump-sim-data` 补导数据表。

### 3.3 新记录与随机流校验（2026-11-26 晚）

当天新打的经典模式记录（175025、180106）暴露出几类之前没比对过的可见信息，补上后（`record_replay.py`）：

- **离开我方手牌的牌**（`_check_my_hand_out`）：对方“军情五处”把我方一张随机手牌洗回牌库，候选顺序跟着建卡顺序。记录里的
  `to_deck` move 会晚一条动作才写（排在对方回合结束之后），所以用相邻两条动作的窗口比，记录走了 X、模拟器走了 Y 时交给建卡顺序推断。
- **我方生成的牌**（`_check_my_created`，子动作 `CreateNonVisualCard`）：“巨人计算机”是“复制**对方牌库**里 3 张随机命令”，
  候选按对方牌库数组顺序（`GetDeckBySide`），而对方没露面的牌的卡名 / 位置是确定化瞎排的。卡名不对时把对方牌库里叫记录卡名的
  X 与叫模拟器卡名的 Y 对调初始牌库位置（`deck_swaps`）。175025 从 12 / 35 → 27 / 29，162726 整局一致。
- **我方洗牌结果**（`_DeckHook`）：我方子动作 `NewDeck` 带洗牌后的完整牌库顺序（`shuffle: 1`）；生成进牌库的那种（`deckSpawn`，
  `SpawnCardInDeckBySide` → `AddCardToDeckBySide`，不经洗牌）给的是洗牌前的顺序。模拟器洗我方牌库前先按后者摆成真实顺序、
  `SetDeckBySide` 时换成记录的洗牌结果（之后随机选牌库里的牌、牌库顶效果的候选就是真的）。洗牌前顺序已知时模拟器自己洗出的顺序
  应与记录相同，这是**随机流是否同步的严格检验**（`shuffle_checks`，`record_run.py` 打出）：四局经典记录里这类洗牌全部一致，
  只有 175025 的 #156 不一致（之前已错开）。
- **我方开发 / 选牌的候选项**（`_check_my_options`，子动作 `SelectCardToDrawPending`）：只做诊断（`option_diffs`，不进比对结果，
  否则第一处分歧停在推断修不了的地方，挡住后面的搜索）。26 份记录里两类对不上：
  1. 天气牌“从同等级的几个变体里随机选一个”（`card_event_storm1_gale_C.GetChooseSpawnCards`：轻 / 中 / 重三组各
     `RandomIntFromRangeWithStream` 取一张），标准模式里也有，选中的变体编号不同（雷暴 2 / 3 之类）；
  2. 经典模式的“警察辅助信使队”（英国、花费不大于 4 的指令，`Array_ShuffleFromStream` 后取前 3）**一次都没对上**。161202 的 #4
     是该局第一次随机事件，模拟器随机流还在初始种子上；按初始种子算出的三个原始下标里，“观察员部队”排在“东南亚司令部”之后，
     任何按卡名排序的候选池都做不到；而同一局 #29 的洗牌又一致（总消耗一致）。可能是开局前游戏已取过随机数且之后模拟器补上了等量，
     或经典模式下候选列表的顺序不同。180106 #38“海上入侵”（随机两个攻击力合计 6 的美国步兵）同理对不上，模拟器在 #9 到 #38 之间
     没有取随机数。
- 两类都要逐步的随机流数据才能定位：下一步录一局经典模式（英国卡组带“警察辅助信使队”）和一局带天气牌的研究记录（`--diag-sim-trace`）。
  结论见 3.4 节：候选池的顺序不对（静态卡库的真实顺序），不是随机流。

2026-11-26 晚批量（`record_all.py`，新增 `opt` / `shuf` 两列）：26 份可重放记录 **20 份整局一致，比对点 387 / 473**
（同日早些时候 25 份 19 份、344 / 449）。

### 3.4 候选池顺序：静态卡库的真实顺序（2026-11-27，B-084）

用 2026-11-27 的三份研究记录（经典 1356849174 / 1356850428，标准 1356853311，与对局记录 20261127-090330 / 090523 / 090934 配对）查 3.3 的两类开发选项：

- 研究记录重放整局零分歧、随机流步数全程一致；1356850428 #2“警察辅助信使队”模拟器也消耗 41 步（候选池 41 张，`Array_ShuffleFromStream`
  每个元素一步），候选池里的牌与游戏相同，但**选出的三张不同**。按已知的随机流状态反推，游戏洗牌前三张候选所在的下标（#2：13 / 24 / 23，
  #9：38 / 39 / 15）对应夜袭 / 陆地女孩 / 本土防卫、敌军接触 / 观察员部队 / 突破——不是任何按卡名的排序。
- 原因（字节码）：`BP_Logic_C.LoadAllStaticCards` 把 `Map_Values(StaticCards)` 写进 `GameState.AllStaticCardsSortedByName`，再
  `GetAllStaticCardsSortedByName`（输出参数是拷贝）→ `SortCardsByName`，排的只是这份局部拷贝。**存着的数组没排序**，保持 `StaticCards` 的插入顺序
  = `CardsClassList` 的键顺序，后者由 `ExecuteUbergraph_BP_Logic` 遍历原生 `GetKardMap` 的映射填入（运行时才有）。候选池
  （`GetAllActiveStaticCards`）按它遍历，所以“过滤静态卡库再随机取”的效果（开发、天气变体、随机生成）候选顺序都跟着它。
  模拟器原来按类名排序构造 `CardsClassList`，候选池大小与随机流都对，只是选中的牌不同。
- 研究记录重放原来只比局面的攻防 / 位置（选中的卡名由动作给出），抓不到这类分歧：`Replayer.diff_options` 改为比对子动作
  `ZActionSelectCardToDrawPending` 的候选与模拟器待选队列，局面比对也加上卡名。八份研究记录因此多出 8 处分歧（警察辅助信使队 3、天气变体 5；
  2026-11-19 的 1346300424 / 1346304015 #56 也是天气变体），`sim/tests` 的整局重放用例随之失败，等真实顺序装上后复查。
- 修法：读取层读出 `AllStaticCardsSortedByName` 的卡名顺序（`Reader::read_static_order`），研究记录写 `static_order` 事件（完整卡名），
  对局记录 header 写哈希、内容存 `live/static_order/<哈希>.json`（DATA_FORMATS.md）；`World(static_order=…)` 按它排 `CardsClassList`。
  旧记录可用环境变量 `KARDS_SIM_STATIC_ORDER` 指定一份顺序文件。
- 实测（2026-11-27 第四局 1356870886 / 20261127-093535）：读到 2019 张，哈希 `4e448bf65e65b97e`，不是任何按卡名的排序（正序 / 倒序都不是）。
  用它重放：原来的 8 处候选分歧全部消失，**2026-11-19 的五局研究记录（另一次启动的游戏）也都对上**——同一游戏版本里顺序跨启动不变，
  旧记录用 `KARDS_SIM_STATIC_ORDER` 指这份文件即可。
- 同时查出的导出问题：`--dump-sim-data` 扫字节码里的 FName 时丢掉了编号 > 64 的（原意是排除误判），而卡名的数字后缀就是 FName 编号
  （`card_event_convoy_175` = `card_event_convoy` + 176），静态卡库里 49 张这类卡在字节码里成了 `None`——3.2 节“汉普郡团第一项为空”即此。
  阈值放宽到 2^20 后重新导出（`--dump-card-data` 那一处没动：卡牌数据流水线另有解析，`generators.json` 本来就对）。
- 结果：九份研究记录全部整局零分歧（含候选比对），`sim/tests` 全过；普通记录批量 30 份 21 份整局一致、比对点 437 / 549
  （原 26 份 20 份、387 → 390）。普通记录里还有开发候选分歧（`opt` 列），都在局面后段，推测是确定化的隐藏信息让随机流先错开了。

### 3.5 普通记录重放的随机流错开点（2026-11-27）

九份有配对研究记录的普通记录（2026-11-19 五局、2026-11-27 四局），逐条动作比普通记录重放与研究记录重放的随机流步数（研究记录重放与游戏一致），
第一处不同即错开点。装上静态卡库顺序（3.4）后，七局全程一致，两局错开，修了三处：

- **对方开发选中的牌被立刻打出时的效果标记**（090934 #48 / 093535 #85，“第 44 特混舰队”选“狂风”）：记录里 11001 号狂风是“生成后进弃牌堆”，
  原推断据此给选牌动作加了效果类标记（键 3），模拟器就跳过了接着对狂风选变体的那次随机（26 / 16 步）。实际是狂风作为天气位被立刻打出，
  下一条对方动作是对它再选一次：这种情况不算效果类选择（`RecordReplayer._next_opp_choose_id`）。`_opp_choice` / `_choose_one_index` 另外加了
  “之后同一回合露出的新生成 id → 卡名”这类证据（选中的牌进对方手牌、不公开移动时）。
- **我方手牌顺序**（090934 #65，我方打出“土地女孩”，游戏 7 步、模拟器 0 步）：步数来自我方“军司令部”——它给**最左 / 最右**两张手牌加
  “使用时随机消灭 1 个敌方单位”（customJson 的 left_most / right_most）。模拟器里我方手牌顺序不对，标记到了别的牌。
  逐条对比手牌顺序：九局里七局在第 1 条动作前就不同——调度换进来的牌占哪个位置号由服务器给，记录的 `mulligan` 只有按 id 排的换出 / 换入，
  原来按顺序一一配对。手牌左右顺序是玩家看得到的，对局记录 `state.me.hand` 起带 `slot`（DATA_FORMATS.md），重放按它校正
  （`_fix_my_hand_slots`）。旧记录没有这一项；用研究记录的位置号补进九份记录的副本验证：**九局普通记录重放的随机流全部全程一致**。
- 批量（30 份，旧记录无手牌位置号）：22 份整局一致（原 21，175025 动作级分歧消失），回合开始局面 440 / 539 一致（比对点总数变少是动作级分歧少了）。
  剩下的分歧不是随机流：如 093535 / 090523 对方选牌缺口（`gaps`）、093535 第 8 回合起的局面、104635 / 160041 / 163207 等（3.1 节）。

工具：九局的逐动作比对脚本没有入库（一次性诊断），做法是 `RecordReplayer.apply` 后记 `steps_between(InitialSeed, Seed)`，
与 `Replayer.rng_step()` 按动作 `idx` 对齐。

## 4. 里程碑

| 阶段 | 内容 | 完成标准 | 状态 |
| --- | --- | --- | --- |
| M0 调研 | 卡牌字节码的接口统计；核心类是否在蓝图里；确定性证据 | 定下路线 | **已完成**（第 1、2 节） |
| M1 导出与白板规则 | 核心类导出（`--dump-sim-data`）；研究记录 `--diag-sim-trace`；`sim/` 虚拟机；原生函数（1.6 节）；重放框架（`sim/kards_sim/replay.py`，五局研究记录整局零分歧，见 1.7 节） | 只涉及白板单位攻防的回合 100% 复现 | **已完成**（2026-11-26） |
| M2 卡牌效果 | 原生函数表补齐到覆盖目标卡池；普通对局记录重放的隐藏信息推断（3.1～3.3 节） | 覆盖范围内回合级一致率 ≥ 95% | 进行中（2026-11-26：全卡扫描只剩 1 张缺数据表；26 份普通记录 20 份整局一致，比对点 82%；开发 / 天气变体的候选顺序已按游戏里的静态卡库顺序修正，九份研究记录全部整局一致，见 3.4 节） |
| M3 基线智能体 | 随机、贪心，以及“采样对方手牌（确定化）+ MCTS”；自我对局接口 `game.py` 已有（1.8 节） | 贪心对随机胜率 > 90%，MCTS 稳定胜过贪心 | 进行中 |
| M4 学习 | 策略 / 价值网络；对局记录行为克隆热启动，再自我对局 | 在真实记录上预测胜负明显好于统计基线 | 待办 |

起步卡池建议用竞技场卡池（`data/draft_pool.json`）：范围固定、名单现成；第一个落地用途可以是用模拟对局评估卡牌强度，与现在的人工评分对照。

## 5. 版本更新

1. 每次游戏更新后跑一遍 `--dump-card-data`（M1 起连核心类一起导出），虚拟机直接用新的字节码，数值变动自动跟上。
2. 用新版本的对局记录重跑重放校验，一致率下降的卡就是这次改动影响到、需要检查的卡；按 `header.game_build` / `card_data` 筛选记录。
3. 手写覆盖的卡要逐张核对。这也是要尽量少手写的原因。
4. 网络部分用卡牌特征（费用、攻防、类型、国家、关键字、效果文本向量），不用卡牌 id，平衡调整不必从头重训。

## 6. 待确认

1. ~~核心类字节码里有没有延迟节点~~：卡牌效果里没有，见 1.5 节。
2. ~~随机结果从哪里来~~：按 `match_id` 播种的客户端随机流，见 1.4 节。剩下：`RandRange` 换算与取数顺序要靠重放校验确认；
   我方动作带服务器下发的子动作时，客户端是否仍按同样顺序消耗随机流。
3. **客户端逻辑与服务器结算是否完全一致**：用重放校验拿我方子动作对照。
4. 唯一反汇编失败的操作码 0xB3 是什么（`app_cpp/tools/kismet.py` 的结果）。`sim/kards_sim/decode.py` 修正 `0x51 InterfaceContext`（只包一个表达式）后能解出全部 9067 个函数。`--dump-sim-data` 的 9067 个带字节码的函数里 `kismet.py` 解出 8963 个；核心规则类只有
   `BP_Logic_C.NotifyPlayerAsYourTurn` 和 `UtilityFunctions_C.GetNotificationText` 两个界面函数没解出；其余失败多是界面 / 关卡类，
   卡牌类只有 `card_location_british_scen4_C`（剧情关卡总部，操作码 0xE3）。

## 7. 风险

- 服务器与客户端逻辑不一致：第 1.3 节的证据显示两者一致的可能性很高，M1 的重放会给出结论。
- 工作量：核心规则加一个小卡池是几个月的业余项目；覆盖全部卡要再翻几倍。
- 游戏更新改了蓝图的调用约定或原生函数：重放校验能第一时间发现。

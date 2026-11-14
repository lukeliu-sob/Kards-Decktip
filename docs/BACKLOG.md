# 需求池

登记所有想做 / 在做的需求和已知问题。做完的写进 [../CHANGELOG.md](../CHANGELOG.md)。

## 规则

- **登记**：在表末尾加一行，编号顺延（`B-xxx`，不复用），状态填“待办”，登记日期写当天。
- **状态**：待办 → 进行中 → 已完成；不做了改“搁置”，在备注写原因。不删行。
- **优先级**：P1 影响对局使用 / 信息错误；P2 体验改进；P3 有空再做。
- **完成版本**：完成时填“未发布”，并在 CHANGELOG“未发布”段加一条；
  发版时 `bump_version.py` 会把这里所有“未发布”替换成新版本号。
- 需求较大时可在备注里链接单独的设计说明（放 `docs/` 下），不要把设计细节写进表格。

## 需求

| 编号 | 需求 | 优先级 | 状态 | 登记日期 | 完成版本 | 备注 |
| --- | --- | --- | --- | --- | --- | --- |
| B-001 | 构建规范化：CMake + Ninja，自动生成 `.inc`、ctest 自检、cpack 打包 | P2 | 已完成 | 2026-11-12 | V2.7 | `fd062f1` |
| B-002 | 需求池、更新日志、版本号命令（`bump_version.py`） | P2 | 已完成 | 2026-11-12 | V2.7 | |
| B-003 | CI：push / PR 时在 GitHub Actions 上构建并跑 `--filter-selftest`；tag 时打包建草稿 Release；本地与 CI 锁定同一工具链 | P2 | 已完成 | 2026-11-12 | V2.7 | `toolchain.ini` 锁定 VS 2022 17.14.45（cl 19.44.35230）+ SDK 10.0.26100.0；`/Brepro` + subst `K:\` 固定路径；发版时 CI 装锁定版本 |
| B-004 | 清理 `/W4` 警告（约 47 条，多为变量遮蔽 C4459 / C4456），之后把编译选项升到 `/W4 /WX` | P3 | 已完成 | 2026-11-12 | V2.13 | 单独提交。实际 62 条：43 条 C4459 都是局部变量（多为 GDI+ `Graphics& g`）遮蔽全局 `AppState g`，全局改名 `g_app`；其余遮蔽改局部名，删掉未用的 `where_label`、重复的 `deck_of` 和 `debug_probe_map` 的未用参数 |
| B-005 | 上一个被消灭的友方单位 / 陆军悬浮窗（荣誉称号、特殊增援、KV-85、伊尔-10），我方 / 对方各一个 | P2 | 已完成 | 2026-11-12 | V2.7 | `OVP_LAST_MY/OPP`，`last_dead_info` |
| B-006 | 乌拉尔工厂 / 红色旗帜：显示我方场上各单位的随机候选池 | P2 | 已完成 | 2026-11-12 | V2.7 | `OVP_UPGRADE`，`upgrade_info`；规则按字节码（`tools/extract_unit_pool.py`）。目标花费取原始花费，豹式防磁按行动次数加费；无候选提示“本单位衍生池不合法” |
| B-007 | 改装、同仇敌忾并入乌拉尔类卡牌窗（逻辑一致：目标类型 / 候选国家 / 类型 / 花费差按字节码） | P2 | 已完成 | 2026-11-12 | V2.7 | `UpgradeSource` 增加 `faction / result_type / target_type` |
| B-008 | 警察辅助信使队开发进卡组的牌费用显示为卡面花费（应为 0） | P1 | 已完成 | 2026-11-12 | V2.8 | 改过的费用加密存放（`setAndEncryptKredit*`），读不到；按来源规则修正 `my_cost_fix`，对局记录出牌费用同步 |
| B-009 | 侧栏时常显示“读数不稳定” | P2 | 已完成 | 2026-11-12 | V2.8 | 不是连接问题：动画 / 结算期间两次读卡牌表结果不同；改为连续约 2 秒不稳定才提示 |
| B-010 | 发布包附面向玩家的使用说明（只讲用法，不含技术细节），发布说明顶部给出下载使用指引；发布包改用 ASCII 名 | P2 | 已完成 | 2026-11-12 | V2.9 | 仓库根 `使用说明.txt`（UTF-8 BOM + CRLF），CPack 打包后由 `tools/zip_add_guide.py` 按 UTF-8 追加进 zip（CPack 按本机代码页写文件名，中文会乱码）；包名 `Kards-Decktip-V<版本>.zip`；CI 发布说明加开头段；README 顶部链接 |
| B-011 | 双方“坟场”悬浮窗：已打出的指令 / 反制、阵亡单位、弃置 / 移出对局的牌，按费用从低到高、标来源、合并计数；使总部获得能力的指令提示生效中 | P2 | 已完成 | 2026-11-12 | V2.10 | `OVP_GRAVE_MY/OPP`，`grave_info`；类别按进弃牌区前所在的区（`MatchTracker::track_grave`）；生效中只提示卡面含“总部获得：”的指令（`hq_grant_card`），限时效果不提示。从手牌弃掉的指令与打出无法区分，按打出算（B-018 起按战斗日志 discard 区分） |
| B-012 | 循环读取导致卡牌一直复制（同一 id 在各区重复数百次，坟场显示 ×几百） | P1 | 已完成 | 2026-11-12 | V2.10 | 启动时对局蓝图类未加载 → `AllCardsInBattle` 没反射到且布局不再重试；兜底 `scan_all_cards` 把全表扫描追加到上一帧上。改为布局不完整时每约 5 秒重新 `resolve_layout`，删掉兜底扫描（保留上一帧、不追加），组装 `Snapshot` 时按 id 去重 |
| B-013 | GitHub Release 自动附带的源码包只保留构建所需文件（C++ 源码与数据、构建脚本、使用说明、启动脚本） | P3 | 已完成 | 2026-11-12 | V2.11 | `.gitattributes` 用 `export-ignore` 排除 `.github/`、`docs/`、`CHANGELOG.md`、`CLAUDE.md`、`requirements.txt` 等；源码包仍能构建和打包 |
| B-014 | 我方巨人计算机 / 直布罗陀巨岩复制对方卡组的牌，给出的对方牌库信息显示在记牌器里 | P2 | 已完成 | 2026-11-12 | V2.11 | `OVP_INTEL`（信息卡）+ 主窗口对方牌库页“牌库情报”；`MatchTracker::track_intel`，按 `my_src` 认复制，对方公开当时在库的同名牌时扣除 |
| B-015 | 流星的复制在牌库里的身材有时没显示 / 没更新 | P2 | 已完成 | 2026-11-12 | V2.11 | 新复制可能已在 `DeckCardIDs` 里但还没映射到牌库区（身材只从牌库区取）；`DeckCardIDs` 元素改带卡牌表的身材 / 费用。`DeckWatch` 洗入记录的卡名在第一帧读不到时补上，先出现在牌库区的新牌仍算卡名可见 |
| B-016 | 衍生牌的来源绑定改为精确：直接读游戏内数据，而不是按出牌时间推测 | P1 | 已完成 | 2026-11-12 | V2.11 | 读战斗日志 `BP_History_C`（`InstigatorToAffectedCardsMap` 的 `InstigatorID`），给生成的牌补上生成者 id；双方都适用，对方只给 id。未用网络监听（内存只读即可）。时间窗口 / 出牌顺序推测保留为后备 |
| B-017 | 战斗日志整份进入视图与对局记录：`log` 事件；被效果消灭的单位记消灭者 | P2 | 已完成 | 2026-11-13 | V2.11 | `Snapshot.battle_log`（只有 id，不读快照）；语义见 MAINTENANCE.md“战斗日志”。日志不是完整动作记录（普通抽牌、部分出牌 / 攻击不记） |
| B-018 | 用战斗日志替换剩下的推测：指定目标的亡计授予（`dr_pending`）、转换配对（`track_converts`）、坟场弃牌 / 打出、豹式防磁行动次数、中途接入回放 | P1 | 进行中 | 2026-11-13 | | 条目类型由 `BP_History_C.ActionToBattleLogs` 字节码解出（MAINTENANCE.md）。已做：授予目标（customability，含接入前）、战争财目标（target）、转换配对（multipletargets）、坟场 / 对局记录弃牌（discard）、中途接入回放（接入前从手牌弃掉的单位、改费、转换配对）。豹式防磁改读游戏存的 `customJson.operationCount`（`Card.op_count`），读不到时按原规则数；键值待对局实测 |
| B-019 | 衍生来源：补全“不是生成”的日志类型；一次生成多张单位（multipletargets）按同一方放行 | P2 | 已完成 | 2026-11-13 | V2.11 | `history_sources` 的 `NOT_CREATE` 按 `ActionToBattleLogs` 的类型补全，`multipletargets` 要求发起者与新牌同属一方 |
| B-021 | “抵抗”（对方解放等洗入我方卡组）来源不对：不显示或错归到恩尼格玛 | P1 | 已完成 | 2026-11-13 | V2.11 | 日志条目会合并多个动作，类型不可靠；`history_sources` 改为按时机（新牌出现与条目列出它相差约 2 秒内）认来源。生成数据补上“洗入 / 加入敌方”的牌（`enemy`，字节码归属方参数为 GetOppositeSide：解放、武装抵抗、全国抵抗委员会、远征军、航母战、先发制人），我方打出时对方卡组里的“抵抗”卡名可见，后备推测与出牌顺序对齐也认得。张数不是常量的（武装抵抗 = 溢出伤害、第 4 阿尔卑斯团、征召兵）`count` 记 0，对齐不按序号猜 |
| B-020 | 我方手牌 / 牌库里被效果改过的花费显示为卡面花费（只修过信使队） | P1 | 已完成 | 2026-11-13 | V2.11 | 改费规则表 `kCostRules` / `kCostSrcRules`（字节码 ChangeKreditCost 模式 1 / 2 + 卡面文字），`track_costs`；选中 1 张的取战斗日志 choosecard；随机命中只提示 |
| B-022 | 标准弹药、国民服役、前线与家乡等全局改费指令加入坟场窗“生效中”提示；接入前打出的按卡牌 id 还原哪些牌被改 | P2 | 已完成 | 2026-11-13 | V2.12 | `cost_aura_text`（`kCostRules` 的 CT_PLAY 指令）；接入前的还原见 MAINTENANCE.md“改费规则”：开局套牌精确，来源本身是生成牌（标准弹药只由苏联军事研发开发）时比它早生成的牌也精确 |
| B-023 | 只改手牌的费用改动标在手牌悬浮窗：对方手牌条提示“手牌中有 X 张牌受到 A 影响” | P2 | 已完成 | 2026-11-13 | V2.12 | `track_opp_hand_costs` / `opp_hand_cost_notes`，`OvData.hand_notes` 画在手牌条底部；对方手牌只有 id，有筛选条件的给上限、随机的给“可能 1 张”。只改我方手牌的提示从牌库窗去掉（游戏里我方手牌显示改后花费） |
| B-024 | 反制提示：对方有德 / 英 / 美 / 波 / 意 / 芬（有反制的国家）时，在我方回合列出对方剩余指挥点够触发的反制；对方用了减费牌时自动扩大范围 | P2 | 已完成 | 2026-11-13 | V2.12 | `OVP_COUNTER`（列表面板），`counter_info`；卡池里的反制由 `extract_unit_pool.py` 导出（`kCounterCards`）。实测反制触发时才扣费（MAINTENANCE.md“反制的费用与位置”）。减费按 `opp_hand_mods` + 新增的 `opp_deck_mods`（国民服役等改对方卡组的）逐张算最低花费 |
| B-025 | 反制提示按我方本回合的操作排除：部署 / 移至前线 / 攻击 / 使用指令等时机发生时对方费用够却没触发的反制不再列出 | P2 | 已完成 | 2026-11-13 | V2.12 | `MatchTracker::track_counter_turn`，触发时机表 `kCmRules`；时机后约 3 秒内有任何反制触发则这次不用，触发的那张本回合排除；按对方手里这张最高可能的花费比较；换回合清空。规则按卡面文字整理，尚未逐张实测，作为实验性功能：设置页次级开关 `g_cm_exclude`（`BTN_CM_EXCLUDE`，`overlay.ini` 的 `counter_exclude`），窗口内标注“实验性功能” |
| B-026 | Debug 构建失败：C1128（main.cpp 目标文件节数超过上限，需要 `/bigobj`） | P2 | 已完成 | 2026-11-13 | V2.13 | 改动前的 HEAD 上同样失败，与 B-004 无关。只给 Debug 加 `/bigobj`（`$<CONFIG:Debug>`）；Release 选项不变，exe 哈希与改动前一致 |
| B-027 | 程序文件名 KardsReplica.exe 看不出是记牌器，改名 KardsTip.exe | P2 | 已完成 | 2026-11-13 | V2.13 | CMake 目标 / project 名、Debug 版 KardsTip_d.exe、窗口类名、build / start 脚本、CI、bump_version / release_notes 的正则、文档与使用说明一起改。`live/` 按 exe 所在目录找，解压到原文件夹时设置与对局记录照旧 |
| B-028 | 竞技场（draft）相关功能：先确认能否从游戏读取竞技场卡池 | P2 | 进行中 | 2026-11-13 | | 已确认：收藏界面勾“竞技场卡池”筛选时 `CardLibrary.filteredCardsOrdered` 即完整卡池（936 张）；卡池是人工挑选的名单，不能从卡牌属性推出，来源未找到（MAINTENANCE.md 第 7 节）。改用手工维护的 `assets/arena_pool.json` → `tools/build_draft_pool.py` → `data/draft_pool.json` → `kDraftPool` / `draft_of`，与游戏导出逐张一致（936 张）；`--diag-draft-pool` 做游戏内核对。卡池以开发端为准：发版前 `--dump-draft-pool` + `build_draft_pool.py --from-game` 从游戏拉取（发布端不读卡池），游戏内实测 936 张与内置一致 |
| B-029 | 游戏改了内部名的 6 张卡（卡茨曼团、四号坦克 J 型、F6F-5 地狱猫、第 12 乌兰骑兵团等）显示不出中文名 / 详情 | P2 | 已完成 | 2026-11-13 | V2.14 | 全部 1558 张可收集卡按 `zh_of` 规则查过，只有这 6 张（另 18 张万能牌不进对局）。`data/card_aliases.json`（现名 → 旧 id，逐张核对过游戏数值；第 36 摩托化步兵营原本靠拼写容错能显示，登记它是为了竞技场卡池对名），`gen_data_inc.py` 让现名沿用旧 id 的详情 |
| B-030 | 竞技场评分：侧栏第三页“竞技场”，逐张给竞技场卡池的卡打分（按已选张数分区间），保存在本地，可导入 / 导出评分文件（为选卡提示做准备） | P2 | 已完成 | 2026-11-14 | V2.14 | 格式 = assets/arena_pool.json 每张卡加 `ratings: [{"range": [A, B], "rating": C}]`（第 A~B 张的评分为 C），存 `live/arena_ratings.json` |
| B-031 | 竞技场评分：张数按稀有度做合法性检测（精英至多 1、特殊 2、限定 3、标准 4）；加“不区分张数”的快速评分；评分文件格式单独整理成文档便于迁移 | P2 | 已完成 | 2026-11-14 | V2.14 | `arena_max_copies`（按内置卡池稀有度）；界面输入超出改成上限并提示，导入起点超出跳过、终点超出截断；快速评分 `g_arena_quick`（`live/arena.ini`）写成 `[1, 上限]`；格式文档 docs/ARENA_RATINGS.md |
| B-032 | 竞技场评分：保存多套评分方案并可切换；随发布包附带只读的内置方案 | P2 | 已完成 | 2026-11-14 | V2.14 | 用户方案 `live/arena/<方案名>.json`（不在发布包里，更新不覆盖，开发端已 gitignore）；内置方案 `assets/arena_ratings/*.json`（随包发布，只读，复制成用户方案后编辑）；旧的 `live/arena_ratings.json` 自动迁成“默认”方案 |
| B-033 | 竞技场选牌提示：每轮选牌时在候选旁显示 A / B / C 的评分（当前评分方案，按再选它是第几张取区间评分） | P2 | 进行中 | 2026-11-14 | | 悬浮窗 `OVP_DRAFT`（每张候选卡上方一个标签，按相机投影定位），`draft_hint`；国家评分（评分文件 `nations` 段）；读取 `BP_DraftDeckCreation_C.CurrentCards` / `PickedCards`（`Reader::read_draft`，元素类型未知，卡名按值类型通用地找）。2026-11-14 选牌界面实测：候选 / 已选 / ×2 张数 / 卡牌画面位置均读对（MAINTENANCE.md 第 7 节）；选总部那一轮、选满 40 张后的状态待实测。测试评分 `tools/gen_test_ratings.py` → `live/arena/测试评分.json` |

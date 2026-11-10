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

当前两套配置：

```
official  b6f4b6af2af3f9a596182df82abc4e87a2cb51abaff417f558d68e7bbb201305
steam     eecda7efaba911a62c56aac0a5f1084513798ace726a6296664caf72abf82fe1
两版共用  SizeOfImage 0x09CC1000  GObjects 0x091F91E0  FNamePool 0x091156C0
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
记牌器对对方手牌按 `isRevealed || cardSeen` 判定明牌（`main.cpp` 的 `opp_hand_shown`）。

## 3. 枚举（运行时从 UEnum 读出，`--diag-enums` 可查看）

```
ESideEnum:          NotAvailable=0 left=1 right=2
ECardLocationEnum:  NotAvailable=0 Deck_Left=1 Deck_Right=2 Hand_Left=3 Hand_Right=4
                    Board_HQLeft=5 Board_HQRight=6 Board_Frontline=7 Discard=8 Deck=9
```

## 4. 读取路径与坑

- 路径：GObjects 找 `BP_Logic_C` → `GameStateRef` → `BP_GameState_Battle_C.AllCardsInBattle`
  （TMap<cardID, BaseCardObject*>，`--diag-map` 可观察：key=cardID，value@+8=UObject*）。
  不要遍历全部 BaseCardObject：菜单和卡组编辑器里残留大量实例。
- `BaseCardObject.Name`（+80，FName）是卡牌内部名 `card_xxx`，不是 UObject 实例名。
  CDO（`Default__*`）要排除。
- 卡牌对象是蓝图子类 `card_xxx_C`：判定要沿 SuperStruct 继承链做 instance-of，
  比较类指针相等会全部被拒。
- 换局后旧 GameState 可能残留，同时存在多个。按“未结束优先 + 回合数最大 + 对象较新”打分选取。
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

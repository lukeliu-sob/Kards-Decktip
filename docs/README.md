# 文档索引

按“要做什么”找文档。行号会随提交漂移，文档里统一给**符号名 / 代码里的分节注释**，用 Grep 定位。

**找代码**：`python app_cpp/tools/codemap.py <关键词>` 直接给出 `file:line`（中文功能名如“坟场”“乌拉尔类”会按 GLOSSARY.md 展开成标识符）；
`--file <文件>` 看一个文件的提纲，`--long` 列出长函数。

| 文档 | 内容 | 什么时候读 |
| --- | --- | --- |
| [GLOSSARY.md](GLOSSARY.md) | 中文功能名 ↔ 代码标识符（乌拉尔类 = `upgrade`、七十三联队 = `d73` …） | 需求用中文描述、不知道代码里叫什么 |
| [CODEMAP.md](CODEMAP.md) | **生成文件**：按文件 → 分节列出全部函数 / 结构体 / 全局及说明（`codemap.py --write`，随构建更新） | 浏览某个文件有什么；查行号用 `codemap.py` 命令 |
| [ARCHITECTURE.md](ARCHITECTURE.md) | 代码地图：`main.cpp` 与 `src/*.hpp` 各文件 / 分节与关键函数、线程与锁、每帧数据流、常见改动的落点 | 第一次改代码前；不知道某个功能写在哪 |
| [DATA_STRUCTURES.md](DATA_STRUCTURES.md) | 核心结构体字段与不变量：`Snapshot` → `TrackerView` → `MatchTracker` / `MatchRecorder` → 界面汇总；side 下标约定、卡牌 id 规则 | 读 / 改记牌逻辑、信息隔离、对局记录 |
| [DATA_FORMATS.md](DATA_FORMATS.md) | 数据生成流水线（第 0 节）；文件格式：`data/*.json`、生成的 `.inc`、`--dump-card-data` 导出、`live/snapshot.json`、`live/overlay.ini`、`live/matches/*.jsonl`、`live/drafts/*.jsonl`（选牌记录）、`live/leaderboards/*.jsonl`（排行榜记录） | 改数据流水线、加输出字段、写外部工具读输出 |
| [ARENA_RATINGS.md](ARENA_RATINGS.md) | 竞技场评分文件格式：字段、稀有度张数上限、不区分张数、导入 / 导出规则、从其他来源迁移 | 写工具生成 / 读取评分文件；改评分导入导出 |
| [MAINTENANCE.md](MAINTENANCE.md) | 读取层事实：客户端门禁 / 特征码、非标准 FField 布局、偏移、枚举、对局字段语义、蓝图字节码候选池、预备模式、竞技场、排行榜（第 8 节） | 游戏更新后读数异常；要从游戏里读新字段 |
| [SIMULATOR.md](SIMULATOR.md) | 离线对局模拟器：边界、调研结论、路线（解释执行游戏蓝图字节码）、重放校验、里程碑、版本更新 | 做模拟器 / 重放校验 / 强度评估；改对局记录格式前（模拟器依赖 `state` / `action`） |
| [../README.md](../README.md) | 用户视角的功能说明、命令行诊断参数表、对局记录事件定义；构建、需求与发版流程 | 查功能行为、诊断命令、jsonl 事件含义；构建 / 发版 |
| [BACKLOG.md](BACKLOG.md) | 需求池：编号、优先级、状态、完成版本 | 接新需求前登记；开工前看有没有相关条目 |
| [../CHANGELOG.md](../CHANGELOG.md) | 更新日志：每个版本面向用户的变化 | 做完一项后记录；发版写说明 |

## 速查：改动 → 先读

- 不知道功能在哪 → GLOSSARY.md 找标识符 → `codemap.py <标识符>` 定位
- 从游戏读一个新字段 → MAINTENANCE.md 第 2 / 4 节 → ARCHITECTURE.md“加一个游戏字段”
- 改“对方能看到什么” → DATA_STRUCTURES.md 第 2 节（`TrackerView`）→ ARCHITECTURE.md“信息隔离”
- 改衍生牌归因 / 候选池 → DATA_STRUCTURES.md 第 4 节（`GenHint`）+ MAINTENANCE.md 第 6 节 + DATA_FORMATS.md 第 1 节
- 改主窗口 / 悬浮窗（含新增悬浮窗步骤）→ ARCHITECTURE.md 第 5 / 6 节
- 加对局记录事件 → DATA_STRUCTURES.md 第 5 节（`MatchRecorder`）+ README“对局记录”
- 加卡牌数据 / 卡图 → DATA_FORMATS.md 第 1 节 + MAINTENANCE.md 第 5 节
- 构建 / 打包 / 发版 → README“构建”“需求与发版”（`build.cmd`、`bump_version.py`）；发版后核对 CI 摘要里的 exe 哈希与本地一致（发布说明不附哈希）
- 升级编译器 / VS 2022 → 仓库根 `toolchain.ini` 顶部注释 + README“构建”（本机 VS 2022 不要单独更新）
- 模拟器 / 用对局记录做分析 → SIMULATOR.md + README“对局记录”（`state` / `action` 事件）+ MAINTENANCE.md 第 6 节（字节码）
- 接到新需求 → BACKLOG.md 登记 → 做完填“未发布”并写 CHANGELOG“未发布”段

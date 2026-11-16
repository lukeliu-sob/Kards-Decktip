# 文档索引

按“要做什么”找文档。行号会随提交漂移，文档里统一给**符号名 / 代码里的分节注释**，用 Grep 定位。

| 文档 | 内容 | 什么时候读 |
| --- | --- | --- |
| [ARCHITECTURE.md](ARCHITECTURE.md) | 代码地图：`main.cpp` 各分节与关键函数、线程与锁、每帧数据流、常见改动的落点 | 第一次改代码前；不知道某个功能写在哪 |
| [DATA_STRUCTURES.md](DATA_STRUCTURES.md) | 核心结构体字段与不变量：`Snapshot` → `TrackerView` → `MatchTracker` / `MatchRecorder` → 界面汇总；side 下标约定、卡牌 id 规则 | 读 / 改记牌逻辑、信息隔离、对局记录 |
| [DATA_FORMATS.md](DATA_FORMATS.md) | 文件格式：`data/*.json`、生成的 `.inc`、`--dump-card-data` 导出、`live/snapshot.json`、`live/overlay.ini`、`live/matches/*.jsonl` | 改数据流水线、加输出字段、写外部工具读输出 |
| [ARENA_RATINGS.md](ARENA_RATINGS.md) | 竞技场评分文件格式：字段、稀有度张数上限、不区分张数、导入 / 导出规则、从其他来源迁移 | 写工具生成 / 读取评分文件；改评分导入导出 |
| [MAINTENANCE.md](MAINTENANCE.md) | 读取层事实：客户端门禁 / 特征码、非标准 FField 布局、偏移、枚举、对局字段语义、蓝图字节码候选池、预备模式 | 游戏更新后读数异常；要从游戏里读新字段 |
| [../README.md](../README.md) | 用户视角的功能说明、命令行诊断参数表、对局记录事件定义；构建、需求与发版流程 | 查功能行为、诊断命令、jsonl 事件含义；构建 / 发版 |
| [DATA_UPLOAD.md](DATA_UPLOAD.md) | 使用数据统计与上传的设计草案（未实现）：分期、隐私原则、上传模块与格式、服务端接口、服务器与汇总、风险与待决定事项 | 做 B-048 ~ B-050；涉及联网 / 上传数据 |
| [BACKLOG.md](BACKLOG.md) | 需求池：编号、优先级、状态、完成版本 | 接新需求前登记；开工前看有没有相关条目 |
| [../CHANGELOG.md](../CHANGELOG.md) | 更新日志：每个版本面向用户的变化 | 做完一项后记录；发版写说明 |

## 速查：改动 → 先读

- 从游戏读一个新字段 → MAINTENANCE.md 第 2 / 4 节 → ARCHITECTURE.md“加一个游戏字段”
- 改“对方能看到什么” → DATA_STRUCTURES.md 第 2 节（`TrackerView`）→ ARCHITECTURE.md“信息隔离”
- 改衍生牌归因 / 候选池 → DATA_STRUCTURES.md 第 4 节（`GenHint`）+ MAINTENANCE.md 第 6 节 + DATA_FORMATS.md 第 1 节
- 改主窗口 / 悬浮窗 → ARCHITECTURE.md 第 5 / 6 节
- 加对局记录事件 → DATA_STRUCTURES.md 第 5 节（`MatchRecorder`）+ README“对局记录”
- 加卡牌数据 / 卡图 → DATA_FORMATS.md 第 1 节 + MAINTENANCE.md 第 5 节
- 构建 / 打包 / 发版 → README“构建”“需求与发版”（`build.cmd`、`bump_version.py`）；发版后核对草稿 Release 的 exe 哈希与本地一致
- 升级编译器 / VS 2022 → 仓库根 `toolchain.ini` 顶部注释 + README“构建”（本机 VS 2022 不要单独更新）
- 接到新需求 → BACKLOG.md 登记 → 做完填“未发布”并写 CHANGELOG“未发布”段

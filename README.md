# Kards-Decktip — KARDS 记牌器（C++ 独立版）

当前版本：**V2.22**

> **只想使用记牌器？** 下载 Release 里的压缩包，用法见 [使用说明.txt](使用说明.txt)。本 README 面向开发者。

KARDS 对局记牌器。读取本机游戏客户端的内存，只显示游戏界面上本来就能看到的信息：我方牌库剩余、
对方牌库剩余与对方本局已出牌。

技术栈：MSVC + 静态 CRT + Win32/GDI+ 窗口 + bcrypt/CNG SHA-256 客户端门禁。产物是单个
`KardsTip.exe`（约 3MB），配合 `assets/` 可放在任意目录运行。

## 快速开始

```cmd
start.cmd                          启动记牌器（exe 不存在时自动构建）
app_cpp\bin\KardsTip.exe       直接运行（不经过 cmd，没有命令行窗口闪一下）
app_cpp\bin\KardsTip.exe --demo   用合成数据预览界面，不连接游戏（叠加层铺在主显示器上）
app_cpp\bin\KardsTip.exe --no-overlay   启动时关闭游戏内叠加层
app_cpp\bin\KardsTip.exe --no-record    不写对局记录（live/matches/）
```

- 程序是 GUI 子系统，启动时不弹控制台窗口。
- 关闭窗口即退出整个进程（后台读取线程 1.5s 内未退出会被直接终止）。
- 没有运行游戏时窗口显示等待状态，游戏启动后自动连接；“重新连接”按钮可强制重连。
- 运行时把当前视图写入 `live/snapshot.json`：exe 旁有 `assets/` 时写到 exe 旁的 `live/`，
  在 `app_cpp/bin/` 里运行时写到 `app_cpp/live/`。

## 构建

CMake + Ninja + MSVC，工程文件是仓库根的 `CMakeLists.txt` / `CMakePresets.json`。日常用 `build.cmd`：

```cmd
app_cpp\build.cmd            Release → app_cpp\bin\KardsTip.exe
app_cpp\build.cmd debug      Debug   → app_cpp\bin\KardsTip_d.exe（带 .pdb）
app_cpp\build.cmd test       Release 构建后用 ctest 跑 --filter-selftest、--arena-test 与文档锚点检查
app_cpp\build.cmd package    构建 + 自检 + 打包 → dist\Kards-Decktip-V<版本>.zip（exe、使用说明.txt、assets/cards、assets/arena_ratings/*.json、docs/ARENA_RATINGS.md）
```

- 需要 **Visual Studio 2022 Build Tools 17.14**，组件：“MSVC v143 x64/x86 生成工具”“Windows 11 SDK (10.0.26100.0)”
  “适用于 Windows 的 C++ CMake 工具”（自带 CMake 与 Ninja）。可与 VS 2026 并存，`build.cmd` 只在 17.14 里找（vswhere）。
  建议直接用 toolchain.ini 里 `VS_BOOTSTRAPPER` 的固定版本安装程序安装，版本就是锁定的那个。
- **工具链锁定在仓库根 `toolchain.ini`**（唯一来源，`build.cmd` / CMake / CI 都读它，必须保持纯 ASCII）：
  `MSVC_VER=14.44`、`WINSDK_VER=10.0.26100.0`，以及精确版本 `VS_VERSION=17.14.45` / `CL_VERSION=19.44.35230`。
  cl 主次版本不符 → 配置报错；补丁号不符 → 只警告（照常开发，但 exe 哈希会与 CI 发版的不同）。
  刚换过工具集要删掉 `build\<preset>\` 再构建。
- **不要单独更新本地的 VS 2022**：17.14 大约每两周出一个服务更新，cl 补丁号随之变化。要升级时按 `toolchain.ini`
  顶部的步骤：本地更新 → 记下新的 cl 版本 → 改 `toolchain.ini` 的四个精确版本字段 → 推送后手动跑一次“发版预演”，
  确认 CI 编出的 exe 哈希与本地一致 → 提交。
- **可重现构建**：同一提交、同一 cl 版本在本地和 CI 编出的 `KardsTip.exe` 逐字节相同，可用 SHA-256 比对。做法是 Release 加 `/Brepro`
  （去时间戳），并且 `build.cmd` 构建期间用 `subst` 把仓库临时挂到 `K:\`、从 `K:\` 构建、结束后卸载——MSVC 的输出受源码
  路径长度影响（`/pathmap` 也消不掉），必须固定路径。`K:` 被别的东西占用时 `build.cmd` 报错退出；构建被中断留下的
  `K:` 映射（指向本仓库）下次会复用并清理。
- 因为构建目录是从 `K:\` 配置的，**统一用 `build.cmd`**，不要在仓库原路径下直接运行 `cmake --preset`（会报源码目录不匹配）。
- 中间文件在 `build\<preset>\`，exe 仍输出到 `app_cpp\bin\`。
- `card_titles.inc` / `card_details.inc` 已提交。装了 Python 3 时，`data/*.json` 或 `gen_data_inc.py` 一改，
  构建会自动重新生成；没有 Python 时直接用已提交的版本。
- 编译选项：`/O2 /MT /std:c++17 /utf-8 /W4 /WX /bigobj`，`UNICODE`；窗口子系统，入口 `wmainCRTStartup`。
- 版本号唯一来源是 `CMakeLists.txt` 的 `project(... VERSION x.y)`（生成 `app_version.h`），
  配置时检查与本文件顶部“当前版本”一致。
- 离线数据工具的 Python 依赖见 `requirements.txt`（只有 `tools/fill_card_art.py` 需要 Pillow）。

## 需求与发版

- 新需求 / 已知问题登记到 [docs/BACKLOG.md](docs/BACKLOG.md)，做完把“完成版本”填成“未发布”，
  并在 [CHANGELOG.md](CHANGELOG.md) 的“未发布”段加一条。
- 发版：
  ```cmd
  python app_cpp\tools\bump_version.py 2.19    改 CMakeLists / README / CHANGELOG / BACKLOG（先加 --dry-run 预览）
  app_cpp\build.cmd package                   构建 + 自检 + 打包 → dist\Kards-Decktip-V2.19.zip
  git commit -am "发版 V2.19：..." && git tag v2.19
  ```
  `bump_version.py` 会拒绝不大于当前的版本号、README 与 CMake 不一致、“未发布”段为空的情况。
- 推送 tag（`git push origin main v2.19`）后，CI 按 `toolchain.ini` 装好锁定版本的 Build Tools，构建、自检、打包，
  并建一个**草稿** Release（zip + CHANGELOG 对应段落 + exe 的 SHA-256）。核对草稿里的哈希与本地测过的
  `app_cpp\bin\KardsTip.exe` 一致（`Get-FileHash`），再在 GitHub 上点发布。
- 想先演练一遍：GitHub → Actions → CI → Run workflow，勾选“发版预演”（或 `gh workflow run ci.yml -f pinned_build=true`），
  走同样的安装锁定工具链 + 打包流程，只输出哈希，不建 Release。

## CI

`.github/workflows/ci.yml`（GitHub Actions，`windows-2022` 托管机：带 VS 2022 17.14；`windows-2025` / `windows-latest` 已迁到 VS 2026，没有 VS 2022）：

- **push 到 main / PR**（build 任务，约 2 分钟）：用镜像自带的 VS 2022 17.14 跑 `build.cmd test`（编译 `/W4 /WX` +
  `--filter-selftest` + `--arena-test` + 文档锚点检查 `tools/check_doc_anchors.py` + 代码索引检查 `tools/codemap.py --check`）；检查已提交的 `.inc` 与 `data/*.json`、`docs/CODEMAP.md` 与源码一致；摘要列出 cl 版本是否等于锁定版本和 exe 的 SHA-256
  （镜像版本常滞后或超前，不等时哈希不可比对，不算失败），exe 作为产物保留 7 天。
- **推送 `v*` tag / 手动“发版预演”**（release 任务，约 10–15 分钟）：下载 `toolchain.ini` 的固定版本安装程序（校验微软签名
  与版本号）装到 `C:\vs-pinned`，以 `KARDS_STRICT_TOOLCHAIN=1`（cl 补丁号不符即失败）跑 `build.cmd package`；
  tag 时再用 `release_notes.py` 校验版本号、取 CHANGELOG 段落，建草稿 Release。摘要脚本在 `.github/scripts/summary.ps1`。
- `--attach-test` 等需要游戏的诊断、需要真实桌面窗口的 `--overlay-test` 在 CI 里不跑，发版前本地实测。

## 目录

```
Kards-Decktip/
  README.md                 本文件
  start.cmd                 启动器（参数原样传给 exe，如 start.cmd --demo）
  CMakeLists.txt            构建定义（版本号、.inc 生成、自检测试、发布包）
  CMakePresets.json         release / debug 预设（Ninja + MSVC）
  toolchain.ini             锁定的工具链版本（唯一来源，纯 ASCII）
  requirements.txt          离线数据工具的 Python 依赖
  .github/workflows/ci.yml  CI：构建 + 自检；tag 时打包建草稿 Release
  CHANGELOG.md              更新日志（每个版本面向用户的变化，发布说明取自这里）
  docs/README.md            文档索引（按要做的事找文档）
  docs/BACKLOG.md           需求池（登记 / 状态 / 完成版本）
  docs/ARCHITECTURE.md      代码地图：分节、线程 / 锁、数据流、常见改动落点
  docs/DATA_STRUCTURES.md   核心结构体、side 下标约定、卡牌 id 规则
  docs/DATA_FORMATS.md      data/*.json、.inc、snapshot.json、overlay.ini 等文件格式
  docs/MAINTENANCE.md       维护手册：门禁、反射布局、枚举、读取路径的坑、游戏更新后怎么办
  docs/ARENA_RATINGS.md     竞技场评分文件格式（随发布包附带）
  docs/SIMULATOR.md         离线对局模拟器（B-054）的调研与路线
  app_cpp/                  ★ 记牌器源码
    main.cpp                入口 wmain；按顺序 include src/*.hpp（单翻译单元）
    src/                    记牌逻辑、对局记录、轮询线程、Win32+GDI+ 窗口与悬浮窗、自检 / 诊断命令（按分节拆分）
    reader.hpp              读取引擎：进程枚举 → OpenProcess → SHA-256 文件哈希门禁 →
                            远程 PE → 运行时反射偏移（常量兜底）→ FName/GObjects →
                            AllCardsInBattle TMap
    card_titles.inc         生成的中文卡名表（约 2200 条）
    card_details.inc        生成的卡牌详情（描述 / 数值）、衍生来源表、拼写容错索引，以及 reserved / 单位池 / 转换 /
                            竞技场卡池 / 总部国家 / 卡组代码等表
    gen_data_inc.py         从 data/ 生成 card_titles.inc、card_details.inc
    tools/extract_card_details.py  一次性：从 kards-reverse + assets/db/cards.db 提取 card_details.json / generators.json
                            （游戏内部名 ↔ 网站 id：import_id → 同 stem → 去变体 → 拼写归一 → 辅音骨架 → 同中文名，
                            类型须一致；只有 import_id 或 stem 编号佐证才改名，其余只补空缺；网站独有的新卡也收录）
    tools/extract_generators.py    一次性：用 --dump-card-data 导出的蓝图字节码改写 generators.json 的候选
                            （开发 / 随机 / 三选一候选池按游戏规则逐张筛出；kismet.py 反汇编，kismet_pools.py 解释）
    tools/build_draft_pool.py      卡池更新时：assets/arena_pool.json（中文卡名的竞技场卡池）→ data/draft_pool.json（需要 --dump-card-data 的导出；--from-game 先按 --dump-draft-pool 的导出重写 arena_pool.json）
    tools/extract_unit_pool.py     一次性：--dump-card-data 之后，单位卡池、乌拉尔类来源卡与卡池里的反制（data/unit_pool.json）
    tools/kismet.py / kismet_pools.py  蓝图字节码反汇编 / 候选池解释（extract_generators.py 用）
    tools/extract_hq_nations.py    --dump-card-data 之后：总部卡 → 国家（data/hq_nations.json，选牌提示的国家评分用）
    tools/extract_import_ids.py    仓库外 ../kards/data/cards.db → 卡组代码标识（data/import_ids.json，“复制代码”用；新扩展后重跑）
    tools/check_doc_anchors.py     ctest doc_anchors：文档引用的代码分节注释（// ---- …）在源码里都存在
    tools/codemap.py               代码索引：查符号的 file:line（中文关键词按 docs/GLOSSARY.md 展开）；构建时生成 docs/CODEMAP.md，ctest codemap 检查
    tools/sim_api_survey.py        模拟器调研（B-054）：统计卡牌蓝图调用的游戏接口
    tools/gen_test_ratings.py      测试用：按卡名哈希生成一套竞技场评分 → live/arena/测试评分.json（调试选牌提示）
    build.cmd               构建入口：定位 MSVC 后调用 CMake 预设（release / debug / test / package）
    app_version.h.in        版本号头文件模板（CMake 生成 app_version.h）
    data/                   cards.json、card_details.json、generators.json、reserved.json、converters.json、unit_pool.json、card_aliases.json、draft_pool.json、hq_nations.json、import_ids.json（sources.json 为遗留，未使用）
    tools/bump_version.py   发版：推进版本号（CMakeLists / README / CHANGELOG / BACKLOG 一起改）
    tools/release_notes.py  CI 用：检查 tag 与版本号一致，取 CHANGELOG 对应段落作发布说明
    tools/cpack_post.cmake  打包后处理（CPack 调用，再调 zip_add_guide.py）
    tools/zip_add_guide.py  打包后（cpack_post.cmake）把 使用说明.txt 按 UTF-8 文件名追加进发布包
    tools/fill_card_art.py  一次性：用 assets/cards_by_set 的网站卡面（AVIF）补全 assets/cards 缺失的卡图
                            （内部名 ↔ 网站 id 匹配同上，模糊匹配要求编号一致；变体复用本体卡图；只补不覆盖）
    assets/cards/           2,213 张卡图（128×128 PNG，运行时读取）
    assets/cards_by_set/    网站卡面原图（<扩展包>/<国家>/<网站 id>.avif），仅供 fill_card_art.py 离线使用（不入库）
    assets/db/              cards.db 卡牌库（网站 id、中英文名与描述），仅供离线提取数据，说明见其 README
    bin/KardsTip.exe    构建产物
    live/snapshot.json      运行时输出
    live/matches/*.jsonl    对局记录（每局一个文件）
```

## 记牌器功能

所有输出（窗口 / `live/snapshot.json` / 控制台）都经过 `make_tracker_view` 过滤，隐藏信息
（对方手牌内容、牌库顺序等）不会流出读取层。对方场上**隐蔽中的单位**背面朝上，隔离层抹掉它的卡名、攻防与费用
（`hasCovert` 且未 `isRevealed`、本回合未攻击），只留 id 与位置，揭示后才可见；读不到 `hasCovert` 时不抹（与以前相同）。

- **面板**（每个面板都可滚动：滚轮或拖动右侧滚动条）：
  - **我方牌库剩余**（最宽一列）：“牌库顶·按顺序”（置顶 / 明牌，带距顶位置）+ 剩余卡牌 ×数量
    （局内洗入的张数在副行注明）。不显示抽牌概率。
  - **对方牌库剩余**：未知卡牌 / 已知卡牌张数；“牌库顶·按顺序”（明牌、置顶，顶 / 顶2 / 顶3…）；
    “已知在库·位置未知”（洗入的牌按卡名汇总 ×N，如抵抗、衍生加入的牌；曾公开后回库的牌）。
  - **对方本局已出牌**：首次打出回合（T#）· 牌名 · 已打出数量 · 最后一张的来源（套牌 / 衍生）。
  - **对方衍生牌**：局内新生成、进入对方手牌 / 牌库的牌，显示生成回合（由 id 精确给出）、来源卡和可能选项
    （预报 → 三系天气；开发 / 随机 → 按规则推算的卡池；卡面指定 → 指定牌）。来源判定优先级：
    1. **出牌顺序对齐**：id = 回合 × 1000 + 本回合第几张生成（双方共用计数）。把回合 T 的衍生 id 按序号
       依次分给回合 T 里按顺序公开的来源卡（每张按卡面占 count 个序号）；可见的衍生牌作锚点，只能来自候选里
       有它的来源卡，用来纠正漏记的触发效果和条件性的生成张数。
    2. 生成者字段 / `spawnCardChosen` 选择时机（实测游戏都不写，保留以备将来）。
    3. 时间窗口：同一生成回合内、生成前后几帧公开的来源卡（界面显示“推测来自”）。
    只有卡面唯一指定、或洗入卡组时游戏明示的牌（如巨人计算机洗入的复制）才给出卡名；开发、随机、多选一
    得到的牌不泄露具体选了哪张。
  - **天气牌（预报）**：预报先选系别（雨 / 风暴 / 晴，动画对双方公开），再从该系 2 / 4 / 6 费三种里选一张
    （不公开），选择方**下个回合开始时**入手。隔离层只放出系别（`opp_weather`，由天气牌内部名
    `card_event_<rain|storm|sunny><阶>_…` 得出），提示显示“风暴天气牌：雷暴 2 / 热带风暴 4 / 旋风 6”。
    因为入手晚一回合，时间窗口归因够不着：按 id 的生成回合（= 预报回合）找当回合公开的预报牌，
    再找场上的触发型预报单位（移至前线 / 攻击总部时预报）。`snapshot.json` 的衍生牌带 `weather` 字段。
  - 生成规则只登记了本体的变体卡（如 `card_event_overcast_bal`）沿用本体规则（`gen_of` 去变体后缀回退）。
  - **点击任意卡牌**打开详情层：中文描述、类型 / 国家 / 稀有度、花费 / 行动 / 攻防；来源卡还会列出
    衍生 / 开发的全部可能选项，点选项可继续查看，“返回”或 Esc 回到上一层，点外部关闭。
  - 不显示我方手牌、对方概况与双方场上。
- **已知牌库牌**，来源：
  - **置顶**：效果把确定的卡牌放到牌库顶（MoveCardToTopOfOwnersDeck 等）。DeckWatch 逐帧比对
    DeckCardIDs，把“新出现在牌库端部的连续 id 段”记为置顶，并给出实时距顶位置。卡名只在玩家
    本来就知道时保留：本局新生成的卡、上一帧在公开区的卡、或放进我方自己牌库的卡；从对方手牌等
    隐藏区放回的卡只显示“未知卡牌”+ 位置。置顶牌被抽走后，对方手牌里仍显示为已知。
  - **洗入**：新出现在牌库中段的 id（同一帧有中段新增时，落在端部的也算洗入，不给位置）；洗牌后
    仍在库的置顶牌也转为洗入。开局时已存在的卡牌（初始套牌 + 起手）从手牌回到牌库（起手换牌）
    不算洗入，第 1 回合及以前也不算置顶。玩家看不到洗入的牌何时被抽走，所以它一直计为“已知在库”，
    直到公开打出才扣除。
  - **明牌**：`BaseCardObject.isRevealed`（仅反射、无常量兜底）；对方手牌另认 `cardSeen`——情报揭示的手牌明牌
    游戏置的是 `cardSeen`（实测与界面明牌张数一致，此时 `isRevealed` 为 0）。
  - **曾公开**：本局公开过、之后回到对方手牌 / 牌库的牌（回库的不给位置）。

  牌库顶方向由观察到两次“恰好少一张、其余顺序不变”的抽牌自动识别，识别前不显示位置。
- **对方本局已出牌**：按卡名汇总，每个 cardID 计一张实体牌 → “×N”。来源分“套牌内 / 局内衍生”：
  按卡牌实例 id 判定（实测规则）：开局套牌 / 总部为小号（< 1000），局内生成的牌 = 生成回合 × 1000 +
  本回合第几张生成（双方共用计数，如第 11 回合生成 11001、11002）。中途接入也精确；首帧基线只作兜底。界面只显示最后一张的来源，悬停看逐张回合与来源；
  去向（在场/弃牌/回手/回库/移出）只写入 snapshot.json。
  总部卡（card_location_*）不计入。
- **游戏内悬浮窗**（默认开启；侧栏“游戏内叠加”按钮或全局快捷键 **Ctrl+Shift+K** 切换）：
  多个独立的置顶悬浮窗（对方手牌条、双方牌库、各计数器、坟场、可能的反制、隐蔽、竞技场选牌提示，另有点击卡牌时弹出的详情窗），
  贴合游戏窗口客户区、跟随移动 / 缩放，带卡图：
  - **最小化**：每个悬浮窗标题栏都有“–”按钮，点一下收成一个小胶囊条（标题 + 张数，位置不变），单击胶囊条还原；
    详情窗最小化后点开新的卡牌会自动还原。
  - **开关**：主窗口侧栏“工作台 → 悬浮窗”页：总开关，以及每个悬浮窗各自的开关、“最小化 / 还原”“复位位置”（按分类列出，见下文；
    关掉详情窗后点击卡牌不再弹出）。开关与最小化状态存在 `live/overlay.ini`（`<窗>_state = 启用 最小化`）。
  - **牌库窗**：我方牌库 / 对方牌库，默认分别在游戏画面左侧 / 右侧。
    - 我方：牌库顶·按顺序 + 剩余卡牌 ×数量；对方：未知 / 已知张数、牌库顶·按顺序、已知在库、衍生入库。
    - **流星**在攻击结算之后，按结算后的身材（已计入反击伤害，如剩 3-1）把翻倍的复制（6-2）加入友方卡组：牌库里的流星按身材分行，显示“身材 6/2”
      （直接读复制的身材；对方的只在玩家已知该牌时显示）。
    - 每行带卡图缩略图，费用角标压在卡图左下角；未知卡牌显示占位图。列表可用滚轮滚动，或拖动右侧滚动条
      （点轨道 = 滑块跳到该处）；卡牌详情窗同样。
    - 对方牌库窗标题下方是**盟国**计数：开局不公开；对方第一张盟国牌公开（打出 / 明牌）后标注国家，并对其开局套牌里已见到的
      盟国牌逐张计数（`已见 / 12`，构筑至多 12 张盟国牌），提示至多还剩几张。只算开局套牌（id < 1000 且在套牌基线内），
      局内生成的牌不算；不使用游戏里的 `AllyFaction`（隐藏信息）。
    - **拖动标题**移到任意位置；**拖动底边**（底部有横条手柄）任意调整高度——默认高度按内容、最多 72% 画面高，
      调过之后固定为所调高度（最矮 150，不超出画面底边），放不下时用滚轮滚动。
  - **炸槽计数**（独立小窗，默认在左上角；只在炸槽对局有用，**默认关闭**，在“悬浮窗”页打开）：双方本局因卡牌效果
    失去过的指挥点槽（与回合数无关，额外获得的槽不抵消），显示“失去过 X 个指挥点槽”，有费用估算时附当前槽数。
    来源 `KreditSlotsLost_*`：游戏失去槽时把它累计成负数，自己读取时取绝对值，这里同样取绝对值。
  - **场攻**（我方 / 对方各一个独立小窗，默认贴在该方牌库窗下方）：“友方场攻：X” / “敌方场攻：X”——该方场上下回合能打到敌方总部的
    攻击力合计：前线上的全部单位 + 支援线上的火炮 / 战斗机 / 轰炸机（支援线步兵 / 坦克要先上前线，不计），攻击力取
    `maxAttack`（含增益）。知道敌方总部血量且场攻 ≥ 血量时标红。不计守护 / 压制 / 烟幕，作为上限参考。
  - **疲劳**（我方 / 对方各一个独立小窗，默认贴在该方场攻窗下方）：“友方下一次疲劳伤害：X” / “敌方……”，
    来自 `FatigueDamageLeft/Right`（每受一次疲劳 +1；卡牌效果也会造成疲劳），该方牌库已空时强调显示。
  - **起义**（独立小窗，默认在我方牌库窗右侧；只在相关时出现）：本局双方被消灭的波兰单位数（起义的伤害值），分我方 / 对方。
    我方手牌 / 牌库有起义、对方是波兰（主国或已公开的盟国）或打出过起义时显示。来源 `DestroyedCardsIDs_*`，
    卡名只取玩家见过的（对方隐藏区被消灭的牌不计）。
  - **步兵第七十三联队**（我方 / 对方各一个独立小窗：我方的在起义窗下方，对方的在对方牌库窗左侧；只在相关时出现，内容多时可滚动）：
    “部署：触发上个友方回合开始后所有被消灭的友方单位的亡计”——列出窗口内被消灭、带亡计的友方单位，
    每条亡计标明来源——卡面自带，或由其他牌授予（远大目标、特攻、丛林战、惩戒、波斯走廊、IJN 大和号、胜利花园、7075 铝；
    义重如山记为额外触发一次；战争财使敌方单位失去亡计；单位回到手牌 / 牌库时授予的亡计清除）。指定目标的授予读打出时的
    `CurrentTarget`，读不到时列为“未识别目标”。另提示场上的步兵第百十四联队（触发两次）、松本联队、大分联队，并给出总触发次数。
    窗口：本方回合中为两回合前起，对方回合中为上一回合起。我方手牌 / 牌库有七十三联队时显示我方窗；对方是日本或打出过它时显示对方窗。
  - **上一个阵亡**（我方 / 对方各一个独立小窗，接在同侧那一列下面；只在相关时出现）：上一个被消灭的友方单位（荣誉称号、特殊增援、
    KV-85 的对象），以及上一个被消灭的友方陆军（步兵 / 坦克 / 火炮，伊尔-10 亡计的对象），不是同一个时分两行。
    我方手牌 / 牌库 / 场上有这几张牌时显示我方窗；对方是苏联或打出过它们时显示对方窗。来源 `DestroyedCardsIDs_*`（按消灭顺序）。
  - **乌拉尔类卡牌**（独立小窗，默认接在我方那一列下面；我方手里有乌拉尔类卡牌时出现，内容多时可滚动）：只针对我方场上能被指向的单位，
    列出每个单位被指向后会随机变成哪些单位，等概率：乌拉尔工厂 = 同国单位花费 +1，红色旗帜 = 同国单位 +2，
    改装 = 坦克 → 同国坦克 +3，同仇敌忾 = 步兵 → 同花费苏联坦克。规则来自蓝图字节码
    （`GetAllActiveStaticCards` 里的单位；改装、同仇敌忾本身是 reserved 牌，候选含 reserved 的单位；预备模式下都含）。目标花费取卡牌原始花费，手牌里的减费 / 光环不影响；
    例外是豹式坦克 A 型 防磁装甲型：它每行动一次自身花费 + 本局行动次数（移至前线、攻击都算，回到手牌清零），按加过的花费算，
    卡图角标显示为绿色。没有合法候选的单位（如 12 费单位 +1）提示“本单位衍生池不合法”，这时卡牌无法指向它。点候选可看卡牌详情。
    只提示手牌里有的卡（窗口标题就是手牌里的卡名，超过两张写张数；每张一段）。
  - **坟场**（我方 / 对方各一个独立窗，对局中一直显示，默认接在同侧那一列最下面；可拖底边调高、滚动）：分“打出的指令 / 反制”
    “阵亡的单位”“弃置”“移出对局 / 被转换”四段，段内按卡面花费从低到高，同名同来源合并计数（×N），每行标来源（套牌 / 局内衍生
    及来源卡）和最近进入的回合。类别按进弃牌区之前所在的区：单位从场上进入或在 `DestroyedCardsIDs` 里 = 阵亡，从手牌 / 牌库进入 = 弃置；
    指令 / 反制从牌库进入、或战斗日志记为弃牌（discard）= 弃置，其余 = 打出；不在任何区约 1 秒 = 移出对局（重新出现即撤销）。
    顶部“生效中”：打出过的“使友方 / 敌方总部获得：……”的指令（女武神的骑行、跳岛战术、洋基周刊、方面军等），本局一直有效；
    限时效果（直到回合结束等）不提示。已放下、未触发的反制不列入坟场。对方的坟场只列公开过的牌，
    对方隐藏区里不认得的牌消失时不列出。
  - **对方牌库情报**（对方牌库窗末尾的“牌库情报 · 曾在对方牌库”一段；有情报时才出现，设置页“对方牌库”下方的次级开关可关掉，存 `overlay.ini` 的 `opp_intel`）：我方打出巨人计算机（对方卡组里 3 张指令的复制
    洗入我方卡组）、夜袭 / ORP 闪电号（对方卡组里 1 张指令的复制加入手牌；夜袭另上场的“第 10 突击队”不算）
    或直布罗陀巨岩（第 1 段开发的是对方卡组里的牌；画面上的 3 个选项都算，不只是选中的那张）时，
    得到的复制 / 看到的选项说明当时对方牌库里有这些牌，按卡名列出
    与看到的回合、来源。巨人计算机可能重复复制同一张牌，同名复制不论几张（含多次打出）都只算“至少 1 张”，并注明复制了几张。对方之后公开打出 / 明牌了当时在库的同名牌就不再算（那张可能就是被复制的），当时在库的牌都离开牌库时清空；之后被抽到手里看不到，
    所以只是“曾在库”。主窗口对方牌库页另有“牌库情报”一段。
  - **可能的反制**（独立的列表面板，默认在对方那一列、坟场上面；可拖底边调高、滚动）：只在我方回合显示。反制放下时不扣费、
    触发时才从剩余指挥点里扣（不够就不触发），所以按对方当前剩余指挥点（游戏界面显示的值）列出对方手里可能有、现在够触发的反制，
    按花费从低到高。可能有哪些：卡名未知的套牌按对方主国 + 已公开盟国在卡池里的反制（reserved 的只在预备模式）；明牌 / 公开后回手的
    反制直接列出；局内衍生的牌按来源的候选表。花费按每张手牌受到的改费逐张算（国民服役等改卡组的对之后抽到的牌生效，空中侦察 /
    戈登高地人团等改手牌的，我方主动声呐等加费）；随机命中、中途接入前的改费只算减费，列出的是“可能”触发的。
    改过花费的行注明卡面花费与改费来源；底部提示还有几种费用不够、对方盟国是否还没公开。
    **本回合排除**：反制只能在对方回合放下，所以我方回合内，某个触发时机（部署、移至前线、占领前线、攻击、使用指令、对方单位被消灭、
    对方总部受伤，含“指向对方单位”“第二张指令”“花费不小于 4”“攻击总部 / 单位”这类条件）发生时对方剩余费用够、约 3 秒内却没有任何
    反制触发，对应的反制就没放，本回合不再列出（移到“本回合已排除”，注明哪个时机、当时剩几费）。比较用对方手里这张最高可能的花费
    （如主动声呐 +3 后），那段时间里有反制触发的时机不用于排除（同一时机可能有多张反制），触发过的那张本回合也排除；
    部署隐蔽单位只排除袭击落点，要往对方支援阵线加牌的（雷达警报、滑雪部队等）对方支援阵线满了时不排除；换回合清空。
    这一项是**实验性功能**：设置页“反制”分类里“可能的反制”下方有单独的次级开关（默认开启，存 `overlay.ini` 的 `counter_exclude`），
    关掉后只按费用列出、不排除（时机照常记录，重新打开立即生效），窗口里这一段标题注明“实验性功能”。
  - **隐蔽 · 对方**（信息卡，默认在对方那一列、可能的反制下面；对方场上有隐蔽中的单位时才出现）：每个隐蔽单位一行，
    “隐蔽了 X 个回合”（部署后已结束的对方回合数，部署那一回合结束算 1；开始记录前就在场的从接入时算、标“至少”）、
    在支援阵线 / 前线第几个单位（按游戏的格位顺序，不含总部）、部署回合。卡名看不到，不显示。
  - 主窗口侧栏“悬浮窗”页：左侧按分类（卡牌计数 / 牌库、手牌与坟场 / 竞技场 / 卡牌详情）列出，点分类后在右侧开关、最小化、复位各窗；部分窗下方有缩进的次级开关（对方牌库的牌库情报、可能的反制的本回合排除、选牌提示的评分方案）。
  - **上方手牌条**：对方手牌总张数 + 按“玩家能知道什么”分组的卡位（`group_hand`），卡图作卡位背景（左侧压暗保证文字可读）：
    1. **未知卡牌 ×N**：不知道卡名、也不是局内生成的牌（卡背）。
    2. **明置的卡牌**：明牌 / 曾公开回手 / 卡面唯一指定的衍生牌，显示卡名、费用、依据（明牌 / 曾公开 / T# 衍生，
       衍生的注明“由 A 衍生”），同名合并 ×n。
    3. **由 A 衍生的卡牌 ×n**：局内生成、卡名未知的牌，按来源卡 A 合并，卡图用（公开的）来源卡，标注生成回合
       （预报得到的标“预报”）；来源未能判断的归为“局内衍生的卡牌（来源未知）”。天气牌按系别单独成组，
       显示“风暴天气牌”和该系三种可能（雷暴 / 热带风暴 / 旋风）。
    底部逐行提示对方手牌受到的改费：“手牌中有 X 张牌受到 A 影响（对手手牌 +3）”，X 是效果发生时就在对方手里、
    现在还在的张数（打出后再回手的不算）；只改指令 / 单位等有筛选条件的写“最多 X 张”，随机 1 张的写“可能有 1 张”。
    整条可拖到任意位置。
  - **点击卡牌看详情**：单击手牌条的卡位、或牌库窗里的卡牌行，在旁边弹出卡牌详情窗（手牌条下方 / 我方牌库右侧 /
    对方牌库左侧）：卡图、类型·国家·稀有度、花费 / 行动 / 攻防、卡牌描述；有衍生 / 开发 / 预报的卡再列出**可能的卡牌**
    （预备模式含预备卡牌），候选可继续点开，“‹”返回上一张，“×”或再点同一张关闭。由 A 衍生、卡名未知的牌点开的是来源卡 A
    （列出它可能给出的牌）；天气牌点开列出该系三种可能。未知卡牌不可点。离开对局时自动关闭。
  - **双击**任一窗口标题恢复默认位置与高度（牌库窗回到左 / 右侧、高度按内容；手牌条回到顶部居中）。
  - 位置 / 高度按游戏客户区的比例保存在 `live/overlay.ini`，换分辨率、移动窗口后仍对应。
  - 悬浮窗**不抢焦点**（点击、拖动、滚动后游戏仍在前台、保有键盘焦点）。只在游戏处于前台（或切到本程序）时
    显示；游戏最小化、未连接时隐藏；不在对局时只显示一个小状态条，不显示任何牌。
  - 内容与主窗口同源（`opp_deck_summary` / `opp_hand_slots`，只读已过滤的视图），不增加任何可见信息。
    以 1920×1080 为基准等比缩放。游戏须为窗口化 / 无边框全屏（独占全屏下 Windows 不允许其他窗口覆盖）。
- **竞技场评分**（侧栏“工作台 → 竞技场”页）：给内置竞技场卡池（936 张）的卡逐张打分，竞技场选牌提示按这里的评分显示。
  - 左侧卡池列表：按国家 → 费用 → 卡名排序；搜索框（卡名 / 内部名，可用中文输入法，Ctrl+V 粘贴）；按国家、稀有度、
    是否已评分筛选。每行右侧是评分摘要（“1: 8.5 · 2-3: 5”；不区分张数的为“全部张数: 8”），区间重叠时标红。
  - 右上编辑选中的卡：评分按**选到这张卡的第几张**分区间——“第 A~B 张，评分 C”（例如第 1 张 8 分、第 2~3 张 5 分）；
    “+ 添加区间”接着上一个区间往后加，点输入框直接改，Enter 确认、Tab 下一项、Esc 取消；“上一张 / 下一张”或 ↑ / ↓ 切换卡牌；
    点卡图看卡牌详情。区间重叠时允许保存但会提示（按靠前的区间计分）。
  - **张数上限按稀有度**：精英 1、特殊 2、限定 3、标准 4（同名卡在一副竞技场卡组里最多几张）。输入超出时改成上限并提示，
    区间已到上限时不能再加；导入时起点超出上限的区间跳过、终点超出的截到上限。
  - **快速评分**（编辑区顶部开关，存 `live/arena.ini`）：不区分张数，一张卡一个分（写成 `[1, 上限]`）。选中卡牌即可输入，
    Enter / Tab 保存并跳到下一张，不输入直接 Enter 跳过，↑ / ↓ 切换，Esc 结束输入；已按张数分区间的卡输入后被替换。
  - **评分方案**（右下）：可以存多套评分，点方案名切换（放不下时收进“更多”菜单），并可新建（空方案）/ 复制 / 改名 / 删除（移到回收站）。
    用户方案存在 `live/arena/<方案名>.json`，每次修改即时保存（先写临时文件再替换）；`live/` 不在发布包里，更新程序不会覆盖。
    **内置方案**放在 `assets/arena_ratings/`，随发布包附带、只读（标“内置 ·”），“复制为我的方案”后编辑副本。
    当前方案记在 `live/arena.ini`，下次打开还是它。旧版的 `live/arena_ratings.json` 首次启动时自动迁成方案“默认”。
    方案文件读坏时另存为 `<方案名>.json.broken`、这个方案不再自动保存，导入（替换）一份或修好后重新选择即可。
  - **导入为新方案**：按文件名新建一个方案；**导入（合并）**只覆盖当前方案里文件中有评分的卡（文件里 `ratings` 为空的卡不动）；
    **导入（替换）**先清空当前方案（会先确认）；两种导入前都把当前方案备份为 `<方案名>.json.bak`。
    **导出**把当前方案写成同一格式的完整文件（卡池里每张卡一行，没评分的 `ratings` 为 `[]`；默认文件名 = 方案名）。
  - 文件格式 = 竞技场卡池 json（`assets/arena_pool.json`：`meta` + `cards[{id, name, rarity, nations}]`）每张卡加
    `ratings: [{"range": [A, B], "rating": C}]`（省略 `range` = 不区分张数）。导入时按 `id` 认卡，没有 `id` 时按中文卡名
    （卡池内唯一才认）；不合法的区间逐个跳过并在页面底部报告条数。不在当前卡池的卡照样保留评分（卡池更新后不丢）。
    完整的格式与导入规则（便于从其他工具迁移）见 [docs/ARENA_RATINGS.md](docs/ARENA_RATINGS.md)。
- **竞技场选牌提示**（悬浮窗页“竞技场”分类）：在竞技场选牌界面，每张候选卡**上方**附一个小标签，按行显示“方案名：分数”
  （每个启用的评分方案一行）。卡牌本身的信息游戏里都看得到，标签只给评分。位置由记牌器按游戏相机把卡牌投影到画面上算出，
  换分辨率、窗口大小也对得上；拖动标签可整体偏移（保存在 `live/overlay.ini`），双击复位。
  - 分数取竞技场页评分里“再选这张是第几张”的分数（已选的同名卡计入，如已有 1 张 Pak 36 时按第 2 张的区间）；
    一次给 2 张的候选（“×2”）取选完后那一张的分（如还没有、选 ×2 后是第 2 张，就取第 2 张的分，不累加）；已到稀有度张数上限显示“已满”，没评分显示“未评分”。
  - 每个方案本轮最高分高亮（至少两张有评分且分数不同时）；各方案都最高的那张卡，标签描边强调。
  - **选总部（= 选国家）**那一轮显示各总部国家的**国家评分**：竞技场页每个国家列表最前面的“国家评分 · X”一行，
    评分文件里是 `nations` 段（见 docs/ARENA_RATINGS.md）。
  - **启用哪些评分方案**：悬浮窗页“竞技场 → 选牌提示”下面逐个列出“当前方案”（跟随竞技场页正在用的方案）和全部用户 / 内置方案，
    打开的方案各占一行（按打开顺序，最多 4 个）。默认只开“当前方案”，选择存 `live/arena.ini`；方案改名 / 删除时同步。
  - 测试用评分：`python app_cpp/tools/gen_test_ratings.py` 生成方案“测试评分”（`live/arena/测试评分.json`）。
- **对局记录页**（侧栏“工作台 → 对局记录”）：查看 `live\matches` 里保存的历史对局。
  - 回合数按**完整回合**计：双方各行动一次算一个回合（游戏内部的回合计数每方行动一次加 1，记录文件里的 `turn` 仍是这个计数）。
  - 左侧**对局列表**（新的在前）：胜 / 负（未分胜负的为“—”）、开局时间、回合数、用时、双方国家（主国 + 盟国）、
    结束方式（摧毁对方总部 / 总部被摧毁 / 对方投降 / 我方投降 / 未完成……），标题栏统计总局数与胜负场数；“刷新”重新读取，
    “打开文件夹”打开记录所在目录。页面打开时每 3 秒自动刷新（正在进行的一局也会更新）。
    列表上方按**对局模式**筛选（全部 / 标准 / 经典 / 钢铁赛 / 闪击赛 / 经典赛 / 练兵赛 / 乱斗赛 / 锦标赛（认不出赛事的淘汰赛）/ 竞技场 / 好友对战 / 训练 / 战役 / 未归类，没有记录的模式也列出），
    统计也只算筛选出的局；模式取 header 的 `mode.name`，旧记录按 `selected`（或 `raw`）与是否预备模式推出，都没有的归“未归类”。
  - 右上**双方卡组**：胜负、用时、回合数、先后手；我方卡组（开局时的手牌 / 牌库 / 场上 / 弃牌按卡名计数，中途才开始记录的局注明可能不全）
    与总部；对方卡组：对局正常结束（游戏结算）的局显示对方**完整开局卡组**（对局结束后游戏可复制对方卡组，记牌器此时才记下，
    见 `opp_deck` 事件）；其余的局（中途离开 / 断开 / 旧记录）只有**对方公开过的**套牌牌。只列开局套牌，局内衍生的牌不列。按费用排序，点卡牌看详情。
    我方卡组与对方完整卡组的标题旁有**复制代码**按钮：把这套构筑的卡组代码（与游戏内“复制卡组”同格式，`%%45|...`）复制到剪贴板，
    可直接在游戏里导入；按钮上会提示“已复制”，有卡查不到代码时提示“有卡缺代码”、不复制。
  - 右下**详细记录**：按完整回合分组，回合内再按行动方分成“我方行动 / 对方行动 · 先手 / 后手”两段，逐条列出调度（换前起手 / 换出卡牌 / 换回卡牌 / 换后起手 四行）、出牌（及目标）、攻击、移到前线、
    开发 / 选牌、抽到的牌（我方）、阵亡 / 被消灭（及消灭者）、弃置、回到手牌、衍生进场、总部伤害、疲劳与对局结束。
    有动作流的记录（`action` 事件）以动作流为准，接入前的操作也列出；旧记录按 `move` / `attack` 整理。点卡牌看详情。
    同一条动作被补写（`revised`）时放在第一次出现的位置、内容取最后一版，所以出牌排在它造成的效果之前。
    - **开发 / 预报**：我方的一行列出全部选项（卡图标签）并描边标出选中的那张（选项取打出 / 上一段选择的子动作
      `SelectCardToDrawPending`，选中的取 `CardToDrawSelected`；多段开发每段一行）；对方的只写“开发 / 预报（对方的选项与选择看不到）”。
    - **洗入 / 加入**：“A 将 B、C 洗入 / 加入 友方 / 敌方 牌库 / 手牌”（友方 / 敌方相对 A 的一方），同名合并成 ×N；已有的牌移进牌库写“放入”。
      我方操作取子动作（`CreateNonVisualCard` / `MoveCardToNewLocation`）；对方加入自己手牌 / 牌库的取 `opp_generated`
      （卡名多半是“未知卡牌”，开发 / 预报得到的不重复列）；对方效果给我方的取我方 `move`（`created`）的 `source`。
    - **隐蔽单位**：对方打出时写“打出 隐蔽单位”，揭示时另起一行“隐蔽单位被揭示：X”。
  - 信息范围与记录相同：对方的牌只用当时记下的卡名，不用之后才公开的卡名回填之前的事件（例如对方当时打出的隐藏牌显示“未知卡牌”）。
- **对局记录**（默认开启，`--no-record` 关闭）：每局写一个 `live/matches/<开始时间>.jsonl`，
  每行一个 JSON 事件，逐帧 flush（程序或游戏崩溃也只丢最后一帧）。记牌器崩溃或被关掉后重开、游戏还在同一局时，
  接着写原来那一局的文件（按 `header` 里的游戏进程号 `pid` 与对局标识 `match_key` 认；“记牌器关闭”的 footer 会去掉，
  写一条 `gap`（`kind: restart`）标出中断），不另起一个文件；同一局已正常结束的不再改动。游戏会复用对局标识，
  所以已结束、离开过或换过局的记录不会被接续（同标识的新一局另起文件）。对局中游戏重连、重新同步时（游戏换一个新的对局对象，
  从动作流快速回放重建局面），也接着写原文件：最新一份记录刚以离开 / 断开 / 换局结束（2 分钟内），且其中的动作与新动作流
  同序号的至少 10 条完全一致，就去掉那条 footer、写 `gap`（`kind: resync`），回放追上原来的回合之前只补动作流里新出现的动作，
  不记重建局面时的牌区变化。游戏本身重启后无法认出是同一局。由 `MatchRecorder` 逐帧比较**已过滤**的视图生成，
  信息范围与界面相同：
  - `header`：`schema`（现为 3：加了 `state` 事件与下面三个版本 / 模式字段）、客户端、开始时间 `start` / `start_unix_ms`、游戏进程号 `pid` 与对局标识
    `match_key`（记牌器重启后据此接着写同一局）、游戏版本 `game_build`（游戏 EXE 的 SHA-256 前 16 位）、
    卡牌数据版本 `card_data`（记牌器内置卡牌数据的哈希，数值 / 衍生规则变了就会变）、对局模式 `mode`
    （`selected`：主菜单选中的模式编号；`name`：training 训练 / standard 对战·标准 / classic 对战·经典 / arena 竞技场 /
    campaign 战役 / battle_code 战斗代码（好友对战）/ tournament 锦标赛，其他编号为 null；`reserve`：是否预备模式（经典）；
    `raw`：模式字段原值；`source`：`name` 的依据——lobby 对局控制器的大厅类型 / match_type 服务器对局类型 / menu 主菜单选中的模式；
    `vs_ai`：对手是 AI（训练、战役，以及对战匹配转人机）；`pvp_type` / `ai_type`：大厅类型原值，`EPVPMatchType` 1 对战 2 竞技场
    3 挑战（好友对战）4 锦标赛 5 MiniSitNGo，`EAIMatchType` 1 训练 2 教程 3 对战（匹配转人机）4 竞技场 5 战役 6 解锁，0 = 不是这类大厅、
    null = 没读到；`unranked`：对战的休闲开关原值）、淘汰赛（钢铁赛等）另有 `knockout`（`status`：开局时的进度 round_one / round_two /
    round_three；`tourney_id`；`name`：服务器给的赛事英文名；`kind`：iron 钢铁赛 / blitz 闪击赛 / boot_camp 练兵赛 / classic 经典赛 / brawl 乱斗赛，
    认不出为 null）、锦标赛对局另有 `tournament_id`、服务器对局类型 `match_type`（竞技场为 draft；没读到为空）与对局编号 `match_id`、
    竞技场对局另有 `arena`（`wins` / `losses`：开局时本轮竞技场的战绩，这局是本轮第 wins + losses + 1 局）、我方左 / 右、接入回合（中途接入 > 1）、先手方 `first`、双方国家 `me_faction` / `opp_faction`
    （主国 + 盟国）、双方总部、我方手牌与牌库（按卡名汇总）、对方张数与公开区。
  - `turn`：回合变化，`active`（me / opp，取自 `IsLocalClientTurn`），附双方手牌 / 牌库张数。
    `turn` 按双方各自的回合计数（第 1 回合是先手方的）。回合号变化那一帧里的动作记到上一回合。
  - `move`：卡牌换区，`side`（me / opp）、`action`、`id`、`card` / `zh`、`from` / `to`、`slot`（总部 / 前线）、
    `atk` / `def`（进场时的攻防）、`target_id` / `target_card`（打出时选的目标，如部署效果 / 指令，只给公开目标）、
    `origin`（deck / generated）、`gen_turn`（生成回合；`turn` 是这次移动发生的回合）、`covert: true`（对方以隐蔽单位进场，
    卡名为 null）、`source` / `source_zh` / `source_exact`（我方局内生成的牌刚出现时，记牌器推断的来源卡）。`action`：draw / play（单位进场；
    指令 / 反制进弃牌堆）/ discard / discard_from_deck / advance / retreat / destroyed / to_hand / to_deck / from_deck /
    created / removed /
    mulligan_return / mulligan_draw（调度换牌：退回与换上可能相差一帧，按张数配对；动作流里抽到我方手里的牌——
    回合开始抽牌、效果抽牌——不算换上的，所以先手方第 1 回合的抽牌不会被误记成换上的牌）。
    `destroyed` 是被效果消灭（战斗日志里有 destroy / multipledestroy 条目）时带 `destroyed_by`（消灭者 id）与
    `destroyed_by_card` / `destroyed_by_zh`（玩家看得到时）；战斗中阵亡没有这类条目。
  - `log`：游戏战斗日志（画面左侧）的一条，结果稳定约 1 秒后输出，之后再变就再输出一条带 `revised: true` 的。
    `idx`（条目序号）、`kind`（`EntryType`，如 drawcard / choosecard / customability / abilitybuff / abilitydebuff / attack /
    damage / multipletargets（含转换）/ destroy / multipledestroy / discard / spawn / removeunit / target / move / gainattack /
    gaindefense / operation / playfromhand-location / AddToBattleLog，完整对照见 docs/MAINTENANCE.md“战斗日志”）、`side`（me / opp）、`inst` + `card` / `zh`（发起者）、`affected`（`[{id, card, zh}]`，受影响的牌）。
    卡名只给玩家看得到的牌：对方被效果抽到 / 开发到、仍在手里的牌只有 id。接入前已有的条目带 `pre_attach: true`、`turn` 为 -1。
    游戏只把部分动作记进这个日志（普通抽牌、部分出牌不记），完整的玩家操作见 `action`。
    从手牌弃掉的指令，`move` 的 `action` 记为 discard（日志条目晚于移动到达时仍记为 play，以 `log` 为准）。
  - `mulligan`：我方调度汇总，每局一条，调度结束、换上的牌到齐后输出（`turn` 为 1）。`known: true` 时有
    `opening`（开局手牌：调度界面上、退回第一张之前在手里的牌）、`returned`（退回的）、`drawn`（换上的）、`kept`（留下的），
    元素都是 `{id, card, zh}`；换上的张数与退回的对不上（等了 10 秒仍未到齐，或已出牌 / 到第 2 回合）时带 `incomplete: true`，
    读不到动作流时带 `no_actions: true`（这时先手方第 1 回合的抽牌可能混进 `drawn`）。调度结束后才接入时为
    `known: false, reason: "late_attach"`（开局手牌已经读不到，动作流里也没有调度）。对方的调度只能从 `opp_hidden` 的张数看出。
  - `action`：玩家操作，取自游戏收到 / 发出的完整动作流（`BP_OnlineMatch_C.AllMatchActions`，整局从开局起都在，
    中途接入也能补全接入前的操作，带 `pre_attach: true`）。`idx`（动作序号）、`act`：start / turn_start / turn_end /
    play（出牌，`id` + `card` / `zh`、`slot`、`target_id` / `target_card`）/ attack（`id` 攻击者、`target_id`）/
    move（移到前线，`slot`）/ hand_target（手牌里选牌：`id` 发起的牌、`selected_id`）/ choose（开发 / 选牌：`id` 来源卡，
    我方另有 `choice` 选了第几个）/ mulligan / end_match（`reason` 如 surrender、`winner_side` left / right）。
    `side`：me / opp；`turn` 按回合开始动作计数，与 `turn` 事件一致。我方的操作带 `subs`：服务器结算出的子动作
    （`name` 去掉 ZAction 前缀：ChangeKredits 费用变化、PlayCardFromHand、MoveCardToNewLocation、DrawCardFromDeck 抽牌
    （`cardType` + `zh`）、SpawnCard / CreateNonVisualCard 生成、AttackCard 攻击结算（双方伤害、是否消灭）、DamageCard、
    GainAttack / GainDefense、MakeVeteran ……字段照原样），子动作在服务器回应后才补上：操作先立即写出（排在它造成的牌区变化之前），
    补上后再输出一条带 `revised: true` 的。
    对方的操作只有操作本身（游戏收到的就是这样）。卡名只给玩家看得到的牌：对方隐藏的牌（如我方效果让对方抽到的牌）
    在子动作里卡名为空；对方开发选了第几个、动作里的卡牌代码不记。
  - `attack`：单位攻击。来源有三种：动作流里的攻击（`by: action`，目标是服务器给的，最可靠；我方攻击在结算已到时
    另带 `damage_dealt` / `damage_taken` / `target_destroyed` / `attacker_destroyed`），以及下面按攻击计数
    （`attackCountThisTurn` 增加）逐帧比对、反击推断得到的。同一次攻击只记一条：动作在发起时就进动作流，
    多数攻击记成 `by: action`，逐帧比对随后检测到时认领掉；接入前的攻击不补。闪击单位打出当帧就攻击时带 `just_played: true`，
    排在它的打出事件之后。`target`：hq / unit / null。`by` 说明目标怎么得到：
    current_target（我方攻击时游戏的 `CurrentTarget`）、hq_damage（同帧对方总部受伤）、destroyed（同帧唯一被摧毁的
    敌方公开牌）。对方攻击一个没被摧毁的单位时目标为 null（游戏不给对方攻击的 `CurrentTarget`，当前血量也读不到）。
  - `hq_damage`：总部受到伤害，`side` 为受伤的一方，`amount`、`turn_total`、`match_total`、`hq_left_est`
    （总部卡 `maxDefense` 减累计伤害，不扣维修，所以只是估算）；同帧有攻击认领时带 `by_attack`。
  - `hp`：单位 / 总部血量变化（取自场上卡牌显示层的伤害队列），`kind`：damage（受伤）/ gain（加血、防御增益）/
    set（防御被设为某值）；`amount`、`change`（带符号的变化，set 为 null）、`hp`（变化后的当前血量，精确值）、
    `by_id` / `by_card`（造成变化的卡牌，玩家看得到时才给）、总部带 `hq: true`。
    对方攻击未摧毁的单位时，`attack` 的目标为 null，但被打的单位会有一条 `by_id` 指向攻击者的 `hp`。
  - 反击推断：攻击动画期间读数常不稳定被跳过，回合结束又把攻击计数清零，回合末的攻击可能漏掉。
    行动方的单位受到非行动方单位的伤害（= 它攻击后吃了反击）且本回合没记过它的攻击时，补一条
    `attack`（`by: counter_damage`、`inferred: true`）。要求双方上一帧都在场上、伤害来自单位（指令伤害、
    弃牌堆里的效果不算），回合开始 3 秒内不推断（上回合的伤害动画会延续过来）；真实攻击计数随后到达且目标相同时
    不重复记。攻击后不吃反击的情况（如炮兵）补不出来。
    同一批排队的几条变化，`hp` 写的都是整批结算后的值。
  - `gap`：记录可能有缺口的地方，`kind`：disconnect（读取层短暂断开后重连回同一局，`seconds` 为断开时长；
    `error` 为断开时读取层的错误；已连接时偶发的单帧读取出错（游戏回收对象时）不再断开，连续约 5 秒才算；
    断开期间的变化在之后作为普通事件补出；断开超过 60 秒或回来已是另一局才写 `footer`（`reason: disconnected`））/
    action_index（游戏收到的动作序号 `action_id` 与它在动作流里的位置 `idx` 对不上，说明中间缺了动作）/
    restart（记牌器重启后接着记同一局，`seconds` 为中断时长；中断期间的操作由动作流补出、带 `pre_attach`，
    其余变化不补，回合变化照常补 `turn`）/ resync（游戏重连后重新同步，接着记同一局，`seconds` 为中断时长）。
  - `mode`：开局时没读到对局模式（游戏启动后直接重连进对局、主菜单还没建），对局中读到后补写一条：`selected` / `name` /
    `reserve` / `raw`，含义同 header 的 `mode`。每局至多一条，记录页用它补上 header 里缺的模式。
  - `arena_result`：竞技场对局结算后的本轮战绩（`wins` / `losses`）。游戏在结算约 8 秒后才更新战绩，那时 `footer` 已经写完，
    所以这一行在 `footer` **之后**（footer 后 60 秒内战绩有变化才写；期间关掉记牌器或进了下一局就没有）。
  - `knockout_result`：淘汰赛对局结算后的进度 `status`（下一轮 round_two / round_three、夺冠 champion、出局 loss_1～3），规则同 `arena_result`。
  - `kredits`：费用变化（我方 / 对方各自），`est` 为剩余费用、`slots` 为估算的费用槽、`ui` 为游戏界面显示的值。
    界面值是真值（含加费效果），但回合开始时有 2~4 秒的补满动画（界面停在 0 或上回合剩下的费用上），
    所以 `est` 用规则推算补上这段延迟；界面值离开切换时的数值（或 10 秒后）且连续两帧不变，再用它校正 `est`。
    调度阶段双方界面都是 0，不校正。推算规则：己方第 n 个回合开始时费用槽 =
    min(n, 12) − `KreditSlotsLost`，费用回满；自己回合内从手牌打出扣卡牌费用（我方取手牌里的 `kredits`，
    对方取卡牌数据的基础费用；`move` 上的 `cost` 是实际扣的数）、单位行动扣 `OperationKreditsSpentThisTurn` 的增量、
    我方放下反制扣反制费用。对方手牌减少多于公开出牌时（多半放了反制）带 `uncertain: true`，直到界面值校正。
    实测（第 1~26 回合）：每次出牌 / 行动的扣费与界面完全一致，偏差只来自加费效果，界面值校正后消除。
  - `fatigue`：受到疲劳伤害（牌库抽空，或卡牌效果让自己受疲劳），`damage` 为这次的伤害，`next_damage` 为下一次。
  - `stats`：场上单位攻防变化（`maxAttack` / `maxDefense`，即卡面攻防上限，随增益 / 减益变化；受伤不会改变它）。
  - `reveal`：对方明牌（情报 / 揭示），`where` 为 hand / deck；对方场上的隐蔽单位被揭示时 `where` 为 hq / frontline、带 `covert: true`。
  - `opp_hidden`：对方手牌 / 牌库张数变化（对方抽牌、洗回只体现在这里）。
  - `state`：回合开始的可见局面快照，每回合一条（回合切换 2～5 秒后、回合开始抽牌与费用补满动画之后写；中途接入 / 重启接续时当前回合也补一条；
    还没写就又换了回合的那一回合没有）。`active`；`me`：`hand`（`id` / `card` / `zh` / `cost` 当前费用）、`hq` / `frontline`
    （`id` / `card` / `zh` / `slot` / `atk` / `def` 卡面攻防上限 / `hp` 最近一次受伤或治疗后的血量，没受过伤为 null；`hq` 含总部卡本身）、
    `deck_count`、`discard_count`、`hq_hp`、`kredits`（`est` / `slots` / `ui`，同 `kredits` 事件）；`opp`：同上，手牌只有
    认得的 `hand_known` 与张数 `hand_count`。每条自成一体，分析时不必回放事件重建局面；信息范围与其他事件相同。
  - `opp_generated`：对方局内生成、进入隐藏区的牌及来源归因（与 snapshot.json 的 `opponent_generated` 同源），
    归因变化时以 `update: true` 再记一次。
  - `opp_deck`：对方完整开局卡组，`cards`（`[{card, zh, count}]`，不含总部与局内生成的牌）、`total`。只在游戏结算对局
    （`MatchFinished`）后写一条、位于 `footer` 之前——对局进行中对方的卡组是隐藏信息，记录文件里不会提前出现；
    记牌器在对局中逐帧累积开局套牌，被转换掉、之后读不到的原卡也算上。中途离开 / 断开的局没有这条。
  - `footer`：`reason`（finished / left_match / next_match / disconnected / app_exit）、最后回合、
    `result`（win / loss，取自 `winnerSide`；未分胜负时为 null）、`winner`、`hq_damage_taken`（双方总部本局累计受到的伤害，
    不扣维修）、`hq_left_est`（满血减累计伤害，不算回血，只作参考；对局记录页不显示它）、`hq_hp`（总部精确血量，来自 `damage`；没受过伤为 null）、`end`（hq_destroyed：
    败方总部血量归零；other：投降 / 超时等）、对方已出牌汇总。`hq_hp` 来自 `hp` 事件；判断 `end` 时以精确血量为准
    （扣掉“总部已受伤、血量条目还没到”的部分），没有精确值才用累计伤害估算（估算不算回血，会偏低）。
    `actions`：本局记下的动作条数。

  同一帧内的事件按因果排序：动作流（`action`）→ 场上单位的攻击 → 调度退回 → 从手牌打出 → 闪击攻击 / 指令造成的总部伤害 / 攻防变化 /
  疲劳 → 其余移动（生成、摧毁、回手等）。`hq_left_est` 最低为 0（溢出伤害不计成负数）。

  对方隐藏区里的牌不输出 id 和卡名（明牌、曾公开后回到隐藏区的牌除外）；不记录对方牌库顺序，我方牌库也只记进出。
  限制：250ms 采样，同一帧内多个事件的先后无法区分，“打出后立即结算”这类中间态会合并成一步；
  单卡连续缺失约 1s 才记 `removed`（去抖）；读数不稳定的帧跳过。血量只在受伤 / 治疗时更新
  （来自显示层，比逻辑层晚一点，随动画出现）。
- **不在对局**（LocalPlayerSide=NotAvailable）时不显示任何牌（菜单里残留大量 BaseCardObject）。
- **界面**：无边框圆角窗口（1180×820，Per-Monitor DPI）、暗色主题（深紫灰底 + 玫瑰粉强调色）、左侧栏
  （标志 / 导航 / 连接状态卡 / 游戏内叠加 / 窗口置顶）、标题区 + 重新连接、圆角卡片、带卡图图标砖的圆角列表行。

## 读取实现

- 读取路径：GObjects 定位 `BP_Logic_C` → `GameStateRef` →
  `BP_GameState_Battle_C.AllCardsInBattle`（TMap<cardID, BaseCardObject*>）。校验稀疏分配位、
  键/cardID 一致、枚举范围，每帧连读两次一致才采用；不遍历全部 BaseCardObject。
- 属性偏移运行时反射，常量兜底；轮询 250ms。
- 牌区映射用游戏自身枚举（运行时从 UEnum 读出）：`ESideEnum` 0 无/1 左/2 右；
  `ECardLocationEnum` 1/2 牌库 L/R、3/4 手牌 L/R、5/6 后方 L/R、7 前线、8 弃牌、9 牌库。
- 客户端识别：官方 / Steam 两个已知构建的 SHA-256 与基址内嵌；哈希未知时改用特征码自动定位（见下文“游戏更新后”）。

## 命令行诊断

exe 是窗口程序，终端默认不会等它结束，输出会和提示符混在一起。运行诊断命令时让终端等待：

```powershell
# PowerShell
.\app_cpp\bin\KardsTip.exe --filter-selftest | Out-String
```

```cmd
rem cmd
start /wait /b app_cpp\bin\KardsTip.exe --filter-selftest
```

输出也可以重定向到文件（`> diag.txt`）。

| 参数 | 用途 |
| --- | --- |
| `--filter-selftest` | 不需要游戏，几百项自检（验证隐藏信息不进入视图，以及记牌、衍生归因、悬浮窗汇总、对局记录、竞技场选牌提示等逻辑；逐项打印 PASS / FAIL，有失败时退出码 1） |
| `--attach-test` | 连接游戏并打印一次快照摘要（含对局模式的各个来源：大厅类型、服务器对局类型、主菜单、锦标赛编号、休闲开关、淘汰赛进度、竞技场战绩） |
| `--diag-poll [秒]` | 按记牌器的节奏（250ms）连续取快照（默认 180 秒）：打印每次读取出错（进程还在时保留连接）、超过 1 秒的慢帧，每 10 秒一行状态；查周期性断开用 |
| `--diag-cards` | 只输出牌的分组计数 |
| `--diag-map` | 探测 AllCardsInBattle TMap 的内存结构（调试读取路径用） |
| `--bench-draw [缩放]` | 离屏渲染演示数据，输出每帧绘制耗时（默认 2 倍缩放） |
| `--render-overlay-png <输出.png> [宽] [高] [default\|custom\|mini\|detail\|detail-hand\|draft\|card:<卡牌id>[#段]]` | 离屏渲染游戏内悬浮窗（演示数据，叠在示意的游戏画面上，默认 1920×1080 默认布局；`draft` / `draft2` = 竞技场选牌界面（卡牌上方的选牌提示 + 状态条；`draft2` 多启用一个方案）；`custom` = 我方牌库调矮、对方牌库移位并调高、手牌条移位；`detail` / `detail-hand` = 模拟点击对方牌库最后一行 / 手牌条最后一个卡位，带出卡牌详情窗），输出各窗位置与每帧绘制耗时 |
| `--arena-test` | 不需要游戏：隐藏的主窗口 + 窗口消息，检查竞技场页的交互（切页、选卡、添加 / 编辑 / 删除区间、稀有度张数上限、快速评分、键盘输入与 Enter / Tab / Esc、全角数字、筛选、搜索、滚轮、导入合并 / 替换 / 坏文件、评分方案的新建 / 复制 / 改名 / 删除 / 切换 / 内置只读 / 记住当前方案 / 旧文件迁移）。在临时目录里读写，不碰本地的 `live` / `assets`；`build.cmd test` 里与 `--filter-selftest` 一起跑 |
| `--overlay-test [截图.png]` | 在主显示器上用演示数据真实显示各悬浮窗约 1 秒，模拟操作并逐项检查：默认布局、不遮挡中央、卡图、屏幕合成、拖标题移动、拖底边调高、最小高度、滚轮滚动、双击复位、拖动手牌条、点击卡牌弹出详情窗（位置、候选 / 返回 / 关闭、再点关闭）、不在对局只留状态条且关闭详情；游戏在运行时报告找到的游戏窗口。不读写 `overlay.ini` |
| `--render-png <输出.png> [缩放] [detail\|overlay[:<分类号>]\|arena[-quick][:<搜索>]\|history[:<序号>[@<偏移>]]\|card:<卡牌id>[#段]]` | 离屏渲染演示数据为 PNG（默认 1 倍；`history` 渲染对局记录页（读本地 `live\matches` 的真实记录），`:序号` 选中列表里第几局（从 0 起），`@偏移` 把详细记录向下滚动若干逻辑像素；`overlay` 渲染悬浮窗设置页，`:分类号`（从 0 起）选中左侧分类；`arena` 渲染竞技场页（演示评分，不读写本地评分文件），`arena-quick` 为快速评分模式，`:搜索` 先按卡名搜索；加 `detail` 同时打开卡牌详情层，`card:` 打开指定卡牌的详情，多段开发可用 `#段号`（从 0 起）指定看哪一段），检查界面美术用 |
| `--diag-dump <类> <属性[,属性…]> [秒]` | 递归展开某类全部实例上的属性（数组 / 映射 / 结构体，卡牌对象显示 id + 内部名）；`?属性` 打印该 FField 的内部指针（找内层类型用）；带秒数时每 500ms 只打印变化。输出含对方隐藏信息，只用于本地研究（如 `--diag-dump BP_History_C BattleLog_Instigator,InstigatorToAffectedCardsMap`）。数组 / 映射默认只展开前 60 个元素，环境变量 `KARDSTIP_DUMP_MAX` 可调大；嵌套默认展开 4 层，`KARDSTIP_DUMP_DEPTH` 可调大（看动作流的子动作要 8） |
| `--diag-actions` | 本局动作流（`BP_OnlineMatch_C.AllMatchActions`），**过滤后**的结果，与对局记录的 `action` 事件同一份信息：每条动作一行，我方的子动作缩进列出（返回 0 读到 / 2 没有动作 / 1 读取失败） |
| `--diag-spawner` | 衍生归因实测：生成者字段候选、带生成者的牌、`spawnCardChosen` 已写入的牌（只输出“set”，不输出值；对方隐藏牌不输出卡名）；`--diag-spawner <秒>` 持续观察，打印字段写入 / 清空和新出现的牌 |
| `--diag-revealed` | 输出各牌区 isRevealed/cardSeen 计数，用于核对明牌语义 |
| `--diag-enums <子串>` | 列出匹配的 UEnum |
| `--diag-props <类名>` | 列出类的反射属性 |
| `--diag-scan [游戏exe]` | 带路径：离线扫描 EXE 的特征码；不带：强制对运行中的游戏做自动定位 |
| `--diag-layout` | 反射偏移与内置常量对比 |
| `--diag-classes <子串>` | 列出名字含子串的类及当前实例数（找新字段所在的类） |
| `--diag-find-prop <子串>` | 在所有类 / 结构体（含蓝图、控件蓝图）自身声明的属性里按名字搜索，输出类、偏移、类型 |
| `--diag-array <类> <属性>` | TArray 属性的元素类型与内容（类默认对象 + 全部实例） |
| `--diag-script <类\|*> [Script 偏移] [hex]` | 蓝图类各函数的字节码引用的对象 / 属性 / FName 常量；`*` = 扫描全部 card_* 类里构建候选池（引用 GetAllActiveStaticCards）的函数 |
| `--diag-json [类]` | 某类（默认 BaseCardObject）全部实例的 `customJson` 键值（卡牌蓝图用 JSON_SetInt 存的计数，如豹式防磁的 operationCount）；含对方隐藏牌，只用于本地研究 |
| `--diag-value <类> <属性>` | 某类（含子类）全部实例上一个属性的值（Int / Float / Bool / Byte / Enum / Str / Name / 容器长度），每行带对象地址 |
| `--diag-draft` | 在竞技场选牌界面运行：打印选牌界面（`BP_DraftDeckCreation_C` / `BP_DraftingCard_C`）的全部字段原值、相机、解析出的候选 / 已选牌与每张候选在画面上的位置，以及按启用的评分方案给出的提示（返回 0 读到候选 / 2 没读到 / 1 读取失败） |
| `--diag-draft-pool` | 收藏界面只勾“竞技场卡池”筛选时，把游戏筛选出的卡与内置卡池（`data/draft_pool.json`）比对，列出差异（返回 0 一致 / 2 有差异 / 1 筛选条件不对） |
| `--dump-draft-pool [输出.json]` | 开发端发版前用：收藏界面只勾“竞技场卡池”筛选时导出游戏卡池（内部名），交给 `tools/build_draft_pool.py --from-game`；其余筛选没清空时报错不写 |
| `--dump-card-data [输出.json]` | 导出全部卡牌类的类默认对象属性与函数字节码（`tools/extract_generators.py` 的输入，默认 `card_data.json`） |
| `--diag-battle [秒]` | 打印 Logic / GameState / 场上卡牌的对局字段候选值；带秒数时每 250ms 只打印变化（只读全局字段与总部区 / 前线的牌） |

## 游戏更新后

KARDS 客户端更新后 EXE 哈希会变。已知构建直接用内置配置；未知构建会自动扫描游戏代码定位
GObjects / FNamePool，并在活进程上校验通过后才读数，状态栏显示为 `steam（新版本·自动定位）`。
只有自动定位失败（例如引擎布局也变了）时，才会显示“未知客户端构建 — 已停止连接”。
原理、特征码和排查方法见 [docs/MAINTENANCE.md](docs/MAINTENANCE.md)。

## 来源

本项目最初是对原版助手 `KardsReaderV5.exe` 读取引擎的 C++ 重写。逆向分析资料已从仓库移除，
读取层用到的结论汇总在 `docs/MAINTENANCE.md`。

# KARDS 离线对局模拟器（B-054）

按游戏蓝图字节码解释执行对局规则。需求、调研结论与路线见 `docs/SIMULATOR.md`。完全离线：只读导出数据，不连游戏、不进记牌器 exe。

- `kards_sim/data.py`：读 `--dump-sim-data` 的导出（默认 `app_cpp/live/sim_data.json`）
- `kards_sim/decode.py`：Kismet 字节码精确解码
- `kards_sim/vm.py`：解释器（对象模型、按值拷入拷出的输出参数、事件图持久帧、延迟节点排队）
- `kards_sim/natives.py`：原生函数表（UE 通用库）
- `kards_sim/card_natives.py`：游戏原生函数（`BaseCardObject` / `kardsGameState` / `FunctionLibrary`），按反汇编结果重写（docs/SIMULATOR.md 第 1.6 节）
- `kards_sim/rng.py`：UE `FRandomStream` 复刻（种子是隐藏信息，只用于离线重放）
- `kards_sim/world.py`：对局世界（规则对象、互连、播种、按研究记录局面建卡）
- `tools/native_coverage.py`：还没实现的原生函数，按用到的卡数排序
- `kards_sim/replay.py`：重放（逐条喂动作、与研究记录的局面比对）
- `tools/replay_probe.py`：用研究记录建局面，报告路径上缺的原生函数（研究记录含隐藏信息，只在本地用）
- `tools/disasm.py`：用 sim 的解码器把蓝图函数反汇编成伪代码（`类:函数`）；`--find 片段 [类 …]` 在核心规则类（`*` 为全部类）里搜伪代码行
- `tools/replay_run.py`：逐条重放一局，打印每条动作后的分歧、随机流步数和路径上缺的原生函数
- `kards_sim/record.py` / `kards_sim/record_replay.py`：普通对局记录（只有可见信息）→ 原始动作、确定化重放与隐藏顺序推断（docs/SIMULATOR.md 3.1）
- `tools/record_run.py` / `tools/record_all.py`：用普通对局记录重放一局 / 批量汇总
- `kards_sim/game.py`：自我对局接口（开局、按游戏规则函数枚举合法动作、执行、`fork()` 深拷贝对局）；`tools/legal_check.py`：用研究记录检查合法动作枚举
- `kards_sim/fast.py`：热点纯查询蓝图函数的原生快速实现（性能，docs/SIMULATOR.md 1.9 节；`KARDS_SIM_NO_FAST=1` 关掉）
- `tools/perf_check.py`：固定种子跑几局自我对局，打印耗时与指纹；`--compare` 与关掉快速实现的结果逐局比对

```
python -m unittest discover -s sim/tests     # 没有 sim_data.json 时只跑不需要导出的用例
python sim/tools/native_coverage.py
python sim/tools/perf_check.py --compare      # 改虚拟机 / fast.py 后跑：结果必须与解释执行逐局相同
```

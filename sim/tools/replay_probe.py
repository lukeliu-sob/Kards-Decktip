"""探针：用研究记录（live/simtrace/<match_id>.jsonl）建局面，把动作依次喂进虚拟机，报告路径上缺的原生函数与出错位置。

用法：python sim/tools/replay_probe.py <simtrace.jsonl> [动作数]
研究记录含隐藏信息，只在本地离线用。
"""
import collections
import json
import os
import sys
import traceback

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program      # noqa: E402
from kards_sim.world import World       # noqa: E402


def main():
    path = sys.argv[1]
    limit = int(sys.argv[2]) if len(sys.argv) > 2 else 5
    ev = [json.loads(ln) for ln in open(path, encoding="utf-8")]
    head = next(e for e in ev if e["ev"] == "header")
    first_state = next(e for e in ev if e["ev"] == "state")
    prog = Program(os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))
    w = World(prog, head["match_id"], 1 if head["local_side"] == 0 else 2)
    vm = w.vm
    vm.strict = False
    novirt = collections.Counter()
    vm.trace = lambda k, d: novirt.update([d]) if k == "novirt" else None
    try:
        cards = w.load_state(first_state)
        print("cards created:", len(cards), "world objects:", len(vm.world), "steps:", vm.steps)
    except Exception:
        traceback.print_exc()
    print("rng after setup:", w.cf.props.get("cardsRandomStream"))
    print("missing natives on path:", sorted(vm.missing.items(), key=lambda kv: -kv[1])[:40])
    print("virtual calls with no target:", novirt.most_common(20))


if __name__ == "__main__":
    main()

"""统计卡牌类与核心规则类的字节码调用到、但虚拟机还没实现的原生函数（按用到的卡数排序）。

用法：python sim/tools/native_coverage.py [sim_data.json] [--all]
"""
import collections
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program          # noqa: E402
from kards_sim.natives import N, generic, _is_noop   # noqa: E402

RULES = ("BP_CardFunctions_C", "BP_Logic_C", "BP_GameState_Battle_C", "BP_OnlineMatch_C", "UtilityFunctions_C")


def walk(e, out):
    if isinstance(e, tuple):
        if e and e[0] in ("fcall", "vcall"):
            out.append((e[0], e[1]))
        for x in e[1:]:
            walk(x, out)
    elif isinstance(e, list):
        for x in e:
            walk(x, out)


def implemented(key):
    name = key.rsplit(".", 1)[-1]
    return (key in N.table or key.lower() in N.lower or name in N.by_name or name.lower() in N.by_name
            or generic(name) is not None or _is_noop(key))


def main():
    path = next((a for a in sys.argv[1:] if not a.startswith("--")), os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))
    prog = Program(path)
    bp_funcs = collections.defaultdict(set)      # 名字 → 所属蓝图类
    for c in prog.classes.values():
        if not c.native:
            for fn in c.funcs:
                bp_funcs[fn].add(c.name)
    users = collections.defaultdict(set)
    bad = 0
    for cn, c in prog.classes.items():
        if c.native or not (cn.startswith("card_") or cn in RULES):
            continue
        for f in c.funcs.values():
            try:
                st, _ = f.code
            except Exception:                    # noqa: BLE001
                bad += 1
                continue
            calls = []
            for _, s in st:
                walk(s, calls)
            for kind, target in calls:
                if kind == "fcall":
                    owner, _, name = (target or "").split(" ", 1)[-1].rpartition(".")
                    owner = owner.rsplit(".", 1)[-1].rsplit("/", 1)[-1]
                    oc = prog.classes.get(owner)
                    if oc is not None and not oc.native:
                        continue
                    key = "%s.%s" % (owner, name)
                else:
                    if target in bp_funcs:
                        continue
                    key = next((k for k in prog.native_sigs if k.endswith("." + target)), "?." + target)
                if not implemented(key):
                    users[key].add(cn if cn.startswith("card_") else "[" + cn + "]")
    rows = sorted(users.items(), key=lambda kv: -len(kv[1]))
    print("undecodable functions:", bad)
    print("missing natives:", len(rows))
    for k, us in rows if "--all" in sys.argv else rows[:80]:
        core = sorted(u for u in us if u.startswith("["))
        print("%5d  %-60s %s" % (len(us), k, " ".join(core)))


if __name__ == "__main__":
    main()

"""用研究记录检查合法动作枚举（game.Rules.legal_actions）：每条本地玩家的真实动作执行前，它应在当时的合法动作里。

用法：python sim/tools/legal_check.py <simtrace.jsonl> [...]
"""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program           # noqa: E402
from kards_sim.game import legal_for         # noqa: E402
from kards_sim.replay import Replayer        # noqa: E402

KEYS = {"XActionPlayCardFromHand": "012", "XActionAttackCard": "01", "XActionMoveCardToLine": "01",
        "XActionHandTargetSelected": "01", "XActionCardToDrawSelected": "01", "XActionEndOfTurn": "", "XActionStartOfTurn": None}


def key(t, data, units=()):
    """比较用的键。指令牌的位置号是弃牌堆里的位置、移动的位置号客户端不受前线张数限制：都不比"""
    d = {x[0]: str(x[2] if x[2] not in (None, "") else x[1]) for x in data}
    ks = KEYS.get(t) or ""
    if t == "XActionMoveCardToLine" or (t == "XActionPlayCardFromHand" and d.get("0") not in units):
        ks = ks.replace("1", "")
    return (t,) + tuple(d.get(k) for k in ks)


def side_of(r, a, name):
    d = {x[0]: x[2] for x in a["data"]}
    if "side" in d:
        return 1 if d["side"] == "left" else 2
    cid = int(d.get("0") or 0)
    o = r.sim_cards().get(cid)
    return o.props.get("side") if o is not None else None


def main():
    prog = Program(os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))
    tot = bad = 0
    for path in sys.argv[1:]:
        r = Replayer(prog, path)
        r.vm.strict = False
        for i, e in enumerate(r.ev):
            if e["ev"] != "action" or i < r.start or e["a"]["type"] == "XStartOfGame":
                continue
            a = e["a"]
            name = a["type"] if len(a["type"]) > 3 else r.full_name(a["type"])
            # 只查本地玩家的动作：真实客户端不维护对方单位的攻击 / 行动次数（DoOnStartOfTurn 只重置自己的），研究记录里也是这样
            if name in KEYS and KEYS[name] is not None and a.get("aid") == -1:
                side = side_of(r, a, name)
                units = {str(c) for c, o in r.sim_cards().items() if o.props.get("Type") in (3, 4, 5, 6, 7, 8, 9, 10)}
                legal = {key(x["type"], x["data"], units) for x in legal_for(r, side)} if side else set()
                k = key(name, a["data"], units)
                tot += 1
                if k not in legal:
                    bad += 1
                    near = sorted(x for x in legal if x[0] == name)[:6]
                    print("%s #%d side %s %s not legal; same type: %s" % (os.path.basename(path), a["idx"], side, k, near))
            r.step(i)
    print("checked %d actions, %d not in legal set" % (tot, bad))


if __name__ == "__main__":
    main()

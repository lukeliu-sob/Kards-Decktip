"""自我对局性能与一致性检查（B-081）：固定种子跑几局随机对局，打印每局动作数、胜方、耗时与动作 / 局面指纹。

用法：python sim/tools/perf_check.py [种子,种子,…（默认 3,7,11）] [--compare]
--compare：再用 KARDS_SIM_NO_FAST=1（关掉 fast.py 的原生快速实现）在子进程里跑同样几局，指纹必须逐局相同。
卡组取研究记录 1346295327 的双方开局卡组（没有研究记录时退出）。PYTHONHASHSEED 不影响结果。
"""
import hashlib
import json
import os
import random
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program             # noqa: E402
from kards_sim.game import Game                # noqa: E402

TRACE = os.path.join(ROOT, "app_cpp", "live", "simtrace", "1346295327.jsonl")


def decks():
    with open(TRACE, encoding="utf-8") as fp:
        st = next(e for e in map(json.loads, fp) if e["ev"] == "state")
    return [[c["n"] for c in st["zones"][si][2]] + [c["n"] for c in st["zones"][si][0]] + [c["n"] for c in st["deck_l" if si == 0 else "deck_r"]]
            for si in (0, 1)]


def play(prog, dk, seed):
    """一局随机对局（85% 随机选非结束回合的动作）：返回 (动作数, 胜方, 指纹, 耗时, 每次 fork 耗时)"""
    t = time.time()
    g = Game(prog, dk[0], dk[1], seed=seed)
    rnd = random.Random(seed)
    h = hashlib.sha1()
    n = w = 0
    fork_t = []
    for _ in range(600):
        acts = g.legal_actions()
        h.update(json.dumps(acts, sort_keys=True).encode())
        if n % 20 == 10:
            t0 = time.time(); g.fork(); fork_t.append(time.time() - t0)
        a = rnd.choice(acts[1:]) if len(acts) > 1 and rnd.random() < 0.85 else acts[0]
        w = g.step(a)
        n += 1
        cs = sorted((k, o.props.get("Location"), o.props.get("locationNumber"), o.props.get("side"), o.props.get("maxAttack"),
                     o.props.get("maxDefense")) for k, o in g.sim_cards().items())
        h.update(json.dumps(cs).encode())
        if w:
            break
    return n, w, h.hexdigest()[:16], time.time() - t, (sum(fork_t) / len(fork_t) if fork_t else 0.0)


def main():
    args = sys.argv[1:]
    compare = "--compare" in args
    args = [a for a in args if a != "--compare"]
    seeds = [int(x) for x in (args[0] if args else "3,7,11").split(",")]
    if not os.path.exists(TRACE):
        sys.exit("no research trace %s" % TRACE)
    prog = Program(os.environ.get("KARDS_SIM_DATA", os.path.join(ROOT, "app_cpp", "live", "sim_data.json")))
    dk = decks()
    res = []
    for s in seeds:
        n, w, fp, dt, ft = play(prog, dk, s)
        res.append(fp)
        print("seed %-6d actions %4d winner %d  %.1fs (%.0f ms/action, fork %.0f ms)  %s%s" % (
            s, n, w, dt, dt * 1000 / max(n, 1), ft * 1000, fp, "  [no fast]" if os.environ.get("KARDS_SIM_NO_FAST") else ""), flush=True)
    if compare:
        env = dict(os.environ, KARDS_SIM_NO_FAST="1", PYTHONIOENCODING="utf-8")
        p = subprocess.run([sys.executable, __file__, ",".join(map(str, seeds))], capture_output=True, text=True, encoding="utf-8", env=env)
        print(p.stdout, end="")
        other = [ln.split()[-3] for ln in p.stdout.splitlines() if ln.startswith("seed")]
        ok = other == res
        print("compare with KARDS_SIM_NO_FAST:", "identical" if ok else "DIFFERENT")
        sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
